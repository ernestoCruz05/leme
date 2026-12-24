#include "shell/view.h"
#include "shell/container.h"
#include "desktop/decoration.h"
#include "public/server.h"
#include "protocols/publication.h"
#include "protocols/desktop.h"

#include "core/server.h"
#include "input/input.h"
#include "mini/mini.h"
#include "output/output.h"
#include "render/render.h"
#include "shell/policy.h"
#include "shell/rules.h"
#include "shell/sticky.h"
#include "workspace/tag.h"

#include <stdlib.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

static struct leme_box leme_view_popup_area(const struct leme_view *view) {
  return view->fullscreen ? leme_output_full_box(leme_view_output(view))
                          : leme_output_usable_box(leme_view_output(view));
}

static void leme_view_popup_finish(struct leme_view_popup *popup) {
  leme_render_view_popup_destroy(popup);
  wl_list_remove(&popup->commit.link);
  wl_list_remove(&popup->reposition.link);
  wl_list_remove(&popup->new_popup.link);
  wl_list_remove(&popup->destroy.link);
  wl_list_remove(&popup->link);
  free(popup);
}

static void leme_view_popup_handle_commit(struct wl_listener *listener,
                                          void *data) {
  struct leme_view_popup *popup = wl_container_of(listener, popup, commit);

  (void)data;
  if (popup->wlr_popup->base->initial_commit) {
    leme_render_view_popup_unconstrain(popup,
                                       leme_view_popup_area(popup->view));
  }
}

static void leme_view_popup_handle_reposition(struct wl_listener *listener,
                                              void *data) {
  struct leme_view_popup *popup = wl_container_of(listener, popup, reposition);

  (void)data;
  leme_render_view_popup_unconstrain(popup, leme_view_popup_area(popup->view));
}

static void leme_view_popup_handle_destroy(struct wl_listener *listener,
                                           void *data) {
  struct leme_view_popup *popup = wl_container_of(listener, popup, destroy);

  (void)data;
  leme_view_popup_finish(popup);
}

static bool leme_view_popup_create(struct leme_view *view,
                                   struct wlr_xdg_popup *wlr_popup);

static void leme_view_popup_handle_new_popup(struct wl_listener *listener,
                                             void *data) {
  struct leme_view_popup *parent = wl_container_of(listener, parent, new_popup);
  struct wlr_xdg_popup *popup = data;

  if (!leme_view_popup_create(parent->view, popup)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create nested view popup");
  }
}

static bool leme_view_popup_create(struct leme_view *view,
                                   struct wlr_xdg_popup *wlr_popup) {
  struct leme_view_popup *popup = calloc(1, sizeof(*popup));

  if (popup == NULL) {
    wlr_xdg_popup_destroy(wlr_popup);
    return false;
  }
  popup->view = view;
  popup->wlr_popup = wlr_popup;
  popup->commit.notify = leme_view_popup_handle_commit;
  wl_signal_add(&wlr_popup->base->surface->events.commit, &popup->commit);
  popup->reposition.notify = leme_view_popup_handle_reposition;
  wl_signal_add(&wlr_popup->events.reposition, &popup->reposition);
  popup->new_popup.notify = leme_view_popup_handle_new_popup;
  wl_signal_add(&wlr_popup->base->events.new_popup, &popup->new_popup);
  popup->destroy.notify = leme_view_popup_handle_destroy;
  wl_signal_add(&wlr_popup->events.destroy, &popup->destroy);
  wl_list_insert(&view->popups, &popup->link);
  if (!leme_render_view_popup_create(popup)) {
    wlr_xdg_popup_destroy(wlr_popup);
    return false;
  }
  return true;
}

static void leme_view_handle_new_popup(struct wl_listener *listener,
                                       void *data) {
  struct leme_view *view = wl_container_of(listener, view, new_popup);
  struct wlr_xdg_popup *popup = data;

  if (!leme_view_popup_create(view, popup)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create view popup");
  }
}

static void leme_view_popups_destroy(struct leme_view *view) {
  while (!wl_list_empty(&view->popups)) {
    struct leme_view_popup *popup =
        wl_container_of(view->popups.next, popup, link);

    wlr_xdg_popup_destroy(popup->wlr_popup);
  }
}

static struct leme_view *
leme_xdg_parent_view(struct leme_server *server,
                     const struct wlr_xdg_toplevel *toplevel) {
  struct leme_view *candidate;

  if (toplevel->parent == NULL) {
    return NULL;
  }
  wl_list_for_each(candidate, &server->views, link) {
    if (candidate->kind == LEME_VIEW_XDG &&
        candidate->xdg_toplevel == toplevel->parent && candidate->mapped &&
        !candidate->unmanaged &&
        (leme_view_is_sticky(candidate) ||
         (leme_ownership_tag(candidate) != NULL &&
          leme_ownership_tag(candidate)->owner != NULL))) {
      return candidate;
    }
  }
  return NULL;
}

static void leme_view_handle_map(struct wl_listener *listener, void *data) {
  struct leme_view *view = wl_container_of(listener, view, map);
  const enum leme_scratchpad_map_result scratchpad_map =
      leme_scratchpad_try_adopt_map(view);
  struct leme_view *parent =
      leme_xdg_parent_view(view->server, view->xdg_toplevel);
  struct leme_sticky_adoption *adoption = NULL;
  struct leme_view_destination destination =
      leme_view_policy_destination(view->server, parent);
  const struct wlr_xdg_toplevel_state *state = &view->xdg_toplevel->current;
  const struct leme_view_rules rules = leme_view_rules_match(
      view->server->config, leme_view_identity(view), leme_view_title(view));
  bool floating =
      view->xdg_toplevel->parent != NULL ||
      leme_view_policy_fixed_size(state->min_width, state->min_height,
                                  state->max_width, state->max_height);

  leme_view_policy_apply_rules(view->server, &rules, &destination, &floating,
                               parent != NULL);
  view->rule_fields =
      rules.fields |
      (parent != NULL ? LEME_WINDOW_RULE_TAG | LEME_WINDOW_RULE_OUTPUT : 0);

  const bool sticky_parent = parent != NULL && leme_view_is_sticky(parent);
  const struct leme_view_map_options options = {
      .tags = sticky_parent ? NULL : destination.tags,
      .tag_id = sticky_parent ? 0 : destination.tag_id,
      .parent = parent,
      .floating = floating,
      .durable_direct = sticky_parent,
  };

  (void)data;
  if (scratchpad_map == LEME_SCRATCHPAD_MAP_ADOPTED) {
    return;
  }
  if (scratchpad_map == LEME_SCRATCHPAD_MAP_FAILED) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to adopt pending XDG scratchpad");
    return;
  }
  if (sticky_parent &&
      !leme_sticky_prepare_transient(parent, view, &adoption)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: failed to prepare sticky transient adoption");
    return;
  }
  if (!leme_view_map(view, &options)) {
    leme_sticky_discard_transient(&adoption);
    wlr_log(WLR_ERROR, "%s", "leme: failed to map XDG view");
    return;
  }
  if (adoption != NULL) {
    leme_view_apply_layout_box(
        view,
        leme_view_policy_center_box(
            view->box, parent->box,
            leme_output_usable_box(leme_view_output(parent))),
        false);
    leme_sticky_commit_transient(&adoption);
  }
  if (view->xdg_toplevel->requested.maximized) {
    (void)leme_view_set_maximized(view, true);
  }
  leme_view_sync_wm_state(view);
  if (view->xdg_toplevel->requested.fullscreen ||
      ((rules.fields & LEME_WINDOW_RULE_FULLSCREEN) != 0 && rules.fullscreen)) {
    leme_view_set_fullscreen(view, true);
  }
}

static void leme_view_handle_unmap(struct wl_listener *listener, void *data) {
  struct leme_view *view = wl_container_of(listener, view, unmap);

  (void)data;
  leme_view_popups_destroy(view);
  leme_view_unmap(view);
}

void leme_view_follow_committed_size(struct leme_view *view) {
  if (view == NULL || view->kind != LEME_VIEW_XDG || !view->mapped ||
      view->xdg_toplevel == NULL || view->xdg_toplevel->base == NULL ||
      !view->xdg_toplevel->base->surface->mapped) {
    return;
  }
  const struct wlr_xdg_surface *base = view->xdg_toplevel->base;
  const struct wlr_box geometry = base->geometry;
  struct leme_box content;

  if (leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_FLOATING ||
      view->fullscreen || leme_view_is_placed(view) || geometry.width <= 0 ||
      geometry.height <= 0 || !wl_list_empty(&base->configure_list) ||
      leme_input_pointer_grabbing(view->server, view)) {
    return;
  }
  content = leme_render_view_content_box(view, view->box);
  if (content.width == geometry.width && content.height == geometry.height) {
    return;
  }
  content.width = geometry.width;
  content.height = geometry.height;
  view->box = leme_render_view_frame_box(view, content);
  leme_render_view_set_box(view, view->box);
}

static void leme_view_handle_commit(struct wl_listener *listener, void *data) {
  struct leme_view *view = wl_container_of(listener, view, commit);

  (void)data;
  if (view->mapped) {
    leme_render_view_clip_to_geometry(view);
    leme_view_follow_committed_size(view);
    if (leme_view_is_placed(view) && !view->fullscreen &&
        !leme_view_can_place(view, view->placement.kind)) {
      leme_view_restore_placement(view);
    }
    leme_view_sync_wm_state(view);
  }
  if (view->xdg_toplevel->base->initial_commit) {
    struct leme_output *output = leme_output_focused(view->server);

    leme_view_sync_wm_state(view);
    if (output != NULL) {
      const struct leme_box usable = leme_output_usable_box(output);

      if (usable.width > 0 && usable.height > 0) {
        wlr_xdg_toplevel_set_bounds(view->xdg_toplevel, usable.width,
                                    usable.height);
      }
    }
    wlr_xdg_toplevel_set_size(view->xdg_toplevel, 0, 0);
  }
}

static void leme_view_handle_set_title(struct wl_listener *listener,
                                       void *data) {
  struct leme_view *view = wl_container_of(listener, view, set_title);

  (void)data;
  leme_view_apply_late_rules(view);
  leme_public_server_invalidate(view->server);
  leme_desk_decoration_refresh(view);
  leme_render_view_set_activated(view, view == view->server->focused_view);
}

static void leme_view_handle_set_app_id(struct wl_listener *listener,
                                        void *data) {
  struct leme_view *view = wl_container_of(listener, view, set_app_id);

  (void)data;
  leme_scratchpad_handle_identity_change(view);
  leme_view_apply_late_rules(view);
  if (view->mapped) {
    leme_view_arrange_instant(view->server);
  }
  leme_public_server_invalidate(view->server);
  leme_render_view_set_activated(view, view == view->server->focused_view);
}

static void leme_view_handle_set_parent(struct wl_listener *listener,
                                        void *data) {
  struct leme_view *view = wl_container_of(listener, view, set_parent);

  (void)data;
  leme_container_reconcile_view(view);
  leme_public_server_invalidate(view->server);
  if (view->mapped && !view->unmanaged) {
    const bool refocus = leme_view_is_minimized(view->server->focused_view);
    leme_view_refresh_begin(view->server);
    leme_view_refresh_reconcile(view->server);
    leme_render_view_restack(view);
    const struct leme_tag *tag = leme_ownership_tag(view);
    if (refocus) {
      leme_view_refresh_tag_focus(view->server);
    }
    if (tag != NULL) {
      leme_tags_refresh_visibility_passive(tag->owner);
    }
    leme_view_refresh_end(view->server);
    leme_publication_invalidate(view->server);
  }
}

static void leme_view_handle_request_fullscreen(struct wl_listener *listener,
                                                void *data) {
  struct leme_view *view = wl_container_of(listener, view, request_fullscreen);

  (void)data;
  if (!view->xdg_toplevel->base->initialized) {
    return;
  }
  if (view->mapped) {
    leme_view_set_fullscreen(view, view->xdg_toplevel->requested.fullscreen);
  }
  wlr_xdg_surface_schedule_configure(view->xdg_toplevel->base);
}

static void leme_view_handle_request_maximize(struct wl_listener *listener,
                                              void *data) {
  struct leme_view *view = wl_container_of(listener, view, request_maximize);

  (void)data;
  if (!view->xdg_toplevel->base->initialized) {
    return;
  }
  if (view->mapped) {
    (void)leme_view_set_maximized(view,
                                  view->xdg_toplevel->requested.maximized);
  }
  leme_view_sync_wm_state(view);
  wlr_xdg_surface_schedule_configure(view->xdg_toplevel->base);
}

static void leme_view_handle_request_minimize(struct wl_listener *listener,
                                              void *data) {
  struct leme_view *view = wl_container_of(listener, view, request_minimize);
  (void)data;
  if (view->mapped) {
    (void)leme_view_set_minimized(view, true);
  }
}

static void leme_view_handle_request_move(struct wl_listener *listener,
                                          void *data) {
  struct leme_view *view = wl_container_of(listener, view, request_move);
  struct wlr_xdg_toplevel_move_event *event = data;

  if (event->seat == NULL || event->seat->seat != view->server->seat ||
      !leme_input_pointer_grab_start_xdg(view, false, event->serial,
                                         WLR_EDGE_NONE)) {
    wlr_log(WLR_DEBUG, "%s", "leme: rejected XDG move request");
  }
}

static void leme_view_handle_request_resize(struct wl_listener *listener,
                                            void *data) {
  struct leme_view *view = wl_container_of(listener, view, request_resize);
  struct wlr_xdg_toplevel_resize_event *event = data;

  if (event->seat == NULL || event->seat->seat != view->server->seat ||
      !leme_input_pointer_grab_start_xdg(view, true, event->serial,
                                         event->edges)) {
    wlr_log(WLR_DEBUG, "%s", "leme: rejected XDG resize request");
  }
}

static void leme_view_handle_destroy(struct wl_listener *listener, void *data) {
  struct leme_view *view = wl_container_of(listener, view, destroy);
  struct leme_server *server = view->server;

  (void)data;
  leme_view_popups_destroy(view);
  leme_view_destroy_core(view);
  wl_list_remove(&view->map.link);
  wl_list_remove(&view->unmap.link);
  wl_list_remove(&view->commit.link);
  wl_list_remove(&view->set_title.link);
  wl_list_remove(&view->set_app_id.link);
  wl_list_remove(&view->set_parent.link);
  wl_list_remove(&view->request_fullscreen.link);
  wl_list_remove(&view->request_maximize.link);
  wl_list_remove(&view->request_minimize.link);
  wl_list_remove(&view->request_move.link);
  wl_list_remove(&view->request_resize.link);
  wl_list_remove(&view->new_popup.link);
  wl_list_remove(&view->destroy.link);
  free(view);
  if (leme_focused_tags(server) != NULL) {
    leme_view_refresh_tag_focus(server);
  }
}

static void leme_view_handle_new_toplevel(struct wl_listener *listener,
                                          void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, new_xdg_toplevel);
  struct wlr_xdg_toplevel *xdg_toplevel = data;
  struct leme_view *view = calloc(1, sizeof(*view));

  if (view == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to allocate view state");
    return;
  }
  view->server = server;
  view->kind = LEME_VIEW_XDG;
  view->xdg_toplevel = xdg_toplevel;
  view->render_opacity = 1.0f;
  leme_ownership_init(view);
  wl_list_init(&view->link);
  wl_list_init(&view->tag_link);
  wl_list_init(&view->focus_link);
  wl_list_init(&view->scratchpad_link);
  wl_list_init(&view->popups);

  view->map.notify = leme_view_handle_map;
  wl_signal_add(&xdg_toplevel->base->surface->events.map, &view->map);
  view->unmap.notify = leme_view_handle_unmap;
  wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &view->unmap);
  view->commit.notify = leme_view_handle_commit;
  wl_signal_add(&xdg_toplevel->base->surface->events.commit, &view->commit);
  view->set_title.notify = leme_view_handle_set_title;
  wl_signal_add(&xdg_toplevel->events.set_title, &view->set_title);
  view->set_app_id.notify = leme_view_handle_set_app_id;
  wl_signal_add(&xdg_toplevel->events.set_app_id, &view->set_app_id);
  view->set_parent.notify = leme_view_handle_set_parent;
  wl_signal_add(&xdg_toplevel->events.set_parent, &view->set_parent);
  view->request_fullscreen.notify = leme_view_handle_request_fullscreen;
  wl_signal_add(&xdg_toplevel->events.request_fullscreen,
                &view->request_fullscreen);
  view->request_maximize.notify = leme_view_handle_request_maximize;
  wl_signal_add(&xdg_toplevel->events.request_maximize,
                &view->request_maximize);
  view->request_minimize.notify = leme_view_handle_request_minimize;
  wl_signal_add(&xdg_toplevel->events.request_minimize,
                &view->request_minimize);
  view->request_move.notify = leme_view_handle_request_move;
  wl_signal_add(&xdg_toplevel->events.request_move, &view->request_move);
  view->request_resize.notify = leme_view_handle_request_resize;
  wl_signal_add(&xdg_toplevel->events.request_resize, &view->request_resize);
  view->new_popup.notify = leme_view_handle_new_popup;
  wl_signal_add(&xdg_toplevel->base->events.new_popup, &view->new_popup);
  view->destroy.notify = leme_view_handle_destroy;
  wl_signal_add(&xdg_toplevel->events.destroy, &view->destroy);
  wl_list_insert(&server->views, &view->link);
  leme_desktop_sync_view_decoration(view);
}

bool leme_view_on_screen(const struct leme_view *view) {
  struct leme_output *output;
  struct wlr_box area;
  int x = 0;
  int y = 0;

  if (view->render_tree == NULL ||
      !wlr_scene_node_coords(&view->render_tree->node, &x, &y)) {
    return false;
  }
  area = (struct wlr_box){
      .x = x,
      .y = y,
      .width = view->box.width > 0 ? view->box.width : 1,
      .height = view->box.height > 0 ? view->box.height : 1,
  };
  wl_list_for_each(output, &view->server->outputs, link) {
    struct leme_box full;
    struct wlr_box output_box;
    struct wlr_box overlap;

    if (!output->wlr_output->enabled) {
      continue;
    }
    full = leme_output_full_box(output);
    output_box = (struct wlr_box){
        .x = full.x,
        .y = full.y,
        .width = full.width,
        .height = full.height,
    };
    if (wlr_box_intersection(&overlap, &area, &output_box)) {
      return true;
    }
  }
  return false;
}

void leme_view_sync_suspended(struct leme_server *server) {
  struct leme_view *view;

  if (server->views.next == NULL || server->outputs.next == NULL) {
    return;
  }
  wl_list_for_each(view, &server->views, link) {
    bool suspended;

    if (view->kind != LEME_VIEW_XDG || view->xdg_toplevel == NULL ||
        !view->mapped) {
      continue;
    }
    suspended = !leme_view_on_screen(view) && !leme_mini_shows(view);
    if (view->xdg_toplevel->scheduled.suspended != suspended) {
      wlr_xdg_toplevel_set_suspended(view->xdg_toplevel, suspended);
    }
  }
}

void leme_view_init(struct leme_server *server) {
  wl_list_init(&server->views);
  wl_list_init(&server->focus_history);
  server->xdg_shell = wlr_xdg_shell_create(server->display, 6);
  if (server->xdg_shell == NULL) {
    return;
  }
  server->new_xdg_toplevel.notify = leme_view_handle_new_toplevel;
  wl_signal_add(&server->xdg_shell->events.new_toplevel,
                &server->new_xdg_toplevel);
}

void leme_view_finish(struct leme_server *server) {
  if (server->new_xdg_toplevel.link.next != NULL) {
    wl_list_remove(&server->new_xdg_toplevel.link);
    server->new_xdg_toplevel.link.next = NULL;
    server->new_xdg_toplevel.link.prev = NULL;
  }
}
