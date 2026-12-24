#include "mini/mini.h"

#include "core/server.h"
#include "desktop/owner.h"
#include "input/input.h"
#include "output/output.h"
#include "protocols/decoration.h"
#include "protocols/session.h"
#include "protocols/toplevel.h"
#include "render/render.h"
#include "shell/scratchpad.h"
#include "shell/view.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>

#define LEME_MINI_DRAG_DISTANCE 4.0

struct leme_mini_copy {
  struct wl_list link;
  struct wlr_scene_buffer *source;
  struct wlr_scene_buffer *buffer;
  struct wl_listener source_destroy;
  struct wl_listener output_sample;
};

struct leme_mini_walk {
  struct leme_mini *mini;
  struct wl_list *next;
  int x;
  int y;
};

static const struct leme_desk_owner leme_mini_owner;

static int64_t leme_mini_milliseconds(const struct timespec *time) {
  return (int64_t)time->tv_sec * 1000 + time->tv_nsec / 1000000;
}

static void leme_mini_copy_destroy(struct leme_mini_copy *copy) {
  wl_list_remove(&copy->source_destroy.link);
  wl_list_remove(&copy->output_sample.link);
  wl_list_remove(&copy->link);
  wlr_scene_node_destroy(&copy->buffer->node);
  free(copy);
}

static void leme_mini_drop_copies(struct leme_mini *mini,
                                  struct wl_list *first) {
  while (first != &mini->copies) {
    struct leme_mini_copy *copy = wl_container_of(first, copy, link);

    first = first->next;
    leme_mini_copy_destroy(copy);
  }
}

static void leme_mini_copy_handle_source_destroy(struct wl_listener *listener,
                                                 void *data) {
  struct leme_mini_copy *copy = wl_container_of(listener, copy, source_destroy);

  (void)data;
  leme_mini_copy_destroy(copy);
}

static void leme_mini_copy_handle_output_sample(struct wl_listener *listener,
                                                void *data) {
  struct leme_mini_copy *copy = wl_container_of(listener, copy, output_sample);
  const struct wlr_scene_output_sample_event *event = data;
  struct wlr_output *output = event->output->output;
  struct wlr_surface *surface =
      wlr_scene_surface_try_from_buffer(copy->source)->surface;
  struct wlr_linux_drm_syncobj_surface_v1_state *state =
      wlr_linux_drm_syncobj_v1_get_surface_state(surface);

  wlr_presentation_surface_textured_on_output(surface, output);
  if (state != NULL && event->release_timeline != NULL) {
    (void)wlr_linux_drm_syncobj_v1_state_add_release_point(
        state, event->release_timeline, event->release_point,
        output->event_loop);
  }
}

static struct leme_mini_copy *
leme_mini_copy_create(struct leme_mini *mini, struct wlr_scene_buffer *source) {
  struct leme_mini_copy *copy = calloc(1, sizeof(*copy));

  if (copy == NULL) {
    return NULL;
  }
  copy->buffer = wlr_scene_buffer_create(mini->content, NULL);
  if (copy->buffer == NULL) {
    free(copy);
    return NULL;
  }
  copy->source = source;
  copy->source_destroy.notify = leme_mini_copy_handle_source_destroy;
  wl_signal_add(&source->node.events.destroy, &copy->source_destroy);
  copy->output_sample.notify = leme_mini_copy_handle_output_sample;
  wl_signal_add(&copy->buffer->events.output_sample, &copy->output_sample);
  wl_list_insert(mini->copies.prev, &copy->link);
  return copy;
}

static void leme_mini_copy_update(const struct leme_mini *mini,
                                  struct leme_mini_copy *copy,
                                  struct wlr_surface *surface, int x, int y) {
  const struct wlr_scene_buffer *source = copy->source;
  const int left = (int)lround(x * mini->scale);
  const int top = (int)lround(y * mini->scale);
  const int right = (int)lround((x + source->dst_width) * mini->scale);
  const int bottom = (int)lround((y + source->dst_height) * mini->scale);

  leme_animation_copy_buffer_state(copy->buffer, source);
  wlr_scene_buffer_set_dest_size(copy->buffer, right > left ? right - left : 1,
                                 bottom > top ? bottom - top : 1);
  wlr_scene_node_set_position(&copy->buffer->node, left, top);
#ifdef LEME_HAVE_EFFECTS
  if (surface == leme_view_surface(mini->view)) {
    const struct wlr_box rounded = {
        .x = -left - mini->insets.left,
        .y = -top - mini->insets.top,
        .width = mini->picture.width + mini->insets.left + mini->insets.right,
        .height = mini->picture.height + mini->insets.top + mini->insets.bottom,
    };

    wlr_scene_buffer_set_corner_radius(copy->buffer, (float)mini->radius);
    wlr_scene_buffer_set_corner_box(copy->buffer, &rounded);
  }
#endif
  if (copy->buffer->buffer != source->buffer) {
    const struct wlr_linux_drm_syncobj_surface_v1_state *state =
        wlr_linux_drm_syncobj_v1_get_surface_state(surface);
    struct wlr_scene_buffer_set_buffer_options options = {
        .damage = &surface->buffer_damage,
    };

    if (state != NULL) {
      options.wait_timeline = state->acquire_timeline;
      options.wait_point = state->acquire_point;
    }
    wlr_scene_buffer_set_buffer_with_options(copy->buffer, source->buffer,
                                             &options);
  }
}

static void leme_mini_visit(struct wlr_scene_buffer *source, int sx, int sy,
                            void *data) {
  struct leme_mini_walk *walk = data;
  struct leme_mini *mini = walk->mini;
  const struct wlr_scene_surface *scene_surface =
      wlr_scene_surface_try_from_buffer(source);
  struct leme_mini_copy *copy = NULL;

  if (scene_surface == NULL || source->buffer == NULL ||
      wlr_surface_get_root_surface(scene_surface->surface) !=
          leme_view_surface(mini->view)) {
    return;
  }
  if (walk->next != &mini->copies) {
    copy = wl_container_of(walk->next, copy, link);
    if (copy->source != source) {
      leme_mini_drop_copies(mini, walk->next);
      copy = NULL;
    }
  }
  if (copy == NULL) {
    copy = leme_mini_copy_create(mini, source);
    if (copy == NULL) {
      walk->next = &mini->copies;
      return;
    }
  }
  walk->next = copy->link.next;
  leme_mini_copy_update(mini, copy, scene_surface->surface, sx - walk->x,
                        sy - walk->y);
}

static void leme_mini_refresh(struct leme_mini *mini) {
  const struct leme_box content =
      leme_render_view_content_box(mini->view, mini->view->box);
  struct leme_mini_walk walk = {
      .mini = mini,
      .next = mini->copies.next,
      .x = content.x - mini->view->box.x,
      .y = content.y - mini->view->box.y,
  };

  wlr_scene_node_for_each_buffer(&mini->view->scene_tree->node, leme_mini_visit,
                                 &walk);
  leme_mini_drop_copies(mini, walk.next);
}

static void leme_mini_find_callback(struct wlr_surface *surface, int sx, int sy,
                                    void *data) {
  bool *waiting = data;

  (void)sx;
  (void)sy;
  *waiting = *waiting || !wl_list_empty(&surface->current.frame_callback_list);
}

static void leme_mini_send_frame_done(struct wlr_surface *surface, int sx,
                                      int sy, void *data) {
  (void)sx;
  (void)sy;
  wlr_surface_send_frame_done(surface, data);
}

static int leme_mini_handle_timer(void *data) {
  struct leme_mini *mini = data;
  struct timespec now;

  mini->armed = false;
  if (mini->shown) {
    clock_gettime(CLOCK_MONOTONIC, &now);
    mini->drawn_ms = leme_mini_milliseconds(&now);
    wlr_surface_for_each_surface(leme_view_surface(mini->view),
                                 leme_mini_send_frame_done, &now);
  }
  return 0;
}

static void leme_mini_schedule(struct leme_mini *mini) {
  struct timespec now;
  bool waiting = false;

  if (mini->armed) {
    return;
  }
  wlr_surface_for_each_surface(leme_view_surface(mini->view),
                               leme_mini_find_callback, &waiting);
  if (!waiting) {
    return;
  }
  clock_gettime(CLOCK_MONOTONIC, &now);
  const int64_t delay = mini->drawn_ms + 1000 / mini->server->config->mini.fps -
                        leme_mini_milliseconds(&now);

  wl_event_source_timer_update(mini->timer, delay > 0 ? (int)delay : 1);
  mini->armed = true;
}

static bool leme_mini_output_usable(const struct leme_output *output) {
  return output != NULL && output->wlr_output->enabled;
}

static bool leme_mini_resolve_output(struct leme_mini *mini) {
  if (!leme_mini_output_usable(mini->output)) {
    mini->output = NULL;
    mini->placed = false;
  }
  if (!mini->placed) {
    struct leme_output *home = leme_view_output(mini->view);

    if (leme_mini_output_usable(home)) {
      mini->output = home;
    } else if (mini->output == NULL) {
      mini->output = leme_output_focused(mini->server);
    }
  }
  return leme_mini_output_usable(mini->output);
}

static bool leme_mini_wanted(const struct leme_mini *mini) {
  const struct leme_server *server = mini->server;

  return server->overview == NULL && !leme_session_locked(server) &&
         !leme_view_on_screen(mini->view) &&
         !leme_output_has_fullscreen(mini->output);
}

static void leme_mini_arrange(struct leme_mini *mini) {
  const struct leme_config *config = mini->server->config;
  const struct leme_box area = leme_output_usable_box(mini->output);
  const struct leme_box content =
      leme_render_view_content_box(mini->view, mini->view->box);
  const struct leme_gaps insets = leme_decoration_protocol_mini_insets(mini);
  const int border = leme_decoration_protocol_mini_replaces_border(mini)
                         ? 0
                         : config->border_width;
  const int across = 2 * border + insets.left + insets.right;
  const int along = 2 * border + insets.top + insets.bottom;
  const int margin = config->mini.margin;
  const bool right = mini->corner == LEME_MINI_CORNER_TOP_RIGHT ||
                     mini->corner == LEME_MINI_CORNER_BOTTOM_RIGHT;
  const bool bottom = mini->corner == LEME_MINI_CORNER_BOTTOM_LEFT ||
                      mini->corner == LEME_MINI_CORNER_BOTTOM_RIGHT;
  const double width = fmax(content.width, 1.0);
  const double height = fmax(content.height, 1.0);
  const struct leme_box before = mini->picture;
  const int inset_x = before.x - mini->frame.x;
  const int inset_y = before.y - mini->frame.y;
  struct leme_render_view_frame_nodes nodes = {
      .content = mini->content,
      .margins = insets,
  };

  mini->insets = insets;
  mini->scale = config->mini.size / fmax(width, height);
  mini->scale = fmin(mini->scale, (area.width - 2 * margin - across) / width);
  mini->scale = fmin(mini->scale, (area.height - 2 * margin - along) / height);
  mini->scale = fmax(mini->scale, 0.0);
  mini->picture.width = (int)fmax(1.0, round(width * mini->scale));
  mini->picture.height = (int)fmax(1.0, round(height * mini->scale));
  mini->frame.width = mini->picture.width + across;
  mini->frame.height = mini->picture.height + along;
  mini->frame.x = right ? area.x + area.width - margin - mini->frame.width
                        : area.x + margin;
  mini->frame.y = bottom ? area.y + area.height - margin - mini->frame.height
                         : area.y + margin;
  if (mini->dragging) {
    mini->frame.x = (int)lround(mini->server->cursor->x) - mini->grab_x;
    mini->frame.y = (int)lround(mini->server->cursor->y) - mini->grab_y;
  }

  const int limit =
      (mini->frame.width < mini->frame.height ? mini->frame.width
                                              : mini->frame.height) /
      2;
  const int radius =
      config->corner_radius < limit ? config->corner_radius : limit;

  mini->radius = radius > border ? radius - border : 0;
  for (size_t index = 0; index < LEME_ARRAY_LENGTH(mini->border); index++) {
    nodes.border[index] = mini->border[index];
    wlr_scene_rect_set_color(mini->border[index], config->border_inactive);
  }
  leme_render_view_layout_frame(&nodes, mini->frame, border, radius, NULL);
  wlr_scene_node_set_position(&mini->tree->node, mini->frame.x, mini->frame.y);
  mini->picture.x = mini->frame.x + border + insets.left;
  mini->picture.y = mini->frame.y + border + insets.top;
  if (inset_x != border + insets.left || inset_y != border + insets.top) {
    leme_decoration_protocol_mini_arrange(mini);
  }
  if (!mini->dragging && !leme_box_equal(before, mini->picture)) {
    leme_decoration_protocol_schedule(mini->server);
  }
}

static void leme_mini_release(struct leme_mini *mini) {
  mini->dragging = false;
  leme_desk_owner_release(mini->server, &leme_mini_owner);
}

void leme_mini_sync(struct leme_server *server) {
  struct leme_mini *mini = server->mini;

  if (mini == NULL) {
    return;
  }
  bool shown = false;

  if (leme_mini_resolve_output(mini)) {
    leme_mini_arrange(mini);
    shown = leme_mini_wanted(mini);
  }
  if (shown) {
    leme_mini_refresh(mini);
  }
  if (shown == mini->shown) {
    return;
  }
  mini->shown = shown;
  wlr_scene_node_set_enabled(&mini->tree->node, shown);
  if (shown) {
    leme_mini_schedule(mini);
  } else {
    leme_mini_drop_copies(mini, mini->copies.next);
    leme_mini_release(mini);
  }
  leme_input_pointer_rebase(server);
  leme_session_refresh_idle_inhibitors(server);
}

static void leme_mini_handle_motion(struct leme_server *server) {
  struct leme_mini *mini = server->mini;

  mini->dragging = mini->dragging || hypot(server->cursor->x - mini->press_x,
                                           server->cursor->y - mini->press_y) >=
                                         LEME_MINI_DRAG_DISTANCE;
  if (mini->dragging) {
    leme_mini_sync(server);
  }
}

static void leme_mini_drop(struct leme_mini *mini) {
  const struct leme_server *server = mini->server;
  struct leme_output *under =
      leme_output_at(mini->server, server->cursor->x, server->cursor->y);

  if (under != NULL) {
    mini->output = under;
    mini->placed = true;
  }
  const struct leme_box area = leme_output_usable_box(mini->output);
  const bool right = server->cursor->x >= area.x + area.width / 2.0;
  const bool bottom = server->cursor->y >= area.y + area.height / 2.0;

  mini->corner =
      bottom ? (right ? LEME_MINI_CORNER_BOTTOM_RIGHT
                      : LEME_MINI_CORNER_BOTTOM_LEFT)
             : (right ? LEME_MINI_CORNER_TOP_RIGHT : LEME_MINI_CORNER_TOP_LEFT);
}

static bool
leme_mini_handle_release(struct leme_server *server,
                         const struct wlr_pointer_button_event *event) {
  struct leme_mini *mini = server->mini;

  if (event->button != BTN_LEFT ||
      event->state != WL_POINTER_BUTTON_STATE_RELEASED) {
    return true;
  }
  const bool dragging = mini->dragging;

  wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button,
                                 event->state);
  leme_mini_release(mini);
  if (dragging) {
    leme_mini_drop(mini);
    leme_mini_sync(server);
    leme_decoration_protocol_schedule(server);
    leme_input_pointer_rebase(server);
  } else if (!mini->clickable) {
    return true;
  } else if (leme_view_is_scratchpad(mini->view) &&
             !leme_view_is_shown_scratchpad(mini->view)) {
    leme_scratchpad_reveal(mini->view, mini->output);
  } else {
    leme_toplevel_reveal_view(mini->view);
  }
  return true;
}

static void leme_mini_cancel(struct leme_server *server) {
  server->mini->dragging = false;
  leme_mini_sync(server);
}

static const struct leme_desk_owner leme_mini_owner = {
    .modal = true,
    .motion = leme_mini_handle_motion,
    .button = leme_mini_handle_release,
    .cancel = leme_mini_cancel,
};

static void leme_mini_grab(struct leme_mini *mini, bool clickable) {
  mini->clickable = clickable;
  mini->press_x = mini->server->cursor->x;
  mini->press_y = mini->server->cursor->y;
  mini->grab_x = (int)lround(mini->press_x) - mini->frame.x;
  mini->grab_y = (int)lround(mini->press_y) - mini->frame.y;
  leme_desk_owner_claim(mini->server, &leme_mini_owner, BTN_LEFT);
}

bool leme_mini_handle_button(struct leme_server *server,
                             const struct leme_render_hit *hit,
                             const struct wlr_pointer_button_event *event) {
  if (!hit->mini || hit->surface != NULL || event->button != BTN_LEFT ||
      !leme_input_idle(server)) {
    return false;
  }
  leme_mini_grab(server->mini, true);
  return true;
}

bool leme_mini_start_drag(struct leme_mini *mini, struct wlr_surface *origin,
                          uint32_t serial) {
  struct leme_server *server = mini->server;

  if (server->seat->pointer_state.grab_button != BTN_LEFT ||
      !leme_input_idle(server) ||
      !wlr_seat_validate_pointer_grab_serial(server->seat, origin, serial)) {
    return false;
  }
  leme_mini_grab(mini, false);
  return true;
}

bool leme_mini_shows(const struct leme_view *view) {
  const struct leme_mini *mini = view == NULL ? NULL : view->server->mini;

  return mini != NULL && mini->view == view && mini->shown;
}

void leme_mini_handle_view_commit(struct leme_view *view) {
  if (leme_mini_shows(view)) {
    leme_mini_refresh(view->server->mini);
    leme_mini_schedule(view->server->mini);
  }
}

void leme_mini_handle_view_destroy(struct leme_view *view) {
  if (view->server->mini != NULL && view->server->mini->view == view) {
    leme_mini_close(view->server);
  }
}

void leme_mini_handle_output_destroy(struct leme_output *output) {
  struct leme_mini *mini = output->server->mini;

  if (mini != NULL && mini->output == output) {
    mini->output = NULL;
  }
}

static void leme_mini_destroy(struct leme_mini *mini) {
  leme_decoration_protocol_mini_destroy(mini);
  leme_mini_release(mini);
  leme_mini_drop_copies(mini, mini->copies.next);
  if (mini->timer != NULL) {
    wl_event_source_remove(mini->timer);
  }
  if (mini->tree != NULL) {
    wlr_scene_node_destroy(&mini->tree->node);
  }
  free(mini);
}

void leme_mini_close(struct leme_server *server) {
  struct leme_mini *mini = server->mini;

  if (mini != NULL) {
    server->mini = NULL;
    leme_mini_destroy(mini);
    leme_session_refresh_idle_inhibitors(server);
  }
}

static struct leme_mini *leme_mini_create(struct leme_view *view) {
  struct leme_server *server = view->server;
  struct leme_mini *mini = calloc(1, sizeof(*mini));

  if (mini == NULL) {
    return NULL;
  }
  mini->server = server;
  mini->view = view;
  mini->corner = server->config->mini.corner;
  wl_list_init(&mini->copies);
  mini->timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(server->display), leme_mini_handle_timer, mini);
  mini->tree = wlr_scene_tree_create(server->scene_mini);
  if (mini->timer == NULL || mini->tree == NULL) {
    goto fail;
  }
  wlr_scene_node_set_enabled(&mini->tree->node, false);
  for (size_t index = 0; index < LEME_ARRAY_LENGTH(mini->border); index++) {
    mini->border[index] = wlr_scene_rect_create(
        mini->tree, 1, 1, server->config->border_inactive);
    if (mini->border[index] == NULL) {
      goto fail;
    }
  }
  mini->content = wlr_scene_tree_create(mini->tree);
  if (mini->content == NULL) {
    goto fail;
  }
  return mini;

fail:
  leme_mini_destroy(mini);
  return NULL;
}

bool leme_mini_toggle(struct leme_server *server, struct leme_view *view) {
  if (server->mini != NULL) {
    const bool done = view == NULL || server->mini->view == view;

    leme_mini_close(server);
    if (done) {
      return true;
    }
  }
  if (view == NULL || view->unmanaged || view->scene_tree == NULL) {
    return false;
  }
  server->mini = leme_mini_create(view);
  if (server->mini == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: cannot create the mini window");
    return false;
  }
  leme_mini_sync(server);
  return true;
}
