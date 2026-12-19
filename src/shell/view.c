#include "shell/view.h"
#include "shell/container.h"
#include "desktop/desktop.h"
#include "desktop/decoration.h"
#include "desktop/buttons.h"

#include "input/input.h"
#include "protocols/decoration.h"
#include "protocols/input.h"
#include "protocols/publication.h"
#include "public/server.h"
#include "protocols/toplevel.h"
#include "shell/layer.h"
#include "shell/policy.h"
#include "shell/rules.h"
#include "shell/xwayland.h"
#include "output/output.h"
#include "render/render.h"
#include "render/workspace_transition.h"
#include "core/server.h"
#include "protocols/session.h"
#include "workspace/tag.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/xwayland/xwayland.h>

struct leme_view *leme_view_parent(const struct leme_view *view) {
  if (view == NULL || view->server == NULL ||
      view->server->views.next == NULL) {
    return NULL;
  }
  struct leme_view *parent = NULL;
  wl_list_for_each(parent, &view->server->views, link) {
    if (parent == view || parent->kind != view->kind || !parent->mapped ||
        parent->unmanaged) {
      continue;
    }
    if (view->kind == LEME_VIEW_XDG && view->xdg_toplevel != NULL &&
        parent->xdg_toplevel != NULL &&
        view->xdg_toplevel->parent == parent->xdg_toplevel) {
      return parent;
    }
    if (view->kind == LEME_VIEW_XWAYLAND && view->xwayland_surface != NULL &&
        parent->xwayland_surface != NULL &&
        view->xwayland_surface->parent == parent->xwayland_surface) {
      return parent;
    }
  }
  return NULL;
}

struct wlr_surface *leme_view_surface(const struct leme_view *view) {
  if (view == NULL) {
    return NULL;
  }
  if (view->kind == LEME_VIEW_XDG && view->xdg_toplevel != NULL &&
      view->xdg_toplevel->base != NULL) {
    return view->xdg_toplevel->base->surface;
  }
  if (view->kind == LEME_VIEW_XWAYLAND && view->xwayland_surface != NULL) {
    return view->xwayland_surface->surface;
  }
  return NULL;
}

const char *leme_view_identity(const struct leme_view *view) {
  if (view == NULL) {
    return NULL;
  }
  if (view->kind == LEME_VIEW_XDG) {
    return view->xdg_toplevel == NULL ? NULL : view->xdg_toplevel->app_id;
  }
  return view->xwayland_surface == NULL ? NULL : view->xwayland_surface->class;
}

static int leme_view_frame_length(const struct leme_view *view,
                                  enum leme_split split, int32_t length) {
  const bool horizontal = split == LEME_SPLIT_HORIZONTAL;
  const struct leme_box border =
      leme_render_view_frame_box(view, (struct leme_box){0});

  if (length <= 0) {
    return 0;
  }
  const int64_t frame =
      (int64_t)length + (horizontal ? border.width : border.height);

  return frame > INT_MAX ? INT_MAX : (int)frame;
}

int leme_view_min_length(const struct leme_view *view, enum leme_split split) {
  const bool horizontal = split == LEME_SPLIT_HORIZONTAL;

  if (view->kind == LEME_VIEW_XDG) {
    return view->xdg_toplevel == NULL
               ? 0
               : leme_view_frame_length(
                     view, split,
                     horizontal ? view->xdg_toplevel->current.min_width
                                : view->xdg_toplevel->current.min_height);
  }
  if (view->xwayland_surface == NULL ||
      view->xwayland_surface->size_hints == NULL) {
    return 0;
  }
  return leme_view_frame_length(
      view, split,
      horizontal ? view->xwayland_surface->size_hints->min_width
                 : view->xwayland_surface->size_hints->min_height);
}

int leme_view_max_length(const struct leme_view *view, enum leme_split split) {
  const bool horizontal = split == LEME_SPLIT_HORIZONTAL;

  if (view->kind == LEME_VIEW_XDG) {
    return view->xdg_toplevel == NULL
               ? 0
               : leme_view_frame_length(
                     view, split,
                     horizontal ? view->xdg_toplevel->current.max_width
                                : view->xdg_toplevel->current.max_height);
  }
  if (view->xwayland_surface == NULL ||
      view->xwayland_surface->size_hints == NULL) {
    return 0;
  }
  return leme_view_frame_length(
      view, split,
      horizontal ? view->xwayland_surface->size_hints->max_width
                 : view->xwayland_surface->size_hints->max_height);
}

const char *leme_view_title(const struct leme_view *view) {
  if (view == NULL) {
    return NULL;
  }
  if (view->kind == LEME_VIEW_XDG) {
    return view->xdg_toplevel == NULL ? NULL : view->xdg_toplevel->title;
  }
  return view->xwayland_surface == NULL ? NULL : view->xwayland_surface->title;
}

struct leme_view *leme_view_from_surface(struct leme_server *server,
                                         struct wlr_surface *surface) {
  struct leme_view *view;

  if (server == NULL || surface == NULL) {
    return NULL;
  }
  surface = wlr_surface_get_root_surface(surface);
  wl_list_for_each(view, &server->views, link) {
    struct wlr_surface *candidate = leme_view_surface(view);

    if (candidate != NULL &&
        wlr_surface_get_root_surface(candidate) == surface) {
      return view;
    }
  }
  return NULL;
}

void leme_view_set_activated(struct leme_view *view, bool activated) {
  if (view != NULL && view->kind == LEME_VIEW_XDG &&
      view->xdg_toplevel != NULL && view->xdg_toplevel->base != NULL) {
    wlr_xdg_toplevel_set_activated(view->xdg_toplevel, activated);
  } else if (view != NULL && view->kind == LEME_VIEW_XWAYLAND &&
             view->xwayland_surface != NULL) {
    wlr_xwayland_surface_activate(view->xwayland_surface, activated);
  }
  leme_render_view_set_activated(view, activated);
  leme_desk_decoration_set_activated(view, activated);
  struct leme_container *container = leme_container_for_view(view);
  if (container != NULL) {
    leme_render_container_set_activated(container, activated);
  }
}

static int16_t leme_view_xwayland_coordinate(int value) {
  if (value < INT16_MIN) {
    return INT16_MIN;
  }
  if (value > INT16_MAX) {
    return INT16_MAX;
  }
  return (int16_t)value;
}

static uint16_t leme_view_xwayland_dimension(int value) {
  if (value < 1) {
    return 1;
  }
  if (value > UINT16_MAX) {
    return UINT16_MAX;
  }
  return (uint16_t)value;
}

void leme_view_configure(struct leme_view *view, struct leme_box box) {
  if (view != NULL && view->kind == LEME_VIEW_XWAYLAND &&
      view->server != NULL &&
      view->server->scratchpads.render_configure_count != NULL) {
    (*view->server->scratchpads.render_configure_count)++;
  }
  if (view != NULL && view->kind == LEME_VIEW_XDG &&
      view->xdg_toplevel != NULL && view->xdg_toplevel->base != NULL) {
    wlr_xdg_toplevel_set_size(view->xdg_toplevel, box.width, box.height);
  } else if (view != NULL && view->kind == LEME_VIEW_XWAYLAND &&
             view->xwayland_surface != NULL) {
    struct wlr_xwayland_surface *surface = view->xwayland_surface;
    const bool parked = view->mapped && view->x11_parked;
    const int16_t x =
        leme_view_xwayland_coordinate(parked ? LEME_VIEW_X11_PARK : box.x);
    const int16_t y =
        leme_view_xwayland_coordinate(parked ? LEME_VIEW_X11_PARK : box.y);
    const uint16_t width = leme_view_xwayland_dimension(box.width);
    const uint16_t height = leme_view_xwayland_dimension(box.height);

    if (!surface->override_redirect || surface->x != x || surface->y != y ||
        surface->width != width || surface->height != height) {
      wlr_xwayland_surface_configure(surface, x, y, width, height);
    }
    view->configured_box = box;
    view->configured_box_valid = true;
  }
}

static void leme_view_flush_deferred_configure(struct leme_view *view) {
  if (view == NULL || !view->configure_dirty) {
    return;
  }
  view->configure_dirty = false;
  if (!view->mapped) {
    return;
  }
  leme_view_configure(view, view->deferred_configure_box);
}

void leme_view_set_configure_deferred(struct leme_view *view, bool deferred) {
  if (view == NULL) {
    return;
  }
  view->configure_deferred = deferred;
  if (!deferred) {
    leme_view_flush_deferred_configure(view);
  }
}

void leme_view_flush_deferred_configures(struct leme_server *server) {
  struct leme_view *view;

  if (server == NULL) {
    return;
  }
  wl_list_for_each(view, &server->views, link) {
    leme_view_flush_deferred_configure(view);
  }
}

void leme_view_ack_fullscreen(struct leme_view *view, bool fullscreen) {
  if (view != NULL && view->kind == LEME_VIEW_XDG &&
      view->xdg_toplevel != NULL) {
    wlr_xdg_toplevel_set_fullscreen(view->xdg_toplevel, fullscreen);
  } else if (view != NULL && view->kind == LEME_VIEW_XWAYLAND &&
             view->xwayland_surface != NULL) {
    wlr_xwayland_surface_set_fullscreen(view->xwayland_surface, fullscreen);
  }
}

void leme_view_sync_wm_state(struct leme_view *view) {
  if (view == NULL || view->server == NULL) {
    return;
  }
  if (view->kind == LEME_VIEW_XDG && view->xdg_toplevel != NULL &&
      view->xdg_toplevel->base != NULL &&
      view->xdg_toplevel->base->initialized) {
    uint32_t caps = WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN;
    if (leme_view_minimize_available(view)) {
      caps |= WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE;
    }
    if (leme_view_can_maximize(view)) {
      caps |= WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE;
    }
    if (view->mapped && view->xdg_toplevel->scheduled.wm_capabilities != caps) {
      wlr_xdg_toplevel_set_wm_capabilities(view->xdg_toplevel, caps);
      leme_desk_buttons_invalidate_view(view);
      leme_desk_decoration_feedback(view, LEME_RENDER_DECORATION_NONE, false);
    }
    if (view->mapped) {
      leme_view_update_tiled(view);
    }
    if (view->xdg_toplevel->scheduled.maximized !=
        leme_view_is_maximized(view)) {
      wlr_xdg_toplevel_set_maximized(view->xdg_toplevel,
                                     leme_view_is_maximized(view));
    }
  } else if (view->kind == LEME_VIEW_XWAYLAND && view->mapped &&
             view->xwayland_surface != NULL &&
             view->xwayland_surface->xwm != NULL) {
    const bool minimized = leme_view_is_minimized(view);
    if (view->xwayland_surface->minimized != minimized) {
      wlr_xwayland_surface_set_minimized(view->xwayland_surface, minimized);
    }
    if (view->xwayland_surface->maximized_horz !=
            leme_view_is_maximized(view) ||
        view->xwayland_surface->maximized_vert !=
            leme_view_is_maximized(view)) {
      wlr_xwayland_surface_set_maximized(view->xwayland_surface,
                                         leme_view_is_maximized(view),
                                         leme_view_is_maximized(view));
    }
  }
}

void leme_view_protocol_close(struct leme_view *view) {
  if (view != NULL && view->kind == LEME_VIEW_XDG &&
      view->xdg_toplevel != NULL) {
    wlr_xdg_toplevel_send_close(view->xdg_toplevel);
  } else if (view != NULL && view->kind == LEME_VIEW_XWAYLAND &&
             view->xwayland_surface != NULL) {
    wlr_xwayland_surface_close(view->xwayland_surface);
  }
}

static bool leme_view_focus_history_linked(const struct leme_view *view) {
  return view->focus_link.next != NULL &&
         view->focus_link.next != &view->focus_link;
}

void leme_view_focus_history_remove(struct leme_view *view) {
  if (leme_view_focus_history_linked(view)) {
    wl_list_remove(&view->focus_link);
  }
  if (view->focus_link.next != NULL) {
    wl_list_init(&view->focus_link);
  }
}

enum leme_view_geometry_owner
leme_view_geometry_owner(const struct leme_view *view) {
  if (view == NULL) {
    return LEME_VIEW_GEOMETRY_TAG_LAYOUT;
  }
  if (view->container != NULL) {
    return LEME_VIEW_GEOMETRY_CONTAINER;
  }
  const struct leme_tag *tag = leme_ownership_tag(view);
  return view->floating ||
                 (tag != NULL && tag->layout.kind == LEME_LAYOUT_DESKTOP)
             ? LEME_VIEW_GEOMETRY_FLOATING
             : LEME_VIEW_GEOMETRY_TAG_LAYOUT;
}

static int leme_view_desktop_offset(int value, int from, int to) {
  const int64_t result = (int64_t)value - from + to;
  if (result < INT_MIN) {
    return INT_MIN;
  }
  if (result > INT_MAX) {
    return INT_MAX;
  }
  return (int)result;
}

void leme_view_remember_desktop_box(struct leme_view *view,
                                    struct leme_box box) {
  const struct leme_tag *tag = leme_ownership_tag(view);
  const struct leme_output *output = leme_view_output(view);
  if (leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_FLOATING ||
      tag == NULL || tag->layout.kind != LEME_LAYOUT_DESKTOP ||
      output == NULL || view->floating || view->fullscreen || view->detached ||
      box.width <= 0 || box.height <= 0) {
    return;
  }
  if (leme_view_is_placed(view)) {
    box = leme_view_normal_box(view);
  }
  box.x = leme_view_desktop_offset(box.x, output->full_box.x, 0);
  box.y = leme_view_desktop_offset(box.y, output->full_box.y, 0);
  view->desktop_box = box;
  view->desktop_box_valid = true;
}

void leme_view_refresh_layout(struct leme_view *view,
                              enum leme_layout_kind previous) {
  leme_desk_buttons_invalidate_view(view);
  const struct leme_tag *tag = leme_ownership_tag(view);
  const struct leme_output *output = leme_view_output(view);
  if (tag == NULL || output == NULL) {
    return;
  }
  if (tag->layout.kind != LEME_LAYOUT_DESKTOP) {
    view->minimized = false;
    leme_view_restore_placement(view);
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING &&
      !view->floating && !view->detached &&
      tag->layout.kind == LEME_LAYOUT_DESKTOP &&
      (previous != LEME_LAYOUT_DESKTOP || view->fullscreen)) {
    const struct leme_box from = view->box;
    (void)leme_desk_decoration_sync(view);
    struct leme_box box = view->fullscreen ? view->saved_box : view->box;
    if (view->desktop_box_valid) {
      box = view->desktop_box;
      box.x = leme_view_desktop_offset(box.x, 0, output->full_box.x);
      box.y = leme_view_desktop_offset(box.y, 0, output->full_box.y);
    }
    box = leme_view_policy_clamp_box(box, output->usable_box);
    if (view->fullscreen) {
      view->saved_box = box;
    } else {
      view->box = box;
      leme_view_configure(view, leme_render_view_content_box(view, box));
      if (!view->server->arrange_instant && !leme_box_equal(from, box)) {
        leme_render_view_move(view, from, box);
      }
    }
  }
  leme_view_update_tiled(view);
  leme_render_view_update_layer(view);
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING &&
      !view->fullscreen) {
    leme_render_view_set_box(view, view->box);
  }
}

void leme_view_update_tiled(struct leme_view *view) {
  uint32_t edges = WLR_EDGE_NONE;

  if (view->kind != LEME_VIEW_XDG || view->xdg_toplevel == NULL ||
      view->xdg_toplevel->base == NULL ||
      view->xdg_toplevel->base->client == NULL ||
      view->xdg_toplevel->base->client->resource == NULL ||
      wl_resource_get_version(view->xdg_toplevel->base->client->resource) <
          XDG_TOPLEVEL_STATE_TILED_LEFT_SINCE_VERSION) {
    return;
  }
  if (leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_FLOATING &&
      !view->fullscreen) {
    edges = WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
  }
  if (!view->fullscreen && leme_view_is_placed(view)) {
    switch (view->placement.kind) {
    case LEME_VIEW_PLACEMENT_LEFT_HALF:
      edges = WLR_EDGE_LEFT | WLR_EDGE_TOP | WLR_EDGE_BOTTOM;
      break;
    case LEME_VIEW_PLACEMENT_RIGHT_HALF:
      edges = WLR_EDGE_RIGHT | WLR_EDGE_TOP | WLR_EDGE_BOTTOM;
      break;
    case LEME_VIEW_PLACEMENT_TOP_LEFT:
      edges = WLR_EDGE_LEFT | WLR_EDGE_TOP;
      break;
    case LEME_VIEW_PLACEMENT_TOP_RIGHT:
      edges = WLR_EDGE_RIGHT | WLR_EDGE_TOP;
      break;
    case LEME_VIEW_PLACEMENT_BOTTOM_LEFT:
      edges = WLR_EDGE_LEFT | WLR_EDGE_BOTTOM;
      break;
    case LEME_VIEW_PLACEMENT_BOTTOM_RIGHT:
      edges = WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM;
      break;
    default:
      edges = WLR_EDGE_NONE;
      break;
    }
  }
  if (view->xdg_toplevel->scheduled.tiled != edges) {
    wlr_xdg_toplevel_set_tiled(view->xdg_toplevel, edges);
  }
}

void leme_view_clear_focus(struct leme_server *server) {
  leme_desk_owner_cancel(server);
  if (server->focused_view != NULL) {
    leme_view_set_activated(server->focused_view, false);
    server->focused_view = NULL;
  }
  if (server->seat != NULL && !leme_session_locked(server)) {
    wlr_seat_keyboard_notify_clear_focus(server->seat);
    leme_input_protocols_update_keyboard_focus(server);
  }
  leme_public_server_invalidate(server);
  leme_publication_invalidate(server);
}

void leme_view_refresh_begin(struct leme_server *server) {
  if (server == NULL) {
    return;
  }
  struct leme_view_refresh *refresh = &server->view_refresh;
  if (refresh->depth == 0) {
    refresh->reconciled = false;
    refresh->desktop_synced = false;
  }
  refresh->depth++;
}

void leme_view_refresh_end(struct leme_server *server) {
  if (server == NULL || server->view_refresh.depth == 0) {
    return;
  }
  struct leme_view_refresh *refresh = &server->view_refresh;
  if (--refresh->depth != 0) {
    return;
  }
  refresh->reconciled = false;
  refresh->desktop_synced = false;
}

size_t leme_minimize_unit_count(const struct leme_tag *tag) {
  if (tag == NULL) {
    return 0;
  }
  size_t count = 0;
  const struct leme_view *view = NULL;
  wl_list_for_each(view, &tag->views, tag_link) {
    if (leme_view_minimized_root(view) == view) {
      count++;
    }
  }
  if (tag->containers.next != NULL) {
    const struct leme_container *container = NULL;
    wl_list_for_each(container, &tag->containers, link) {
      if (container->minimized) {
        count++;
      }
    }
  }
  return count;
}

void leme_view_refresh_reconcile(struct leme_server *server) {
  if (server == NULL) {
    return;
  }
  leme_view_refresh_begin(server);
  if (!server->view_refresh.reconciled) {
    server->view_refresh.reconciled = true;
    leme_view_reconcile_minimized(server);
    leme_view_reconcile_placement(server);
  }
  leme_view_refresh_end(server);
}

void leme_view_refresh_desktop(struct leme_server *server) {
  if (server == NULL) {
    return;
  }
  leme_view_refresh_begin(server);
  if (!server->view_refresh.desktop_synced) {
    server->view_refresh.desktop_synced = true;
    leme_desk_sync(server);
  }
  leme_view_refresh_end(server);
}

void leme_view_arrange(struct leme_server *server) {
  struct leme_output *output;
  int gap = server->config == NULL ? 0 : server->config->gap;

  if (server->outputs.next == NULL) {
    return;
  }
  leme_view_refresh_begin(server);
  server->view_refresh.desktop_synced = false;
  if (server->desk_decorations_ready) {
    struct leme_view *view = NULL;
    wl_list_for_each(view, &server->views, link) {
      leme_desk_decoration_refresh(view);
    }
  }
  leme_view_refresh_reconcile(server);
  wl_list_for_each(output, &server->outputs, link) {
    if (!output->wlr_output->enabled) {
      continue;
    }
    leme_tags_arrange_current(leme_output_tags(output),
                              leme_output_usable_box(output), gap);
  }
  leme_view_refresh_desktop(server);
  leme_input_pointer_rebase(server);
  leme_view_refresh_end(server);
}

void leme_view_arrange_instant(struct leme_server *server) {
  const bool instant = server->arrange_instant;

  server->arrange_instant = true;
  leme_view_arrange(server);
  server->arrange_instant = instant;
}

void leme_view_refresh_tag_focus(struct leme_server *server) {
  leme_view_refresh_begin(server);
  leme_view_arrange(server);
  leme_tags_refresh_visibility(leme_focused_tags(server));
  leme_view_refresh_end(server);
  /* A reconciliação de saídas não passa por aqui, e não pode passar. */
  if (server->focused_view == NULL && !leme_desk_focused(server)) {
    leme_view_focus(
        leme_sticky_focus_candidate(server, leme_output_focused(server)));
  }
}

/*
 * Com cobertura activa a janela toma o ecrã todo; sem ela fica na área útil,
 * porque uma caixa inteira debaixo de uma barra só seria recortada.
 */
static struct leme_box leme_view_fullscreen_area(const struct leme_view *view) {
  const struct leme_output *output = leme_view_output(view);

  return view->server->config != NULL &&
                 view->server->config->fullscreen_covers ==
                     LEME_FULLSCREEN_COVERS_NONE
             ? leme_output_usable_box(output)
             : leme_output_full_box(output);
}

static bool leme_view_adopt_to_output(struct leme_view *view,
                                      struct leme_output *output, bool follow,
                                      bool warp) {
  struct leme_server *server = view->server;
  struct leme_output *source = leme_view_output(view);
  struct leme_tags *destination = leme_output_tags(output);

  if (destination == NULL || source == output) {
    return false;
  }
  if (!leme_tags_adopt_view(destination, view, 0)) {
    return false;
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING &&
      !view->fullscreen) {
    leme_render_view_set_box(view, view->box);
  }
  if (view->fullscreen) {
    view->box = leme_view_fullscreen_area(view);
    leme_render_view_set_box(view, view->box);
  }
  leme_view_refresh_begin(server);
  leme_view_arrange(server);
  if (follow) {
    leme_output_set_focused(server, output, warp);
    leme_view_focus(view);
  }
  if (source != NULL) {
    leme_tags_refresh_visibility(leme_output_tags(source));
  }
  leme_tags_refresh_visibility(destination);
  leme_view_refresh_end(server);
  return true;
}

bool leme_view_move_to_output(struct leme_view *view,
                              struct leme_output *output, bool follow) {
  struct leme_output *source;
  bool warp;

  if (view == NULL || output == NULL || view->unmanaged || !view->mapped ||
      leme_view_is_scratchpad(view)) {
    return false;
  }
  source = leme_view_output(view);
  if (leme_output_tags(output) == NULL || source == output) {
    return false;
  }
  const bool placed = leme_view_is_placed(view);
  const struct leme_box saved_restore = view->placement.restore_box;
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING &&
      source != NULL) {
    const struct leme_box from = leme_output_full_box(source);
    const struct leme_box to = leme_output_full_box(output);
    struct leme_box box = view->fullscreen ? view->saved_box
                          : placed         ? saved_restore
                                           : view->box;
    box.x = leme_view_desktop_offset(box.x, from.x, to.x);
    box.y = leme_view_desktop_offset(box.y, from.y, to.y);
    if (view->fullscreen) {
      view->saved_box =
          leme_view_policy_clamp_box(box, leme_output_usable_box(output));
    } else if (placed) {
      view->placement.restore_box = box;
    } else {
      view->box =
          leme_view_policy_clamp_box(box, leme_output_usable_box(output));
    }
  }
  warp = view->server->config == NULL ||
         view->server->config->output_policy.warp_cursor;
  const bool moved = leme_view_adopt_to_output(view, output, follow, warp);
  if (!moved && placed) {
    view->placement.restore_box = saved_restore;
  }
  return moved;
}

void leme_view_apply_late_rules(struct leme_view *view) {
  if (!view->mapped || view->unmanaged || leme_view_is_scratchpad(view) ||
      leme_view_is_sticky(view)) {
    return;
  }
  const struct leme_view_rules rules = leme_view_rules_match(
      view->server->config, leme_view_identity(view), leme_view_title(view));
  const uint32_t late =
      rules.fields & ~view->rule_fields &
      (LEME_WINDOW_RULE_TAG | LEME_WINDOW_RULE_OUTPUT |
       LEME_WINDOW_RULE_FLOATING | LEME_WINDOW_RULE_FULLSCREEN);

  if (late == 0) {
    return;
  }
  view->rule_fields |= late;
  if ((late & (LEME_WINDOW_RULE_TAG | LEME_WINDOW_RULE_OUTPUT)) != 0) {
    leme_input_pointer_grab_cancel_tiled(view->server);
  }
  if ((late & LEME_WINDOW_RULE_OUTPUT) != 0) {
    struct leme_output *output =
        leme_output_by_name(view->server, rules.output);

    if (output != NULL && output != leme_view_output(view)) {
      (void)leme_view_move_to_output(view, output, false);
    }
  }
  if ((late & LEME_WINDOW_RULE_TAG) != 0 && leme_view_output(view) != NULL) {
    struct leme_tags *tags = leme_output_tags(leme_view_output(view));

    if (leme_tags_move_view(tags, view, rules.tag_id)) {
      leme_tags_refresh_visibility(tags);
    }
  }
  if ((late & LEME_WINDOW_RULE_FLOATING) != 0) {
    (void)leme_view_set_floating(view, rules.floating);
  }
  if ((late & LEME_WINDOW_RULE_FULLSCREEN) != 0 && rules.fullscreen) {
    (void)leme_view_set_fullscreen(view, true);
  }
  leme_view_refresh_tag_focus(view->server);
}

bool leme_view_drop_to_output(struct leme_view *view,
                              struct leme_layout_detach **detach,
                              struct leme_output *output,
                              struct leme_view *target,
                              enum leme_direction direction) {
  struct leme_tags *destination;

  if (view == NULL || output == NULL || view->unmanaged || !view->mapped ||
      view->fullscreen) {
    return false;
  }
  destination = leme_output_tags(output);
  if (destination == NULL || leme_view_output(view) == output) {
    return false;
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
    return leme_view_adopt_to_output(view, output, true, false);
  }
  if (detach == NULL || *detach == NULL || !view->detached) {
    return false;
  }
  const bool rooted =
      leme_ownership_tag(view) != NULL &&
      leme_ownership_tag(view)->layout.kind == LEME_LAYOUT_DWINDLE;

  if (!leme_view_adopt_to_output(view, output, true, false)) {
    return false;
  }
  if (target != NULL && rooted &&
      leme_ownership_tag(view)->layout.kind == LEME_LAYOUT_DWINDLE) {
    return leme_view_commit_tiled_drag(view, detach, target, direction);
  }
  leme_layout_discard_detached(detach);
  view->detached = false;
  leme_layout_add_view(&leme_ownership_tag(view)->layout, NULL, view);
  leme_render_view_update_layer(view);
  leme_view_refresh_begin(view->server);
  leme_view_arrange(view->server);
  leme_tags_refresh_visibility(destination);
  leme_view_focus(view);
  leme_view_refresh_end(view->server);
  return true;
}

static void leme_view_set_initial_floating_box(struct leme_view *view,
                                               const struct leme_view *parent) {
  (void)leme_desk_decoration_sync(view);
  const struct leme_box area = leme_output_usable_box(leme_view_output(view));
  const struct leme_box anchor = parent == NULL ? area : parent->box;
  struct wlr_box geometry = {0};
  struct leme_box frame = {0};

  if (view->kind == LEME_VIEW_XDG) {
    geometry = view->xdg_toplevel->base->geometry;
  } else if (view->xwayland_surface != NULL) {
    geometry = (struct wlr_box){
        .x = view->xwayland_surface->x,
        .y = view->xwayland_surface->y,
        .width = view->xwayland_surface->width,
        .height = view->xwayland_surface->height,
    };
  }
  if (geometry.width > 0 && geometry.height > 0) {
    frame = leme_render_view_frame_box(
        view, (struct leme_box){
                  .x = view->kind == LEME_VIEW_XWAYLAND ? geometry.x : 0,
                  .y = view->kind == LEME_VIEW_XWAYLAND ? geometry.y : 0,
                  .width = geometry.width,
                  .height = geometry.height,
              });
  } else {
    frame.width = area.width / 2;
    frame.height = area.height / 2;
  }
  if (view->kind == LEME_VIEW_XWAYLAND && geometry.width > 0 &&
      geometry.height > 0 &&
      (view->unmanaged || view->xwayland_surface->size_hints == NULL ||
       (view->xwayland_surface->size_hints->flags &
        (XCB_ICCCM_SIZE_HINT_US_POSITION | XCB_ICCCM_SIZE_HINT_P_POSITION)) !=
           0)) {
    view->box = leme_view_policy_requested_box(frame, area, view->unmanaged);
  } else {
    view->box = leme_view_policy_center_box(frame, anchor, area);
  }
}

bool leme_view_map(struct leme_view *view,
                   const struct leme_view_map_options *options) {
  bool visible_destination;

  if (view == NULL || view->mapped || options == NULL ||
      (!options->durable_direct &&
       (options->tags == NULL || options->tag_id == 0))) {
    return false;
  }
  if (!options->durable_direct && !options->floating && !options->unmanaged) {
    leme_input_pointer_grab_cancel_tiled_on(view->server, options->tags,
                                            options->tag_id);
  }
  view->mapped = true;
  view->floating =
      options->floating || options->unmanaged || options->durable_direct;
  view->unmanaged = options->unmanaged;
  /* Criar a cena pode falhar, ao contrário de dar posse a uma tag.
   * Prepara-se antes de comprometer a vista com a tag, para que um
   * map falhado não deixe efeitos secundários. */
  leme_render_view_create(view);
  if (view->render_tree == NULL) {
    view->mapped = false;
    view->floating = false;
    view->unmanaged = false;
    return false;
  }
  if (options->durable_direct) {
    wlr_scene_node_set_enabled(&view->render_tree->node, false);
    leme_render_view_set_activated(view, false);
    leme_public_server_view_mapped(view);
    return true;
  }
  if (options->unmanaged) {
    leme_ownership_set_unmanaged_output(view, options->tags->output);
    leme_view_set_initial_floating_box(view, options->parent);
    leme_render_view_set_activated(view, false);
    leme_render_view_set_box(view, view->box);
    leme_render_view_animate(view, LEME_ANIMATION_OPEN);
    return true;
  }
  if (!leme_tags_assign_view_to(options->tags, view, options->tag_id)) {
    leme_render_view_destroy(view);
    view->mapped = false;
    view->floating = false;
    view->unmanaged = false;
    return false;
  }
  leme_public_server_view_mapped(view);
  leme_view_update_tiled(view);
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
    leme_view_set_initial_floating_box(view, options->parent);
  }
  leme_render_view_set_activated(view, false);
  leme_view_refresh_begin(view->server);
  leme_view_arrange(view->server);
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
    leme_render_view_update_layer(view);
    leme_render_view_set_box(view, view->box);
  }
  visible_destination =
      options->tags == leme_focused_tags(view->server) &&
      !options->tags->focused_is_candidate &&
      leme_ownership_tag(view)->id == options->tags->focused_id;
  if (!view->unmanaged && visible_destination) {
    leme_view_focus(view);
  }
  leme_tags_refresh_visibility(options->tags);
  leme_view_refresh_end(view->server);
  leme_render_view_animate(view, LEME_ANIMATION_OPEN);
  leme_publication_invalidate(view->server);
  return true;
}

void leme_view_unmap(struct leme_view *view) {
  struct leme_server *server;
  struct leme_container *reflow =
      view != NULL && view->container != NULL && view->container->count > 2
          ? view->container
          : NULL;
  const bool hidden = leme_view_is_minimized(view) ||
                      (view != NULL && leme_view_is_scratchpad(view) &&
                       !leme_view_is_shown_scratchpad(view));

  if (view == NULL || !view->mapped) {
    return;
  }
  server = view->server;
  leme_desk_buttons_invalidate_view(view);
  /* Um scratchpad exposto continua dono da saída onde aparece até o
   * instantâneo de fecho estar pronto. Os escondidos nunca criam
   * instantâneos. */
  if (!hidden) {
    leme_render_view_animate(view, LEME_ANIMATION_CLOSE);
  }
  leme_container_remove_view(view);
  if (reflow != NULL) {
    leme_animation_manager_set_gate(&server->animations, view->animation_state,
                                    reflow->animation_gate);
  }
  leme_scratchpad_handle_unmap(view);
  leme_sticky_handle_unmap(view);
  leme_input_pointer_grab_cancel_view(view);
  leme_view_focus_history_remove(view);
  view->mapped = false;
  view->minimized = false;
  leme_placement_forget(&view->placement);
  view->configured_box_valid = false;
  if (server->focused_view == view) {
    leme_view_clear_focus(server);
  }
  if (server->hovered_view == view) {
    server->hovered_view = NULL;
  }
  leme_tags_remove_view(view);
  leme_render_view_destroy(view);
  if (view->unmanaged && server->focused_view != NULL) {
    leme_input_pointer_rebase(server);
    leme_view_focus_ex(server->focused_view, false);
  } else {
    leme_view_refresh_tag_focus(server);
  }
  leme_public_server_invalidate(server);
  leme_publication_invalidate(server);
}

void leme_view_destroy_core(struct leme_view *view) {
  if (view == NULL) {
    return;
  }
  leme_toplevel_untrack(view);
  leme_decoration_protocol_view_destroy(view);
  leme_view_unmap(view);
  if (leme_ownership_tag(view) != NULL) {
    leme_tags_remove_view(view);
  }
  leme_render_view_destroy(view);
  leme_view_focus_history_remove(view);
  if (view->link.next != NULL) {
    wl_list_remove(&view->link);
    wl_list_init(&view->link);
  }
  view->public_meta.urgent = false;
  view->public_meta.urgent_since = 0;
  leme_public_server_invalidate(view->server);
  leme_publication_invalidate(view->server);
}

static void leme_view_focus_eligible(struct leme_view *view, bool raise) {
  struct leme_server *server;

  server = view->server;
  if (!raise && server->focused_view == view && server->seat != NULL &&
      server->seat->keyboard_state.focused_surface == leme_view_surface(view)) {
    return;
  }
  if (leme_session_locked(server)) {
    return;
  }
  if (leme_layer_keyboard_is_exclusive(server)) {
    return;
  }
  leme_layer_release_for_view(server);
  if (server->focused_view != view) {
    leme_desk_owner_cancel(server);
    if (server->focused_view != NULL) {
      leme_view_set_activated(server->focused_view, false);
    }
    leme_view_set_activated(view, true);
    server->focused_view = view;
    leme_zoom_focus_view(server, view);
    leme_public_server_view_focused(view, true);
  } else {
    leme_public_server_view_focused(view, false);
  }
  if (leme_ownership_tag(view) != NULL) {
    leme_ownership_tag(view)->focused_view = view;
  }
  if (leme_ownership_tag(view) != NULL || leme_view_is_sticky(view)) {
    leme_view_focus_history_remove(view);
    wl_list_insert(&server->focus_history, &view->focus_link);
  }
  leme_container_focus_view(view);
  if (raise) {
    if (leme_view_is_sticky(view)) {
      leme_sticky_raise_group(view);
    } else {
      leme_render_view_focus(view);
    }
  }
  leme_input_keyboard_enter(server, leme_view_surface(view));
  leme_input_protocols_update_keyboard_focus(server);
  leme_publication_invalidate(server);
}

void leme_view_focus_ex(struct leme_view *view, bool raise) {
  if (view != NULL && leme_ownership_focus_eligible(view)) {
    leme_view_focus_eligible(view, raise);
  }
}

void leme_view_focus(struct leme_view *view) { leme_view_focus_ex(view, true); }

void leme_view_focus_unmanaged_xwayland(struct leme_view *view) {
  if (view != NULL && view->mapped && view->unmanaged &&
      view->kind == LEME_VIEW_XWAYLAND &&
      leme_ownership_kind(view) == LEME_VIEW_OWNER_NONE &&
      leme_ownership_effective_output(view) != NULL &&
      !leme_session_locked(view->server) &&
      !leme_layer_keyboard_is_exclusive(view->server)) {
    leme_layer_release_for_view(view->server);
    leme_desk_owner_cancel(view->server);
    leme_render_view_focus(view);
    leme_input_keyboard_enter(view->server, leme_view_surface(view));
    leme_input_protocols_update_keyboard_focus(view->server);
  }
}

static bool leme_view_focus_across_outputs(struct leme_server *server,
                                           enum leme_direction direction) {
  struct leme_output *adjacent;
  struct leme_view *target;
  bool warp;

  if (server->config != NULL &&
      !server->config->output_policy.cross_output_focus) {
    return false;
  }
  adjacent =
      leme_output_adjacent(server, leme_output_focused(server), direction);
  if (adjacent == NULL) {
    return false;
  }
  warp = server->config == NULL || server->config->output_policy.warp_cursor;
  leme_output_set_focused(server, adjacent, warp);
  target = server->focused_view;
  if (warp && server->cursor != NULL && target != NULL &&
      leme_view_output(target) == adjacent) {
    wlr_cursor_warp(server->cursor, NULL,
                    target->box.x + target->box.width / 2.0,
                    target->box.y + target->box.height / 2.0);
  }
  return true;
}

bool leme_view_focus_direction(struct leme_server *server,
                               enum leme_direction direction) {
  struct leme_tags *tags = leme_focused_tags(server);
  struct leme_tag *current;
  struct leme_view *origin = NULL;
  struct leme_view *target;

  if (tags == NULL || tags->focused_is_candidate) {
    return false;
  }
  current = tags->table[tags->focused_id];
  if (current == NULL) {
    return false;
  }
  if (server->focused_view != NULL && server->focused_view->mapped &&
      !server->focused_view->unmanaged &&
      leme_ownership_tag(server->focused_view) == current) {
    origin = server->focused_view;
  }
  target = leme_tags_directional_view(tags, origin, direction, false);
  if (target == NULL) {
    return leme_view_focus_across_outputs(server, direction);
  }
  leme_view_focus(target);
  return server->focused_view == target;
}

bool leme_view_focus_previous(struct leme_server *server) {
  struct leme_tags *tags = leme_focused_tags(server);
  struct leme_tag *current;
  struct leme_view *view;

  if (tags == NULL || tags->focused_is_candidate) {
    return false;
  }
  current = tags->table[tags->focused_id];
  if (current == NULL) {
    return false;
  }
  wl_list_for_each(view, &server->focus_history, focus_link) {
    const bool current_tag = leme_ownership_tag(view) == current;
    const bool visible_sticky =
        leme_view_is_sticky(view) &&
        leme_ownership_effective_output(view) == leme_output_focused(server);

    if (view != server->focused_view && leme_ownership_focus_eligible(view) &&
        (current_tag || visible_sticky)) {
      leme_view_focus(view);
      return server->focused_view == view;
    }
  }
  return false;
}

bool leme_view_focus_cycle(struct leme_server *server, bool backward) {
  struct leme_tags *tags = leme_focused_tags(server);
  const struct leme_tag *current = tags == NULL || tags->focused_is_candidate
                                       ? NULL
                                       : tags->table[tags->focused_id];
  if (current == NULL) {
    return false;
  }
  struct leme_view *first = NULL;
  struct leme_view *last = NULL;
  struct leme_view *before = NULL;
  struct leme_view *after = NULL;
  bool seen = false;
  struct leme_view *view;
  wl_list_for_each(view, &server->views, link) {
    if (view == server->focused_view) {
      seen = true;
      continue;
    }
    const bool visible_sticky =
        leme_view_is_sticky(view) &&
        leme_ownership_effective_output(view) == leme_output_focused(server);
    if (!leme_ownership_focus_eligible(view) ||
        (leme_ownership_tag(view) != current && !visible_sticky)) {
      continue;
    }
    first = first == NULL ? view : first;
    last = view;
    if (!seen) {
      before = view;
    } else if (after == NULL) {
      after = view;
    }
  }
  struct leme_view *target = backward ? (before != NULL ? before : last)
                                      : (after != NULL ? after : first);
  if (target == NULL) {
    return false;
  }
  leme_view_focus(target);
  return server->focused_view == target;
}

bool leme_view_move_direction(struct leme_server *server,
                              enum leme_direction direction, int amount) {
  struct leme_tags *tags;
  struct leme_view *view;
  struct leme_tag *current;

  if (server == NULL || amount <= 0 || server->focused_view == NULL) {
    return false;
  }
  view = server->focused_view;
  if (view->container != NULL) {
    return leme_container_swap_direction(view, direction);
  }
  if (!view->mapped || view->unmanaged || view->fullscreen ||
      leme_view_is_placed(view) ||
      leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_CONTAINER) {
    return false;
  }
  if (leme_view_is_shown_scratchpad(view)) {
    return leme_scratchpad_apply_shown_box(
        view, leme_layout_move_box(view->box, direction, amount), false);
  }
  if (leme_view_is_scratchpad(view)) {
    return false;
  }
  if (leme_view_is_sticky(view)) {
    return leme_sticky_apply_box(
        view, leme_layout_move_box(view->box, direction, amount), false);
  }
  tags = leme_focused_tags(server);
  if (tags == NULL || tags->focused_is_candidate) {
    return false;
  }
  current = tags->table[tags->focused_id];
  if (leme_ownership_tag(view) == NULL || leme_ownership_tag(view) != current) {
    return false;
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
    view->box = leme_layout_move_box(view->box, direction, amount);
    leme_render_view_set_box(view, view->box);
    return true;
  }
  leme_input_pointer_grab_cancel_tiled(server);
  if (leme_tags_swap_directional(tags, view, direction)) {
    leme_view_arrange(server);
    return true;
  }
  if (server->config != NULL &&
      server->config->output_policy.cross_output_move) {
    struct leme_output *adjacent =
        leme_output_adjacent(server, leme_output_focused(server), direction);

    if (adjacent != NULL) {
      return leme_view_move_to_output(view, adjacent, true);
    }
  }
  return true;
}

bool leme_view_begin_tiled_drag(struct leme_view *view,
                                struct leme_layout_detach **detach) {
  struct leme_tags *tags;
  struct leme_box box;

  if (view == NULL || detach == NULL || *detach != NULL || !view->mapped ||
      view->unmanaged ||
      leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_TAG_LAYOUT ||
      view->detached || view->fullscreen || leme_ownership_tag(view) == NULL) {
    return false;
  }
  tags = leme_focused_tags(view->server);
  if (tags == NULL || tags->focused_is_candidate || tags->focused_id == 0 ||
      tags->focused_id > tags->max_tags ||
      tags->table[tags->focused_id] != leme_ownership_tag(view)) {
    return false;
  }
  box = view->box;
  *detach = leme_layout_detach_view(&leme_ownership_tag(view)->layout, view);
  if (*detach == NULL) {
    return false;
  }
  view->detached = true;
  leme_render_view_update_layer(view);
  leme_view_arrange(view->server);
  view->box = box;
  leme_render_view_set_box(view, view->box);
  return true;
}

bool leme_view_commit_tiled_drag(struct leme_view *view,
                                 struct leme_layout_detach **detach,
                                 struct leme_view *target,
                                 enum leme_direction direction) {
  if (view == NULL || detach == NULL || *detach == NULL || !view->detached ||
      leme_ownership_tag(view) == NULL || target == NULL ||
      leme_ownership_tag(target) != leme_ownership_tag(view) ||
      !target->mapped ||
      leme_view_geometry_owner(target) != LEME_VIEW_GEOMETRY_TAG_LAYOUT ||
      target->detached || target->fullscreen) {
    return false;
  }
  struct leme_tag *tag = leme_ownership_tag(view);

  if (leme_layout_listed(&tag->layout)) {
    if (!leme_tags_swap_list_order(tag, view, target)) {
      return false;
    }
    leme_layout_discard_detached(detach);
  } else if (!leme_layout_insert_detached(&tag->layout.root, detach, target,
                                          direction)) {
    return false;
  }
  view->detached = false;
  leme_render_view_update_layer(view);
  leme_view_refresh_begin(view->server);
  leme_view_arrange(view->server);
  leme_tags_refresh_visibility(leme_output_tags(leme_view_output(view)));
  leme_view_focus(view);
  leme_view_refresh_end(view->server);
  return true;
}

bool leme_view_restore_tiled_drag(struct leme_view *view,
                                  struct leme_layout_detach **detach) {
  bool restored;

  if (view == NULL || detach == NULL) {
    return false;
  }
  restored = *detach == NULL ||
             (leme_ownership_tag(view) != NULL &&
              leme_layout_restore_view(&leme_ownership_tag(view)->layout.root,
                                       detach));
  if (!restored) {
    wlr_log(WLR_ERROR, "%s",
            "leme: tiled drag transaction could not be restored");
    leme_layout_discard_detached(detach);
    view->detached = false;
    view->floating = true;
    leme_view_update_tiled(view);
    leme_render_view_update_layer(view);
    leme_render_view_set_box(view, view->box);
  } else {
    view->detached = false;
    leme_render_view_update_layer(view);
  }
  if (leme_focused_tags(view->server) != NULL) {
    leme_view_refresh_begin(view->server);
    leme_view_arrange(view->server);
    leme_tags_refresh_visibility(leme_output_tags(leme_view_output(view)));
    leme_view_refresh_end(view->server);
  }
  if (view->mapped) {
    leme_view_focus(view);
  }
  return restored;
}

void leme_view_discard_tiled_drag(struct leme_view *view,
                                  struct leme_layout_detach **detach) {
  if (view == NULL || detach == NULL) {
    return;
  }
  leme_layout_discard_detached(detach);
  view->detached = false;
}

bool leme_view_set_floating(struct leme_view *view, bool floating) {
  if (view == NULL || leme_view_is_scratchpad(view) ||
      leme_view_is_sticky(view) ||
      leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_CONTAINER) {
    return false;
  }
  if (leme_ownership_tag(view) == NULL || view->floating == floating ||
      view->fullscreen) {
    return view->floating == floating;
  }
  leme_input_pointer_grab_cancel_tiled(view->server);
  if (!floating) {
    leme_input_pointer_grab_cancel_view(view);
  }
  if (floating) {
    leme_layout_remove_view(&leme_ownership_tag(view)->layout, view);
    view->floating = true;
    if (view->float_box.width > 0 && view->float_box.height > 0) {
      view->box = leme_view_policy_clamp_box(
          view->float_box, leme_output_usable_box(leme_view_output(view)));
    } else if (view->box.width <= 0 || view->box.height <= 0) {
      leme_view_set_initial_floating_box(view, NULL);
    }
  } else {
    view->float_box = view->box;
    view->floating = false;
    leme_layout_add_view(
        &leme_ownership_tag(view)->layout,
        leme_tags_insert_anchor(leme_ownership_tag(view), view), view);
  }
  leme_view_update_tiled(view);
  leme_render_view_update_layer(view);
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
    leme_render_view_set_box(view, view->box);
  }
  leme_view_refresh_begin(view->server);
  leme_view_arrange(view->server);
  leme_tags_refresh_visibility(leme_output_tags(leme_view_output(view)));
  leme_view_refresh_end(view->server);
  return true;
}

void leme_view_refresh_fullscreen(struct leme_server *server) {
  struct leme_view *view;

  if (server == NULL || server->views.next == NULL) {
    return;
  }
  wl_list_for_each(view, &server->views, link) {
    struct leme_box area;

    if (!view->mapped || !view->fullscreen) {
      continue;
    }
    area = leme_view_fullscreen_area(view);
    if (area.width == view->box.width && area.height == view->box.height &&
        area.x == view->box.x && area.y == view->box.y) {
      continue;
    }
    view->box = area;
    leme_render_view_set_box(view, area);
  }
}

static const struct leme_view *
leme_view_transient_parent(const struct leme_view *view) {
  const struct leme_view *candidate;

  if (view->kind == LEME_VIEW_XWAYLAND) {
    return leme_xwayland_public_parent(view);
  }
  if (view->xdg_toplevel == NULL || view->xdg_toplevel->parent == NULL) {
    return NULL;
  }
  wl_list_for_each(candidate, &view->server->views, link) {
    if (candidate->kind == LEME_VIEW_XDG &&
        candidate->xdg_toplevel == view->xdg_toplevel->parent) {
      return candidate;
    }
  }
  return NULL;
}

bool leme_view_is_transient_of(const struct leme_view *view,
                               const struct leme_view *ancestor) {
  for (const struct leme_view *parent = leme_view_transient_parent(view);
       parent != NULL; parent = leme_view_transient_parent(parent)) {
    if (parent == ancestor) {
      return true;
    }
  }
  return false;
}

static struct leme_view *
leme_view_tag_fullscreen(const struct leme_view *view) {
  struct leme_tag *tag = leme_ownership_tag(view);
  struct leme_view *other;

  if (tag == NULL) {
    return NULL;
  }
  wl_list_for_each(other, &tag->views, tag_link) {
    if (other != view && other->mapped && other->fullscreen) {
      return other;
    }
  }
  return NULL;
}

bool leme_view_set_fullscreen(struct leme_view *view, bool fullscreen) {
  struct leme_box area;

  if (view == NULL) {
    return false;
  }
  if (leme_view_is_scratchpad(view)) {
    view->fullscreen = false;
    leme_view_ack_fullscreen(view, false);
    return false;
  }
  if (fullscreen && leme_view_is_sticky(view)) {
    return leme_sticky_enter_fullscreen(view);
  }
  if (leme_ownership_tag(view) == NULL) {
    return false;
  }
  if (view->fullscreen == fullscreen) {
    return true;
  }
  if (fullscreen) {
    struct leme_view *previous = leme_view_tag_fullscreen(view);

    if (previous != NULL) {
      leme_view_set_fullscreen(previous, false);
    }
  }
  leme_render_output_animations_finish(leme_view_output(view));
  leme_input_pointer_grab_cancel_tiled(view->server);
  if (fullscreen) {
    leme_input_pointer_grab_cancel_view(view);
    view->saved_box = view->box;
  }
  view->fullscreen = fullscreen;
  if (fullscreen) {
    view->minimized = false;
  }
  leme_view_update_tiled(view);
  leme_render_view_update_layer(view);
  leme_view_ack_fullscreen(view, fullscreen);
  leme_view_refresh_begin(view->server);
  if (fullscreen) {
    area = leme_view_fullscreen_area(view);
    view->box = area;
    leme_render_view_set_box(view, area);
  } else {
    if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_FLOATING) {
      view->box = view->saved_box;
      leme_view_configure(view, leme_render_view_content_box(view, view->box));
      leme_render_view_set_box(view, view->box);
    } else {
      leme_view_arrange(view->server);
    }
  }
  leme_render_view_set_activated(view, view == view->server->focused_view);
  leme_tags_refresh_visibility(leme_output_tags(leme_view_output(view)));
  leme_view_refresh_end(view->server);
  return true;
}

bool leme_view_resize(struct leme_view *view, enum leme_resize_edge edge,
                      int amount) {
  struct leme_box area;
  int limit;

  if (view == NULL || view->fullscreen || leme_view_is_placed(view) ||
      amount == 0 ||
      (!leme_view_is_shown_scratchpad(view) && !leme_view_is_sticky(view) &&
       leme_ownership_tag(view) == NULL)) {
    return false;
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_CONTAINER) {
    if (!leme_container_action_allowed(view) ||
        !leme_layout_resize(
            &view->container->layout, view, edge, amount,
            leme_container_content_box(view->container, view->container->box),
            leme_view_min_length)) {
      return false;
    }
    view->container->generation++;
    leme_container_arrange(view->container, true);
    return true;
  }
  if (leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_TAG_LAYOUT) {
    leme_input_pointer_grab_cancel_tiled(view->server);
    if (!leme_layout_resize(&leme_ownership_tag(view)->layout, view, edge,
                            amount,
                            leme_tags_tiled_area(
                                leme_ownership_tag(view),
                                leme_output_usable_box(leme_view_output(view))),
                            leme_view_min_length)) {
      return false;
    }
    leme_view_arrange(view->server);
    return true;
  }

  area = leme_output_usable_box(leme_view_output(view));
  view->box = leme_view_policy_clamp_box(view->box, area);
  const bool horizontal = edge == LEME_RESIZE_LEFT || edge == LEME_RESIZE_RIGHT;
  const int length = horizontal ? view->box.width : view->box.height;
  int min_length = leme_view_min_length(view, horizontal ? LEME_SPLIT_HORIZONTAL
                                                         : LEME_SPLIT_VERTICAL);

  if (min_length < 1) {
    min_length = 1;
  }
  if (amount < 0 && length + amount < min_length) {
    amount = length < min_length ? 0 : min_length - length;
  }
  if (edge == LEME_RESIZE_LEFT) {
    limit = view->box.x - area.x;
    if (amount > limit) {
      amount = limit;
    }
    view->box.x -= amount;
    view->box.width += amount;
  } else if (edge == LEME_RESIZE_RIGHT) {
    limit = area.x + area.width - view->box.x - view->box.width;
    if (amount > limit) {
      amount = limit;
    }
    view->box.width += amount;
  } else if (edge == LEME_RESIZE_UP) {
    limit = view->box.y - area.y;
    if (amount > limit) {
      amount = limit;
    }
    view->box.y -= amount;
    view->box.height += amount;
  } else if (edge == LEME_RESIZE_DOWN) {
    limit = area.y + area.height - view->box.y - view->box.height;
    if (amount > limit) {
      amount = limit;
    }
    view->box.height += amount;
  } else {
    return false;
  }
  if (leme_view_is_shown_scratchpad(view)) {
    return leme_scratchpad_apply_shown_box(view, view->box, true);
  }
  if (leme_view_is_sticky(view)) {
    return leme_sticky_apply_box(view, view->box, true);
  }
  return leme_view_apply_interactive_box(view, view->box, true);
}

bool leme_view_apply_interactive_box(struct leme_view *view,
                                     struct leme_box box, bool resizing) {
  if (view == NULL || !view->mapped ||
      (leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_FLOATING &&
       !view->detached) ||
      view->fullscreen || leme_view_is_placed(view) ||
      (leme_view_is_scratchpad(view) && !leme_view_is_shown_scratchpad(view))) {
    return false;
  }
  if (leme_view_is_sticky(view)) {
    return leme_sticky_apply_box(view, box, resizing);
  }
  view->box = box;
  if (resizing && view->kind == LEME_VIEW_XDG) {
    leme_view_configure(view, leme_render_view_content_box(view, view->box));
  }
  leme_render_view_set_box(view, view->box);
  return true;
}

void leme_view_apply_layout_box(struct leme_view *view, struct leme_box box,
                                bool animate) {
  const struct leme_box from = view->box;

  if (view->fullscreen || leme_view_is_placed(view)) {
    return;
  }
  view->box = box;
  if (from.x != box.x || from.y != box.y || from.width != box.width ||
      from.height != box.height) {
    struct leme_box current = {0};
    if (animate || leme_render_view_animation_box(view, &current)) {
      leme_render_view_move(view, from, box);
    } else {
      leme_render_view_finish_move(view);
    }
  }
  leme_render_view_set_box(view, box);
}

struct leme_view *leme_view_by_public_id(struct leme_server *server,
                                         struct leme_public_id id) {
  if (server == NULL || id.serial == 0) {
    return NULL;
  }
  struct leme_view *view = NULL;
  wl_list_for_each(view, &server->views, link) {
    if (view->public_meta.id.serial == id.serial) {
      return view;
    }
  }
  return NULL;
}
