#include "input/pointer_internal.h"
#include "input/input.h"
#include "input/internal.h"
#include "public/server.h"

#include "core/server.h"
#include "desktop/desktop.h"
#include "desktop/drag.h"
#include "desktop/strip.h"
#include "desktop/buttons.h"
#include "desktop/owner.h"
#include "mini/mini.h"
#include "output/output.h"
#include "protocols/data.h"
#include "protocols/desktop.h"
#include "protocols/input.h"
#include "protocols/session.h"
#include "render/render.h"
#include "shell/layer.h"
#include "shell/policy.h"
#include "shell/special.h"
#include "shell/view.h"
#include "workspace/tag.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>

static void leme_input_follow_pointer_output(struct leme_server *server) {
  struct leme_output *output =
      leme_output_at(server, server->cursor->x, server->cursor->y);

  if (output == NULL || output == leme_output_focused(server)) {
    return;
  }
  leme_output_set_focused(server, output, false);
}

static enum leme_layout_kind
leme_input_pointer_view_layout(const struct leme_server *server,
                               const struct leme_view *view) {
  const struct leme_tag *tag = leme_ownership_tag(view);
  const struct leme_tags *tags = leme_focused_tags(server);

  return tag != NULL    ? tag->layout.kind
         : tags != NULL ? leme_tags_id_layout(tags, tags->focused_id)
                        : LEME_LAYOUT_DWINDLE;
}

static struct wlr_seat_client *
leme_input_surface_client(struct leme_server *server,
                          struct wlr_surface *surface) {
  return surface == NULL
             ? NULL
             : wlr_seat_client_for_wl_client(
                   server->seat, wl_resource_get_client(surface->resource));
}

static bool leme_input_pointer_implicit_grab(struct leme_server *server,
                                             int *sx, int *sy) {
  struct wlr_surface *focused = server->seat->pointer_state.focused_surface;

  return server->seat->pointer_state.button_count > 0 && focused != NULL &&
         server->seat->drag == NULL &&
         !wlr_seat_pointer_has_grab(server->seat) &&
         !leme_input_pointer_grab_active(server) &&
         leme_session_surface_allowed(server, focused) &&
         leme_render_surface_coords(server, focused, sx, sy);
}

void leme_input_process_motion(struct leme_server *server, uint32_t time_msec,
                               struct leme_render_hit *result,
                               bool allow_view_focus) {
  struct leme_render_hit local;
  struct leme_render_hit *hit = result == NULL ? &local : result;
  int sx = 0;
  int sy = 0;

  if (server->cursor_hidden) {
    *hit = (struct leme_render_hit){0};
    return;
  }
  if (!server->cursor_touch) {
    leme_zoom_follow(server, server->cursor->x, server->cursor->y);
  }
  if (leme_desk_owner_handle_motion(server)) {
    *hit = (struct leme_render_hit){0};
    leme_input_pointer_resize_hover(server, hit);
    return;
  }
  if (leme_input_pointer_implicit_grab(server, &sx, &sy)) {
    *hit = (struct leme_render_hit){
        .surface = server->seat->pointer_state.focused_surface,
        .surface_x = server->cursor->x - (double)sx,
        .surface_y = server->cursor->y - (double)sy,
    };
    if (!leme_input_protocols_pointer_locked(server)) {
      wlr_seat_pointer_notify_motion(server->seat, time_msec, hit->surface_x,
                                     hit->surface_y);
    }
    return;
  }
  leme_render_at(server, server->cursor->x, server->cursor->y, hit);
  if (!leme_session_surface_allowed(server, hit->surface)) {
    *hit = (struct leme_render_hit){0};
  }
  const bool entered = hit->view != server->hovered_view;
  const bool follow =
      allow_view_focus && !leme_session_locked(server) &&
      !wlr_seat_pointer_has_grab(server->seat) &&
      (server->config == NULL || server->config->focus_follows_mouse);

  server->hovered_view = hit->view;
  if (follow) {
    leme_input_follow_pointer_output(server);
  }
  struct leme_view *focus = hit->view != NULL        ? hit->view
                            : hit->container == NULL ? NULL
                                                     : hit->container->focused;
  if (entered && follow && leme_view_policy_hover_focus(focus)) {
    leme_view_focus_ex(focus, leme_input_pointer_view_layout(server, focus) !=
                                  LEME_LAYOUT_DESKTOP);
  }
  leme_desk_buttons_handle_motion(server, hit);
  if (hit->surface != server->seat->pointer_state.focused_surface &&
      server->seat->drag == NULL && !leme_input_pointer_grab_active(server) &&
      !leme_desktop_cursor_owned_by(
          server, leme_input_surface_client(server, hit->surface))) {
    leme_desktop_cursor_default(server);
    if (server->pointer_grab != NULL) {
      server->pointer_grab->hover_edges = LEME_GRAB_EDGE_NONE;
    }
  }
  leme_input_pointer_resize_hover(server, hit);
  if (hit->surface == NULL) {
    wlr_seat_pointer_notify_clear_focus(server->seat);
    leme_input_protocols_update_pointer_focus(server);
    return;
  }
  wlr_seat_pointer_notify_enter(server->seat, hit->surface, hit->surface_x,
                                hit->surface_y);
  wlr_seat_pointer_notify_motion(server->seat, time_msec, hit->surface_x,
                                 hit->surface_y);
  leme_input_protocols_update_pointer_focus(server);
}

void leme_input_refresh_pointer_focus(struct leme_server *server,
                                      uint32_t time_msec) {
  wlr_seat_pointer_notify_clear_focus(server->seat);
  leme_input_process_motion(server, time_msec, NULL, true);
}

static void leme_input_pointer_handle_rebase(void *data) {
  struct leme_server *server = data;

  server->pointer_rebase_idle = NULL;
  if (server->cursor == NULL || leme_input_pointer_grab_active(server) ||
      server->seat->drag != NULL || leme_session_locked(server) ||
      leme_input_protocols_constraint_active(server)) {
    return;
  }
  leme_input_process_motion(server, 0, NULL, false);
  wlr_seat_pointer_notify_frame(server->seat);
}

void leme_input_pointer_rebase(struct leme_server *server) {
  if (server->display == NULL || server->cursor == NULL ||
      server->pointer_rebase_idle != NULL) {
    return;
  }
  server->pointer_rebase_idle =
      wl_event_loop_add_idle(wl_display_get_event_loop(server->display),
                             leme_input_pointer_handle_rebase, server);
}

void leme_input_pointer_notify_warp(struct leme_server *server,
                                    uint32_t time_msec) {
  leme_input_process_motion(server, time_msec, NULL, false);
  leme_input_protocols_send_relative(server, time_msec, 0.0, 0.0, 0.0, 0.0);
  wlr_seat_pointer_notify_frame(server->seat);
}

static struct leme_pointer *
leme_input_pointer_find(struct leme_server *server,
                        const struct wlr_pointer *wlr_pointer) {
  struct leme_pointer *pointer;

  wl_list_for_each(pointer, &server->pointers, link) {
    if (pointer->device == &wlr_pointer->base) {
      return pointer;
    }
  }
  return NULL;
}

static bool leme_input_pointer_edge_mutes(struct leme_server *server,
                                          const struct wlr_pointer *wlr_pointer,
                                          enum leme_edge_event event,
                                          uint32_t button) {
  const struct leme_pointer *pointer =
      leme_input_pointer_find(server, wlr_pointer);

  return pointer != NULL && leme_input_edge_mutes(pointer->edge, event, button);
}

static void leme_input_handle_motion(struct wl_listener *listener, void *data) {
  struct leme_server *server = wl_container_of(listener, server, cursor_motion);
  struct wlr_pointer_motion_event *event = data;

  double dx = event->delta_x;
  double dy = event->delta_y;

  leme_session_notify_activity(server);
  if (leme_input_pointer_edge_mutes(server, event->pointer,
                                    LEME_EDGE_EVENT_MOTION, 0)) {
    return;
  }
  leme_input_cursor_activity(server, event->time_msec);
  if (leme_input_mouse_bind_motion(server, event)) {
    return;
  }
  if (leme_input_pointer_grab_active(server)) {
    wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
    wlr_seat_pointer_notify_motion(server->seat, event->time_msec,
                                   server->cursor->x, server->cursor->y);
    return;
  }
  leme_input_protocols_send_relative(server, event->time_msec, dx, dy,
                                     event->unaccel_dx, event->unaccel_dy);
  if (leme_input_protocols_constrain_motion(server, &dx, &dy)) {
    return;
  }
  wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
  leme_data_update_drag_icon(server);
  leme_desk_drag_motion(server);
  leme_input_process_motion(server, event->time_msec, NULL, true);
}

void leme_input_pointer_warp(struct leme_server *server,
                             struct wlr_input_device *device,
                             uint32_t time_msec, double lx, double ly) {
  double dx = lx - server->cursor->x;
  double dy = ly - server->cursor->y;

  if (leme_input_pointer_grab_active(server)) {
    wlr_cursor_move(server->cursor, device, dx, dy);
    wlr_seat_pointer_notify_motion(server->seat, time_msec, server->cursor->x,
                                   server->cursor->y);
    return;
  }
  if (leme_input_protocols_constrain_motion(server, &dx, &dy)) {
    return;
  }
  wlr_cursor_move(server->cursor, device, dx, dy);
  leme_data_update_drag_icon(server);
  leme_desk_drag_motion(server);
  leme_input_process_motion(server, time_msec, NULL, true);
}

static void leme_input_handle_motion_absolute(struct wl_listener *listener,
                                              void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_motion_absolute);
  struct wlr_pointer_motion_absolute_event *event = data;
  double layout_x;
  double layout_y;

  leme_session_notify_activity(server);
  leme_input_cursor_activity(server, event->time_msec);
  wlr_cursor_absolute_to_layout_coords(server->cursor, &event->pointer->base,
                                       event->x, event->y, &layout_x,
                                       &layout_y);
  leme_input_pointer_warp(server, &event->pointer->base, event->time_msec,
                          layout_x, layout_y);
}

void leme_input_focus_hit(struct leme_server *server,
                          const struct leme_render_hit *hit) {
  if (leme_session_locked(server)) {
    return;
  }
  if (hit->container != NULL) {
    leme_view_focus(hit->container->focused);
  }
  if (leme_view_policy_hover_focus(hit->view) &&
      (hit->view != server->focused_view ||
       leme_input_pointer_view_layout(server, hit->view) ==
           LEME_LAYOUT_DESKTOP)) {
    leme_view_focus(hit->view);
  }
}

bool leme_input_pointer_button(struct leme_server *server, uint32_t time_msec,
                               uint32_t button,
                               enum wl_pointer_button_state state) {
  const struct wlr_pointer_button_event pressed = {
      .time_msec = time_msec, .button = button, .state = state};
  const struct wlr_pointer_button_event *event = &pressed;
  struct leme_render_hit hit;
  bool inhibited;

  if (leme_desk_owner_handle_button(server, event)) {
    return false;
  }
  if (leme_input_pointer_grab_active(server)) {
    wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                   event->button, event->state);
    return false;
  }
  int sx = 0;
  int sy = 0;
  if (leme_input_pointer_implicit_grab(server, &sx, &sy)) {
    wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                   event->button, event->state);
    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
        server->seat->pointer_state.button_count == 0) {
      wlr_seat_pointer_notify_frame(server->seat);
      leme_input_process_motion(server, event->time_msec, NULL, true);
    }
    return true;
  }
  inhibited = leme_input_protocols_shortcuts_inhibited(server);
  leme_input_process_motion(server, event->time_msec, &hit, true);
  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED &&
      !leme_session_locked(server) && !hit.mini && hit.view == NULL &&
      hit.container == NULL && hit.layer == NULL && hit.surface == NULL) {
    struct leme_output *under =
        leme_output_at(server, server->cursor->x, server->cursor->y);

    if (leme_special_shown(under) &&
        !leme_special_contains(under, server->cursor->x, server->cursor->y) &&
        leme_special_toggle(under, leme_special_shown_id(under))) {
      return false;
    }
  }
  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    leme_input_focus_hit(server, &hit);
  }
  if (leme_input_pointer_try_compositor_grab(server, &hit, event, inhibited) ||
      leme_input_pointer_try_edge_resize(server, &hit, event)) {
    wlr_seat_pointer_notify_button(server->seat, event->time_msec,
                                   event->button, event->state);
    return false;
  }
  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    if (leme_mini_handle_button(server, &hit, event) ||
        leme_desk_buttons_handle_button(server, &hit, event) ||
        leme_desk_handle_button(server, &hit, event) ||
        leme_desk_strip_handle_button(server, &hit, event)) {
      return false;
    }
    leme_layer_focus_on_button(hit.layer);
  }
  wlr_seat_pointer_notify_button(server->seat, event->time_msec, event->button,
                                 event->state);
  return hit.surface != NULL;
}

static void leme_input_handle_button(struct wl_listener *listener, void *data) {
  struct leme_server *server = wl_container_of(listener, server, cursor_button);
  const struct wlr_pointer_button_event *event = data;

  leme_session_notify_activity(server);
  if (leme_input_pointer_edge_mutes(server, event->pointer,
                                    event->state ==
                                            WL_POINTER_BUTTON_STATE_PRESSED
                                        ? LEME_EDGE_EVENT_PRESS
                                        : LEME_EDGE_EVENT_RELEASE,
                                    event->button)) {
    return;
  }
  leme_input_cursor_activity(server, event->time_msec);
  if (!leme_input_mouse_bind_button(server, event)) {
    (void)leme_input_pointer_button(server, event->time_msec, event->button,
                                    event->state);
  }
}

static const struct leme_binding *
leme_input_scroll_find(const struct leme_server *server, uint32_t modifiers,
                       enum leme_gesture_direction direction) {
  const struct leme_mouse_bind_state *mouse = &server->mouse_bind;
  const struct leme_binding *held =
      mouse->first == 0 || mouse->dragging
          ? NULL
          : leme_input_mouse_binding(server, LEME_BINDING_SCROLL, 0,
                                     mouse->first, mouse->modifiers, direction);

  return held != NULL
             ? held
             : leme_input_gesture_binding(server, LEME_SOURCE_PAD,
                                          LEME_BINDING_SCROLL, 0, modifiers,
                                          direction, LEME_EDGE_NONE);
}

static bool
leme_input_scroll_binding(struct leme_server *server,
                          const struct wlr_pointer_axis_event *event) {
  const size_t axis =
      event->orientation == WL_POINTER_AXIS_HORIZONTAL_SCROLL ? 1 : 0;
  const double sign =
      event->relative_direction == WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED
          ? -1.0
          : 1.0;
  const double delta = sign * event->delta;
  const double step = server->config->gestures.binds.scroll;
  const uint32_t modifiers = leme_input_modifiers(server);

  if (delta == 0.0) {
    const bool bound = server->scroll_bound[axis];

    server->scroll_bound[axis] = false;
    server->scroll_travel[axis] = 0.0;
    return bound;
  }
  const enum leme_gesture_direction direction =
      axis == 1 ? (delta < 0.0 ? LEME_GESTURE_LEFT : LEME_GESTURE_RIGHT)
                : (delta < 0.0 ? LEME_GESTURE_UP : LEME_GESTURE_DOWN);
  const bool blocked = leme_input_protocols_shortcuts_inhibited(server) ||
                       leme_session_locked(server) ||
                       leme_input_pointer_grab_active(server) ||
                       server->seat->drag != NULL;

  const struct leme_binding *bound =
      blocked ? NULL : leme_input_scroll_find(server, modifiers, direction);

  server->scroll_bound[axis] = bound != NULL;
  if (bound == NULL) {
    server->scroll_travel[axis] = 0.0;
    return false;
  }
  if (bound->held != 0) {
    server->mouse_bind.used = true;
  }
  const bool wheel = (event->source == WL_POINTER_AXIS_SOURCE_WHEEL ||
                      event->source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT) &&
                     event->delta_discrete != 0;
  const int steps = leme_scroll_steps(
      &server->scroll_travel[axis],
      wheel ? sign * event->delta_discrete / 120.0 * step : delta, step);

  for (int fired = 0; fired < abs(steps); fired++) {
    const struct leme_binding *binding =
        leme_input_scroll_find(server, modifiers, direction);

    if (binding == NULL) {
      break;
    }
    leme_input_gesture_run(server, binding);
  }
  return true;
}

static void leme_input_handle_axis(struct wl_listener *listener, void *data) {
  struct leme_server *server = wl_container_of(listener, server, cursor_axis);
  struct wlr_pointer_axis_event *event = data;

  leme_session_notify_activity(server);
  const struct leme_pointer *pointer =
      leme_input_pointer_find(server, event->pointer);
  if (pointer != NULL &&
      leme_input_edge_mutes(pointer->edge, LEME_EDGE_EVENT_AXIS, 0)) {
    return;
  }
  leme_input_cursor_activity(server, event->time_msec);
  if (leme_desk_owner_handle_axis(server, event) ||
      leme_input_scroll_binding(server, event)) {
    return;
  }
  const double factor = pointer != NULL ? pointer->scroll_factor : 1.0;
  wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
                               event->orientation, event->delta * factor,
                               (int32_t)lround(event->delta_discrete * factor),
                               event->source, event->relative_direction);
}

static void leme_input_handle_frame(struct wl_listener *listener, void *data) {
  struct leme_server *server = wl_container_of(listener, server, cursor_frame);

  (void)data;
  wlr_seat_pointer_notify_frame(server->seat);
}

static void leme_input_handle_set_cursor(struct wl_listener *listener,
                                         void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, request_set_cursor);
  struct wlr_seat_pointer_request_set_cursor_event *event = data;

  if (!leme_input_pointer_grab_active(server) &&
      leme_session_surface_allowed(
          server, server->seat->pointer_state.focused_surface) &&
      server->seat->pointer_state.focused_client == event->seat_client) {
    leme_desktop_cursor_surface_set(server, event->seat_client);
    if (!server->cursor_touch) {
      wlr_cursor_set_surface(server->cursor, event->surface, event->hotspot_x,
                             event->hotspot_y);
    }
  }
}

static struct wlr_input_device *
leme_input_pointer_base(struct wlr_pointer *pointer) {
  return pointer == NULL ? NULL : &pointer->base;
}

static void leme_input_handle_swipe_begin(struct wl_listener *listener,
                                          void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_swipe_begin);
  const struct wlr_pointer_swipe_begin_event *event = data;

  if (!leme_input_pointer_edge_mutes(server, event->pointer,
                                     LEME_EDGE_EVENT_GESTURE, 0)) {
    leme_input_cursor_activity(server, event->time_msec);
    leme_input_gesture_swipe_begin(
        server, &(struct leme_gesture_event){
                    .device = leme_input_pointer_base(event->pointer),
                    .time_msec = event->time_msec,
                    .fingers = event->fingers,
                });
  }
}

static void leme_input_handle_swipe_update(struct wl_listener *listener,
                                           void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_swipe_update);
  const struct wlr_pointer_swipe_update_event *event = data;

  leme_input_gesture_swipe_update(
      server, &(struct leme_gesture_event){
                  .device = leme_input_pointer_base(event->pointer),
                  .time_msec = event->time_msec,
                  .fingers = event->fingers,
                  .dx = event->dx,
                  .dy = event->dy,
              });
}

static void leme_input_handle_swipe_end(struct wl_listener *listener,
                                        void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_swipe_end);
  const struct wlr_pointer_swipe_end_event *event = data;

  leme_input_gesture_swipe_end(
      server, &(struct leme_gesture_event){
                  .device = leme_input_pointer_base(event->pointer),
                  .time_msec = event->time_msec,
                  .cancelled = event->cancelled,
              });
}

static void leme_input_handle_pinch_begin(struct wl_listener *listener,
                                          void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_pinch_begin);
  const struct wlr_pointer_pinch_begin_event *event = data;

  if (!leme_input_pointer_edge_mutes(server, event->pointer,
                                     LEME_EDGE_EVENT_GESTURE, 0)) {
    leme_input_cursor_activity(server, event->time_msec);
    leme_input_gesture_pinch_begin(
        server, &(struct leme_gesture_event){
                    .device = leme_input_pointer_base(event->pointer),
                    .time_msec = event->time_msec,
                    .fingers = event->fingers,
                });
  }
}

static void leme_input_handle_pinch_update(struct wl_listener *listener,
                                           void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_pinch_update);
  const struct wlr_pointer_pinch_update_event *event = data;

  leme_input_gesture_pinch_update(
      server, &(struct leme_gesture_event){
                  .device = leme_input_pointer_base(event->pointer),
                  .time_msec = event->time_msec,
                  .fingers = event->fingers,
                  .dx = event->dx,
                  .dy = event->dy,
                  .scale = event->scale,
                  .rotation = event->rotation,
              });
}

static void leme_input_handle_pinch_end(struct wl_listener *listener,
                                        void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_pinch_end);
  const struct wlr_pointer_pinch_end_event *event = data;

  leme_input_gesture_pinch_end(
      server, &(struct leme_gesture_event){
                  .device = leme_input_pointer_base(event->pointer),
                  .time_msec = event->time_msec,
                  .cancelled = event->cancelled,
              });
}

static void leme_input_handle_hold_begin(struct wl_listener *listener,
                                         void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_hold_begin);
  const struct wlr_pointer_hold_begin_event *event = data;

  if (!leme_input_pointer_edge_mutes(server, event->pointer,
                                     LEME_EDGE_EVENT_GESTURE, 0)) {
    leme_input_cursor_activity(server, event->time_msec);
    leme_input_gesture_hold_begin(
        server, &(struct leme_gesture_event){
                    .device = leme_input_pointer_base(event->pointer),
                    .time_msec = event->time_msec,
                    .fingers = event->fingers,
                });
  }
}

static void leme_input_handle_hold_end(struct wl_listener *listener,
                                       void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, cursor_hold_end);
  const struct wlr_pointer_hold_end_event *event = data;

  leme_input_gesture_hold_end(
      server, &(struct leme_gesture_event){
                  .device = leme_input_pointer_base(event->pointer),
                  .time_msec = event->time_msec,
                  .cancelled = event->cancelled,
              });
}

void leme_input_pointer_events_init(struct leme_server *server) {
  struct leme_pointer_grab *grab = calloc(1, sizeof(*grab));

  if (grab == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to allocate pointer grab");
  } else {
    grab->server = server;
    grab->seat_grab.interface = &leme_pointer_grab_interface;
    grab->seat_grab.data = grab;
    server->pointer_grab = grab;
  }
  server->cursor_motion.notify = leme_input_handle_motion;
  wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
  server->cursor_motion_absolute.notify = leme_input_handle_motion_absolute;
  wl_signal_add(&server->cursor->events.motion_absolute,
                &server->cursor_motion_absolute);
  server->cursor_button.notify = leme_input_handle_button;
  wl_signal_add(&server->cursor->events.button, &server->cursor_button);
  server->cursor_axis.notify = leme_input_handle_axis;
  wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
  server->cursor_frame.notify = leme_input_handle_frame;
  wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);
  server->cursor_swipe_begin.notify = leme_input_handle_swipe_begin;
  wl_signal_add(&server->cursor->events.swipe_begin,
                &server->cursor_swipe_begin);
  server->cursor_swipe_update.notify = leme_input_handle_swipe_update;
  wl_signal_add(&server->cursor->events.swipe_update,
                &server->cursor_swipe_update);
  server->cursor_swipe_end.notify = leme_input_handle_swipe_end;
  wl_signal_add(&server->cursor->events.swipe_end, &server->cursor_swipe_end);
  server->cursor_pinch_begin.notify = leme_input_handle_pinch_begin;
  wl_signal_add(&server->cursor->events.pinch_begin,
                &server->cursor_pinch_begin);
  server->cursor_pinch_update.notify = leme_input_handle_pinch_update;
  wl_signal_add(&server->cursor->events.pinch_update,
                &server->cursor_pinch_update);
  server->cursor_pinch_end.notify = leme_input_handle_pinch_end;
  wl_signal_add(&server->cursor->events.pinch_end, &server->cursor_pinch_end);
  server->cursor_hold_begin.notify = leme_input_handle_hold_begin;
  wl_signal_add(&server->cursor->events.hold_begin, &server->cursor_hold_begin);
  server->cursor_hold_end.notify = leme_input_handle_hold_end;
  wl_signal_add(&server->cursor->events.hold_end, &server->cursor_hold_end);
  server->request_set_cursor.notify = leme_input_handle_set_cursor;
  wl_signal_add(&server->seat->events.request_set_cursor,
                &server->request_set_cursor);
}

void leme_input_pointers_finish(struct leme_server *server) {
  leme_public_server_invalidate(server);
  struct leme_pointer *pointer;
  struct leme_pointer *temporary;

  leme_input_workspace_gesture_cancel(server);
  leme_input_pointer_grab_finish(server);
  free(server->pointer_grab);
  server->pointer_grab = NULL;
  wl_list_for_each_safe(pointer, temporary, &server->pointers, link) {
    wlr_cursor_detach_input_device(server->cursor, pointer->device);
    wl_list_remove(&pointer->destroy.link);
    wl_list_remove(&pointer->link);
    leme_input_edge_reader_destroy(pointer->edge);
    free(pointer);
  }
  wl_list_remove(&server->cursor_motion.link);
  wl_list_remove(&server->cursor_motion_absolute.link);
  wl_list_remove(&server->cursor_button.link);
  wl_list_remove(&server->cursor_axis.link);
  wl_list_remove(&server->cursor_frame.link);
  wl_list_remove(&server->cursor_swipe_begin.link);
  wl_list_remove(&server->cursor_pinch_begin.link);
  wl_list_remove(&server->cursor_pinch_update.link);
  wl_list_remove(&server->cursor_pinch_end.link);
  wl_list_remove(&server->cursor_hold_begin.link);
  wl_list_remove(&server->cursor_hold_end.link);
  wl_list_remove(&server->cursor_swipe_update.link);
  wl_list_remove(&server->cursor_swipe_end.link);
  wl_list_remove(&server->request_set_cursor.link);
}
