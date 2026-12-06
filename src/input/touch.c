#include "input/input.h"
#include "input/internal.h"
#include "input/public.h"

#include "config/config.h"
#include "core/server.h"
#include "desktop/owner.h"
#include "input/pointer_internal.h"
#include "input/touch_gesture.h"
#include "output/output.h"
#include "protocols/data.h"
#include "protocols/session.h"
#include "public/model.h"
#include "public/server.h"
#include "render/render.h"
#include "shell/layer.h"

#include <libinput.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_touch.h>

#define LEME_TOUCH_POINTS 10
#define LEME_TOUCH_LONG_PRESS_MS 500

enum leme_touch_owner {
  LEME_TOUCH_NONE,
  LEME_TOUCH_CLIENT,
  LEME_TOUCH_POINTER,
};

struct leme_touch_point {
  int32_t id;
  bool down;
  enum leme_touch_owner owner;
  uint32_t msec;
  double x;
  double y;
  double origin_x;
  double origin_y;
  double start_x;
  double start_y;
};

struct leme_touch {
  struct leme_touch_state *state;
  struct wlr_touch *touch;
  struct leme_public_id public_id;
  bool usable;
  struct wl_listener destroy;
  struct wl_list link;
};

struct leme_touch_state {
  struct leme_server *server;
  struct wl_list devices;
  struct leme_touch_point points[LEME_TOUCH_POINTS];
  struct wl_event_source *long_press;
  bool seat_press;
  struct leme_touch_gesture gesture;
  struct wl_event_source *tick;
  uint32_t msec;
  double x;
  double y;
  struct wl_listener down;
  struct wl_listener up;
  struct wl_listener motion;
  struct wl_listener cancel;
  struct wl_listener frame;
  struct wl_listener layout_change;
};

static struct leme_touch_settings
leme_input_touch_settings(const struct leme_config *config, const char *name) {
  struct leme_touch_settings settings = config->touch_defaults;

  for (size_t index = 0; name != NULL && index < config->touch_rule_count;
       index++) {
    const struct leme_touch_rule *rule = &config->touch_rules[index];

    if (strcmp(rule->name, name) != 0) {
      continue;
    }
    if ((rule->settings.fields & LEME_TOUCH_ENABLED) != 0) {
      settings.enabled = rule->settings.enabled;
    }
    if ((rule->settings.fields & LEME_TOUCH_OUTPUT) != 0) {
      settings.output = rule->settings.output;
    }
  }
  return settings;
}

static struct leme_output *leme_input_touch_panel(struct leme_server *server) {
  static const char *const prefixes[] = {"eDP", "LVDS", "DSI"};
  struct leme_output *output;

  wl_list_for_each(output, &server->outputs, link) {
    const char *name = output->wlr_output->name;

    for (size_t index = 0; index < sizeof(prefixes) / sizeof(prefixes[0]);
         index++) {
      if (name != NULL &&
          strncmp(name, prefixes[index], strlen(prefixes[index])) == 0) {
        return output;
      }
    }
  }
  return NULL;
}

static struct leme_touch_point *
leme_input_touch_point(struct leme_touch_state *state, int32_t id) {
  for (size_t index = 0; index < LEME_TOUCH_POINTS; index++) {
    if (state->points[index].down && state->points[index].id == id) {
      return &state->points[index];
    }
  }
  return NULL;
}

static struct leme_touch_point *
leme_input_touch_pointer(struct leme_touch_state *state) {
  for (size_t index = 0; index < LEME_TOUCH_POINTS; index++) {
    if (state->points[index].down &&
        state->points[index].owner == LEME_TOUCH_POINTER) {
      return &state->points[index];
    }
  }
  return NULL;
}

static double leme_input_touch_pixels(struct leme_server *server, double lx,
                                      double ly, double mm) {
  const struct leme_output *output = leme_output_at(server, lx, ly);
  const struct leme_box box =
      output == NULL ? (struct leme_box){0} : leme_output_full_box(output);
  const double size = output == NULL ? 0.0
                                     : hypot(output->wlr_output->phys_width,
                                             output->wlr_output->phys_height);

  return size > 0.0 ? mm * hypot(box.width, box.height) / size
                    : mm * 96.0 / 25.4;
}

static struct leme_box leme_input_touch_box(struct leme_server *server,
                                            double lx, double ly) {
  const struct leme_output *output = leme_output_at(server, lx, ly);

  return output == NULL ? (struct leme_box){0} : leme_output_full_box(output);
}

static uint32_t leme_input_touch_now(void) {
  struct timespec now = {0};

  (void)clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint32_t)((uint64_t)now.tv_sec * 1000 +
                    (uint64_t)now.tv_nsec / 1000000);
}

static void leme_input_touch_pointer_begin(struct leme_touch_state *state,
                                           struct leme_touch_point *point) {
  struct leme_server *server = state->server;

  if (leme_input_touch_pointer(state) != NULL) {
    return;
  }
  point->owner = LEME_TOUCH_POINTER;
  leme_input_cursor_touch(server);
  leme_input_pointer_warp(server, NULL, point->msec, point->x, point->y);
  state->seat_press = leme_input_pointer_button(
      server, point->msec, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
  wlr_seat_pointer_notify_frame(server->seat);
  if (state->seat_press && state->long_press != NULL) {
    (void)wl_event_source_timer_update(state->long_press,
                                       LEME_TOUCH_LONG_PRESS_MS);
  }
}

static void leme_input_touch_pointer_release(struct leme_touch_state *state,
                                             struct leme_touch_point *point,
                                             bool click) {
  struct leme_server *server = state->server;

  if (state->long_press != NULL) {
    (void)wl_event_source_timer_update(state->long_press, 0);
  }
  point->owner = LEME_TOUCH_NONE;
  if (!click) {
    (void)leme_input_pointer_grab_abort(server);
  }
  if (!click && !state->seat_press) {
    leme_desk_owner_abandon(server);
  }
  if (click || !state->seat_press) {
    (void)leme_input_pointer_button(server, point->msec, BTN_LEFT,
                                    WL_POINTER_BUTTON_STATE_RELEASED);
  } else {
    wlr_seat_pointer_notify_clear_focus(server->seat);
    (void)wlr_seat_pointer_notify_button(server->seat, point->msec, BTN_LEFT,
                                         WL_POINTER_BUTTON_STATE_RELEASED);
  }
  wlr_seat_pointer_notify_frame(server->seat);
}

static int leme_input_touch_handle_long_press(void *data) {
  struct leme_touch_state *state = data;
  struct leme_server *server = state->server;
  struct leme_touch_point *point = leme_input_touch_pointer(state);

  if (point == NULL || !state->seat_press ||
      leme_input_pointer_grab_active(server) || server->seat->drag != NULL) {
    return 0;
  }
  point->msec = leme_input_touch_now();
  leme_input_touch_pointer_release(state, point, false);
  leme_input_process_motion(server, point->msec, NULL, false);
  (void)leme_input_pointer_button(server, point->msec, BTN_RIGHT,
                                  WL_POINTER_BUTTON_STATE_PRESSED);
  (void)leme_input_pointer_button(server, point->msec, BTN_RIGHT,
                                  WL_POINTER_BUTTON_STATE_RELEASED);
  wlr_seat_pointer_notify_frame(server->seat);
  return 0;
}

static bool leme_input_touch_dragging(const struct leme_server *server,
                                      const struct leme_touch_point *point) {
  const struct wlr_drag *drag = server->seat->drag;

  return drag != NULL && drag->grab_type == WLR_DRAG_GRAB_KEYBOARD_TOUCH &&
         drag->touch_id == point->id;
}

static void leme_input_touch_drag_motion(struct leme_server *server,
                                         const struct leme_touch_point *point) {
  struct leme_render_hit hit = {0};

  wlr_cursor_warp(server->cursor, NULL, point->x, point->y);
  leme_data_update_drag_icon(server);
  (void)leme_render_at(server, point->x, point->y, &hit);
  if (hit.surface == NULL ||
      !leme_session_surface_allowed(server, hit.surface)) {
    wlr_seat_touch_notify_clear_focus(server->seat, point->msec, point->id);
    return;
  }
  wlr_seat_touch_point_focus(server->seat, hit.surface, point->msec, point->id,
                             hit.surface_x, hit.surface_y);
  wlr_seat_touch_notify_motion(server->seat, point->msec, point->id,
                               hit.surface_x, hit.surface_y);
}

static void leme_input_touch_cancel_client(struct leme_touch_state *state,
                                           struct wlr_seat_client *client) {
  struct wlr_seat *seat = state->server->seat;

  for (size_t index = 0; index < LEME_TOUCH_POINTS; index++) {
    struct leme_touch_point *point = &state->points[index];
    const struct wlr_touch_point *held =
        point->down && point->owner == LEME_TOUCH_CLIENT
            ? wlr_seat_touch_get_point(seat, point->id)
            : NULL;

    if (held != NULL && held->client == client) {
      if (leme_input_touch_dragging(state->server, point)) {
        wlr_seat_touch_end_grab(seat);
      }
      point->owner = LEME_TOUCH_NONE;
    }
  }
  wlr_seat_touch_notify_cancel(seat, client);
}

bool leme_input_touch_take_pointer(struct leme_server *server,
                                   struct wlr_surface *origin,
                                   uint32_t serial) {
  struct leme_touch_state *state = server->touch;
  struct wlr_touch_point *held = NULL;
  struct leme_touch_point *point;

  if (state == NULL || leme_input_touch_pointer(state) != NULL ||
      server->seat->pointer_state.button_count > 0 ||
      server->seat->drag != NULL ||
      !wlr_seat_validate_touch_grab_serial(server->seat, origin, serial,
                                           &held)) {
    return false;
  }
  point = leme_input_touch_point(state, held->touch_id);
  if (point == NULL || point->owner != LEME_TOUCH_CLIENT) {
    return false;
  }
  leme_input_touch_cancel_client(state, held->client);
  point->owner = LEME_TOUCH_POINTER;
  state->seat_press = true;
  leme_input_cursor_touch(server);
  wlr_seat_pointer_notify_clear_focus(server->seat);
  wlr_cursor_warp(server->cursor, NULL, point->x, point->y);
  (void)wlr_seat_pointer_notify_button(server->seat, point->msec, BTN_LEFT,
                                       WL_POINTER_BUTTON_STATE_PRESSED);
  return true;
}

void leme_input_touch_drop_pointer(struct leme_server *server) {
  struct leme_touch_state *state = server->touch;
  struct leme_touch_point *point =
      state == NULL ? NULL : leme_input_touch_pointer(state);

  if (point != NULL) {
    leme_input_touch_pointer_release(state, point, false);
    leme_input_cursor_hide(server);
  }
}

static void leme_input_touch_disown(struct leme_touch_state *state) {
  struct leme_server *server = state->server;

  for (size_t index = 0; index < LEME_TOUCH_POINTS; index++) {
    struct leme_touch_point *point = &state->points[index];
    const struct wlr_touch_point *held =
        point->down && point->owner == LEME_TOUCH_CLIENT
            ? wlr_seat_touch_get_point(server->seat, point->id)
            : NULL;

    if (held != NULL && held->client != NULL) {
      leme_input_touch_cancel_client(state, held->client);
    }
    if (point->down && point->owner == LEME_TOUCH_POINTER) {
      leme_input_touch_pointer_release(state, point, false);
      leme_input_cursor_hide(server);
    }
    point->owner = LEME_TOUCH_NONE;
  }
}

static void leme_input_touch_drop(struct leme_touch_state *state) {
  leme_input_touch_disown(state);
  for (size_t index = 0; index < LEME_TOUCH_POINTS; index++) {
    state->points[index].down = false;
  }
  if (state->server->gesture_route.source == LEME_SOURCE_TOUCH) {
    leme_input_gesture_cancel(state->server);
  }
  leme_touch_gesture_cancel(&state->gesture);
}

static struct leme_touch_gesture_config
leme_input_touch_gesture_config(const struct leme_touch_state *state) {
  struct leme_server *server = state->server;
  const struct leme_touch_gesture_settings *settings =
      &server->config->gestures.touch;
  const struct leme_box box = leme_input_touch_box(server, state->x, state->y);

  return (struct leme_touch_gesture_config){
      .edge =
          leme_input_touch_pixels(server, state->x, state->y, settings->edge),
      .start = leme_input_touch_pixels(server, state->x, state->y,
                                       settings->start_distance),
      .wait_ms = settings->finger_wait,
      .fingers = leme_input_gesture_touch_fingers(server),
      .edges = box.width > 0 ? leme_input_gesture_screen_edges(server) : 0,
  };
}

static void leme_input_touch_gesture_take(struct leme_touch_state *state,
                                          double x, double y) {
  struct leme_server *server = state->server;

  leme_input_touch_disown(state);
  leme_input_cursor_hide(server);
  if (server->cursor_hidden) {
    leme_zoom_to_layout(server, &x, &y);
    wlr_cursor_warp(server->cursor, NULL, x, y);
  }
}

static void
leme_input_touch_gesture_step(struct leme_touch_state *state,
                              const struct leme_touch_gesture_step *step,
                              bool cancelled) {
  struct leme_server *server = state->server;
  const struct leme_box box = leme_input_touch_box(server, step->x, step->y);
  const bool screen = step->kind == LEME_TOUCH_GESTURE_SCREEN;
  const struct leme_gesture_event event = {
      .time_msec = state->msec,
      .fingers = step->fingers,
      .dx = step->dx,
      .dy = step->dy,
      .scale = step->scale,
      .cancelled = cancelled,
      .direct = true,
      .extent_x = fmax(1.0, box.width),
      .extent_y = fmax(1.0, box.height),
      .screen_edge = screen ? step->edge : LEME_EDGE_NONE,
      .screen_half = step->half,
      .x = step->x,
      .y = step->y,
  };

  switch (step->phase) {
  case LEME_TOUCH_PHASE_NONE:
  case LEME_TOUCH_PHASE_CANCEL:
    return;
  case LEME_TOUCH_PHASE_CLAIM:
    leme_input_touch_gesture_take(state, step->x, step->y);
    return;
  case LEME_TOUCH_PHASE_BEGIN:
    if (screen) {
      leme_input_touch_gesture_take(state, step->x, step->y);
    }
    if (step->kind == LEME_TOUCH_GESTURE_HOLD) {
      leme_input_gesture_hold_begin(server, &event);
    } else if (step->kind == LEME_TOUCH_GESTURE_PINCH) {
      leme_input_gesture_pinch_begin(server, &event);
      leme_input_gesture_pinch_update(server, &event);
    } else {
      leme_input_gesture_swipe_begin(server, &event);
      leme_input_gesture_swipe_update(server, &event);
    }
    return;
  case LEME_TOUCH_PHASE_UPDATE:
    if (step->kind == LEME_TOUCH_GESTURE_PINCH) {
      leme_input_gesture_pinch_update(server, &event);
    } else {
      leme_input_gesture_swipe_update(server, &event);
    }
    return;
  case LEME_TOUCH_PHASE_END:
    if (step->kind == LEME_TOUCH_GESTURE_HOLD) {
      leme_input_gesture_hold_end(server, &event);
    } else if (step->kind == LEME_TOUCH_GESTURE_PINCH) {
      leme_input_gesture_pinch_end(server, &event);
    } else {
      leme_input_gesture_swipe_end(server, &event);
    }
    return;
  }
}

static void leme_input_touch_gesture_lift(struct leme_touch_state *state,
                                          int32_t id, bool cancelled) {
  const bool claimed = leme_touch_gesture_claimed(&state->gesture);
  const struct leme_touch_gesture_step step =
      leme_touch_gesture_up(&state->gesture, id);

  leme_input_touch_gesture_step(state, &step, cancelled);
  if (claimed && !leme_touch_gesture_claimed(&state->gesture)) {
    leme_input_cursor_hide(state->server);
  }
}

static int leme_input_touch_handle_tick(void *data) {
  struct leme_touch_state *state = data;
  const struct leme_touch_gesture_config config =
      leme_input_touch_gesture_config(state);

  state->msec = leme_input_touch_now();
  const struct leme_touch_gesture_step step =
      leme_touch_gesture_tick(&state->gesture, &config, state->msec);
  leme_input_touch_gesture_step(state, &step, false);
  return 0;
}

void leme_input_apply_touch_config(struct leme_server *server) {
  struct leme_touch_state *state = server->touch;
  struct leme_touch *device;
  bool dropped = false;

  if (state == NULL || server->config == NULL || server->cursor == NULL) {
    return;
  }
  wl_list_for_each(device, &state->devices, link) {
    const struct leme_touch_settings settings =
        leme_input_touch_settings(server->config, device->touch->base.name);
    const char *name =
        settings.output != NULL ? settings.output : device->touch->output_name;
    struct leme_output *output = name != NULL ? leme_output_find(server, name)
                                              : leme_input_touch_panel(server);
    const bool placed = output != NULL && output->wlr_output->enabled &&
                        wlr_output_layout_get(server->output_layout,
                                              output->wlr_output) != NULL;
    const bool usable =
        settings.enabled && (placed || (name == NULL && output == NULL));

    wlr_cursor_map_input_to_output(server->cursor, &device->touch->base,
                                   placed ? output->wlr_output : NULL);
    dropped = dropped || (device->usable && !usable);
    device->usable = usable;
  }
  if (dropped) {
    leme_input_touch_drop(state);
  }
}

static void leme_input_touch_handle_down(struct wl_listener *listener,
                                         void *data) {
  struct leme_touch_state *state = wl_container_of(listener, state, down);
  struct leme_server *server = state->server;
  const struct wlr_touch_down_event *event = data;
  const struct leme_touch *device = event->touch->data;
  struct leme_touch_point *point = NULL;
  struct leme_render_hit hit = {0};
  struct leme_output *output;
  double lx = 0.0;
  double ly = 0.0;

  if (device == NULL || !device->usable ||
      leme_input_touch_point(state, event->touch_id) != NULL) {
    return;
  }
  for (size_t index = 0; index < LEME_TOUCH_POINTS && point == NULL; index++) {
    if (!state->points[index].down) {
      point = &state->points[index];
    }
  }
  if (point == NULL) {
    return;
  }
  leme_session_notify_activity(server);
  wlr_cursor_absolute_to_layout_coords(server->cursor, &event->touch->base,
                                       event->x, event->y, &state->x,
                                       &state->y);
  lx = state->x;
  ly = state->y;
  leme_zoom_to_layout(server, &lx, &ly);
  *point = (struct leme_touch_point){.id = event->touch_id,
                                     .down = true,
                                     .msec = event->time_msec,
                                     .x = lx,
                                     .y = ly,
                                     .start_x = state->x,
                                     .start_y = state->y};
  state->msec = event->time_msec;
  output = leme_output_at(server, lx, ly);
  if (output != NULL && !leme_session_locked(server)) {
    leme_output_set_focused(server, output, false);
  }
  const struct leme_touch_gesture_config config =
      leme_input_touch_gesture_config(state);
  const struct leme_touch_gesture_step step = leme_touch_gesture_down(
      &state->gesture, &config,
      &(struct leme_touch_sample){
          .id = point->id,
          .x = state->x,
          .y = state->y,
          .msec = point->msec,
          .output = leme_input_touch_box(server, state->x, state->y)});
  if (leme_touch_gesture_claimed(&state->gesture)) {
    leme_input_touch_gesture_step(state, &step, false);
    if (state->tick != NULL) {
      (void)wl_event_source_timer_update(
          state->tick, config.wait_ms > 0 ? (int)config.wait_ms : 1);
    }
    return;
  }
  leme_input_cursor_hide(server);
  if (server->cursor_hidden) {
    wlr_cursor_warp(server->cursor, NULL, lx, ly);
  }
  (void)leme_render_at(server, lx, ly, &hit);
  if (leme_desk_owner_modal(server) || hit.surface == NULL ||
      !wlr_surface_accepts_touch(hit.surface, server->seat) ||
      !leme_session_surface_allowed(server, hit.surface)) {
    leme_input_touch_pointer_begin(state, point);
    return;
  }
  leme_input_focus_hit(server, &hit);
  if (!leme_session_locked(server)) {
    leme_layer_focus_on_button(hit.layer);
  }
  if (wlr_seat_touch_notify_down(server->seat, hit.surface, event->time_msec,
                                 event->touch_id, hit.surface_x,
                                 hit.surface_y) == 0) {
    return;
  }
  point->owner = LEME_TOUCH_CLIENT;
  point->origin_x = lx - hit.surface_x;
  point->origin_y = ly - hit.surface_y;
}

static void leme_input_touch_handle_motion(struct wl_listener *listener,
                                           void *data) {
  struct leme_touch_state *state = wl_container_of(listener, state, motion);
  struct leme_server *server = state->server;
  const struct wlr_touch_motion_event *event = data;
  struct leme_touch_point *point =
      leme_input_touch_point(state, event->touch_id);

  if (point == NULL) {
    return;
  }
  leme_session_notify_activity(server);
  wlr_cursor_absolute_to_layout_coords(server->cursor, &event->touch->base,
                                       event->x, event->y, &state->x,
                                       &state->y);
  point->x = state->x;
  point->y = state->y;
  leme_zoom_to_layout(server, &point->x, &point->y);
  point->msec = event->time_msec;
  state->msec = point->msec;
  leme_touch_gesture_motion(
      &state->gesture,
      &(struct leme_touch_sample){
          .id = point->id, .x = state->x, .y = state->y, .msec = point->msec});
  if (point->owner == LEME_TOUCH_CLIENT &&
      leme_input_touch_dragging(server, point)) {
    leme_input_touch_drag_motion(server, point);
  } else if (point->owner == LEME_TOUCH_CLIENT) {
    wlr_seat_touch_notify_motion(server->seat, event->time_msec, point->id,
                                 point->x - point->origin_x,
                                 point->y - point->origin_y);
  } else if (point->owner == LEME_TOUCH_POINTER) {
    leme_input_pointer_warp(server, NULL, point->msec, point->x, point->y);
    wlr_seat_pointer_notify_frame(server->seat);
    if (state->long_press != NULL &&
        hypot(state->x - point->start_x, state->y - point->start_y) >=
            leme_input_touch_pixels(
                server, point->start_x, point->start_y,
                server->config->gestures.touch.start_distance)) {
      (void)wl_event_source_timer_update(state->long_press, 0);
    }
  }
}

static void leme_input_touch_handle_up(struct wl_listener *listener,
                                       void *data) {
  struct leme_touch_state *state = wl_container_of(listener, state, up);
  const struct wlr_touch_up_event *event = data;
  struct leme_touch_point *point =
      leme_input_touch_point(state, event->touch_id);

  if (point == NULL) {
    return;
  }
  leme_session_notify_activity(state->server);
  point->msec = event->time_msec;
  state->msec = point->msec;
  leme_input_touch_gesture_lift(state, point->id, false);
  if (point->owner == LEME_TOUCH_CLIENT) {
    (void)wlr_seat_touch_notify_up(state->server->seat, event->time_msec,
                                   point->id);
  } else if (point->owner == LEME_TOUCH_POINTER) {
    leme_input_touch_pointer_release(state, point, true);
    leme_input_cursor_hide(state->server);
  }
  point->down = false;
  point->owner = LEME_TOUCH_NONE;
}

static void leme_input_touch_handle_cancel(struct wl_listener *listener,
                                           void *data) {
  struct leme_touch_state *state = wl_container_of(listener, state, cancel);
  const struct wlr_touch_cancel_event *event = data;
  struct leme_touch_point *point =
      leme_input_touch_point(state, event->touch_id);
  const struct wlr_touch_point *held =
      point != NULL && point->owner == LEME_TOUCH_CLIENT
          ? wlr_seat_touch_get_point(state->server->seat, point->id)
          : NULL;

  if (point == NULL) {
    return;
  }
  state->msec = event->time_msec;
  leme_input_touch_gesture_lift(state, point->id, true);
  if (held != NULL && held->client != NULL) {
    leme_input_touch_cancel_client(state, held->client);
  }
  if (point->owner == LEME_TOUCH_POINTER) {
    leme_input_touch_pointer_release(state, point, false);
    leme_input_cursor_hide(state->server);
  }
  point->down = false;
  point->owner = LEME_TOUCH_NONE;
}

static void leme_input_touch_handle_frame(struct wl_listener *listener,
                                          void *data) {
  struct leme_touch_state *state = wl_container_of(listener, state, frame);
  const struct leme_touch_gesture_config config =
      leme_input_touch_gesture_config(state);
  const struct leme_touch_gesture_step step =
      leme_touch_gesture_frame(&state->gesture, &config, state->msec);

  (void)data;
  leme_input_touch_gesture_step(state, &step, false);
  wlr_seat_touch_notify_frame(state->server->seat);
}

static void leme_input_touch_handle_layout_change(struct wl_listener *listener,
                                                  void *data) {
  struct leme_touch_state *state =
      wl_container_of(listener, state, layout_change);

  (void)data;
  leme_input_apply_touch_config(state->server);
}

static void leme_input_touch_remove(struct leme_touch *device) {
  struct leme_touch_state *state = device->state;

  leme_input_touch_drop(state);
  wlr_cursor_detach_input_device(state->server->cursor, &device->touch->base);
  device->touch->data = NULL;
  wl_list_remove(&device->destroy.link);
  wl_list_remove(&device->link);
  free(device);
}

static void leme_input_touch_handle_destroy(struct wl_listener *listener,
                                            void *data) {
  struct leme_touch *device = wl_container_of(listener, device, destroy);
  struct leme_server *server = device->state->server;

  (void)data;
  leme_input_touch_remove(device);
  leme_input_update_capabilities(server);
  leme_public_server_invalidate(server);
}

void leme_input_touch_add(struct leme_server *server,
                          struct wlr_input_device *device) {
  struct leme_touch_state *state = server->touch;
  struct leme_touch *touch = state == NULL ? NULL : calloc(1, sizeof(*touch));

  if (touch == NULL) {
    return;
  }
  touch->state = state;
  touch->touch = wlr_touch_from_input_device(device);
  touch->touch->data = touch;
  if (leme_public_model_available(server->public_model) &&
      leme_public_model_issue_id(server->public_model, &touch->public_id) !=
          LEME_PUBLIC_OK) {
    leme_public_model_disable(server->public_model);
  }
  touch->destroy.notify = leme_input_touch_handle_destroy;
  wl_signal_add(&device->events.destroy, &touch->destroy);
  wl_list_insert(&state->devices, &touch->link);
  wlr_cursor_attach_input_device(server->cursor, device);
  leme_input_apply_touch_config(server);
  leme_public_server_invalidate(server);
}

bool leme_input_touch_present(const struct leme_server *server) {
  return server->touch != NULL && !wl_list_empty(&server->touch->devices);
}

enum leme_public_status
leme_input_public_touches(const struct leme_server *server,
                          leme_public_input_visitor visit, void *context) {
  if (server == NULL || visit == NULL)
    return LEME_PUBLIC_INVALID;
  if (leme_session_locked(server))
    return LEME_PUBLIC_LOCKED;
  if (!leme_public_model_available(server->public_model))
    return LEME_PUBLIC_UNAVAILABLE;
  if (server->touch == NULL)
    return LEME_PUBLIC_OK;
  const struct leme_touch *touch = NULL;
  wl_list_for_each(touch, &server->touch->devices, link) {
    struct wlr_input_device *base = &touch->touch->base;
    struct leme_public_input_info info = {
        .id = touch->public_id,
        .name = base->name,
        .seat = server->seat == NULL ? NULL : server->seat->name,
        .touch = true,
        .libinput = wlr_input_device_is_libinput(base)};
    struct libinput_device *device =
        info.libinput ? wlr_libinput_get_device_handle(base) : NULL;
    if (device != NULL) {
      info.has_ids = true;
      info.vendor = libinput_device_get_id_vendor(device);
      info.product = libinput_device_get_id_product(device);
    }
    const enum leme_public_status status = visit(context, &info);
    if (status != LEME_PUBLIC_OK)
      return status;
  }
  return LEME_PUBLIC_OK;
}

void leme_input_touch_events_init(struct leme_server *server) {
  struct leme_touch_state *state = calloc(1, sizeof(*state));

  if (state == NULL) {
    return;
  }
  state->server = server;
  wl_list_init(&state->devices);
  leme_touch_gesture_init(&state->gesture);
  state->long_press =
      wl_event_loop_add_timer(wl_display_get_event_loop(server->display),
                              leme_input_touch_handle_long_press, state);
  state->tick =
      wl_event_loop_add_timer(wl_display_get_event_loop(server->display),
                              leme_input_touch_handle_tick, state);
  state->down.notify = leme_input_touch_handle_down;
  wl_signal_add(&server->cursor->events.touch_down, &state->down);
  state->up.notify = leme_input_touch_handle_up;
  wl_signal_add(&server->cursor->events.touch_up, &state->up);
  state->motion.notify = leme_input_touch_handle_motion;
  wl_signal_add(&server->cursor->events.touch_motion, &state->motion);
  state->cancel.notify = leme_input_touch_handle_cancel;
  wl_signal_add(&server->cursor->events.touch_cancel, &state->cancel);
  state->frame.notify = leme_input_touch_handle_frame;
  wl_signal_add(&server->cursor->events.touch_frame, &state->frame);
  state->layout_change.notify = leme_input_touch_handle_layout_change;
  wl_signal_add(&server->output_layout->events.change, &state->layout_change);
  server->touch = state;
}

void leme_input_touches_finish(struct leme_server *server) {
  struct leme_touch_state *state = server->touch;
  struct leme_touch *device;
  struct leme_touch *temporary;

  if (state == NULL) {
    return;
  }
  wl_list_for_each_safe(device, temporary, &state->devices, link) {
    leme_input_touch_remove(device);
  }
  wl_list_remove(&state->down.link);
  wl_list_remove(&state->up.link);
  wl_list_remove(&state->motion.link);
  wl_list_remove(&state->cancel.link);
  wl_list_remove(&state->frame.link);
  wl_list_remove(&state->layout_change.link);
  if (state->long_press != NULL) {
    (void)wl_event_source_remove(state->long_press);
  }
  if (state->tick != NULL) {
    (void)wl_event_source_remove(state->tick);
  }
  server->touch = NULL;
  free(state);
}
