#include "core/command.h"
#include "core/server.h"
#include "input/input.h"
#include "input/internal.h"
#include "input/pinch_zoom.h"
#include "input/pointer_internal.h"
#include "input/swipe_tracker.h"
#include "input/touch_gesture.h"
#include "output/output.h"
#include "overview/overview.h"
#include "protocols/input.h"
#include "protocols/session.h"
#include "shell/special.h"
#include "shell/view.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_seat.h>

#define LEME_GESTURE_PINCH_DECIDE 0.1
#define LEME_GESTURE_ROTATE_DECIDE 10.0

const struct leme_binding *leme_input_gesture_binding(
    const struct leme_server *server, enum leme_binding_source source,
    enum leme_binding_trigger trigger, uint32_t fingers, uint32_t modifiers,
    enum leme_gesture_direction direction, enum leme_edge_side edge) {
  const struct leme_mode *mode = server->active_mode;
  const struct leme_binding *shared = NULL;

  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];

    if (binding->trigger != trigger || binding->fingers != fingers ||
        binding->modifiers != modifiers || binding->direction != direction ||
        binding->edge != edge || binding->held != 0) {
      continue;
    }
    if (binding->source == source) {
      return binding;
    }
    if (shared == NULL && binding->source == LEME_SOURCE_ANY) {
      shared = binding;
    }
  }
  return shared;
}

static const struct leme_binding *
leme_input_gesture_swipe_binding(const struct leme_server *server,
                                 enum leme_gesture_direction direction) {
  const struct leme_gesture_state *state = &server->gesture_route;

  return state->source == LEME_SOURCE_MOUSE
             ? leme_input_mouse_binding(server, LEME_BINDING_BUTTON,
                                        state->button, state->held,
                                        state->modifiers, direction)
             : leme_input_gesture_binding(
                   server, state->source, LEME_BINDING_SWIPE, state->fingers,
                   state->modifiers, direction, LEME_EDGE_NONE);
}

static bool leme_input_gesture_candidate(const struct leme_server *server,
                                         enum leme_binding_source source,
                                         enum leme_binding_trigger trigger,
                                         uint32_t fingers, uint32_t modifiers) {
  const struct leme_mode *mode = server->active_mode;

  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];

    if (binding->trigger == trigger && binding->fingers == fingers &&
        binding->modifiers == modifiers &&
        binding->direction != LEME_GESTURE_NONE &&
        (binding->source == source || binding->source == LEME_SOURCE_ANY)) {
      return true;
    }
  }
  return false;
}

static const struct leme_binding *
leme_input_gesture_screen(const struct leme_server *server, uint32_t modifiers,
                          enum leme_edge_side edge, enum leme_edge_half half) {
  const struct leme_mode *mode = server->active_mode;
  const struct leme_binding *whole = NULL;

  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];

    if (binding->trigger != LEME_BINDING_SCREEN ||
        binding->modifiers != modifiers || binding->edge != edge) {
      continue;
    }
    if (binding->half == half) {
      return binding;
    }
    if (binding->half == LEME_EDGE_WHOLE) {
      whole = binding;
    }
  }
  return whole;
}

static enum leme_edge_side leme_input_gesture_across(enum leme_edge_side edge) {
  switch (edge) {
  case LEME_EDGE_LEFT:
    return LEME_EDGE_RIGHT;
  case LEME_EDGE_RIGHT:
    return LEME_EDGE_LEFT;
  case LEME_EDGE_TOP:
    return LEME_EDGE_BOTTOM;
  case LEME_EDGE_BOTTOM:
    return LEME_EDGE_TOP;
  case LEME_EDGE_NONE:
    break;
  }
  return LEME_EDGE_NONE;
}

static enum leme_gesture_direction
leme_input_gesture_inward(enum leme_edge_side edge) {
  switch (edge) {
  case LEME_EDGE_LEFT:
    return LEME_GESTURE_RIGHT;
  case LEME_EDGE_RIGHT:
    return LEME_GESTURE_LEFT;
  case LEME_EDGE_TOP:
    return LEME_GESTURE_DOWN;
  case LEME_EDGE_BOTTOM:
    return LEME_GESTURE_UP;
  case LEME_EDGE_NONE:
    break;
  }
  return LEME_GESTURE_NONE;
}

void leme_input_gesture_run(struct leme_server *server,
                            const struct leme_binding *binding) {
  if (leme_session_command_allowed(server, &binding->command)) {
    (void)leme_command_execute(server, &binding->command);
  }
}

static double leme_input_gesture_along(enum leme_gesture_direction direction,
                                       double dx, double dy) {
  switch (direction) {
  case LEME_GESTURE_UP:
    return -dy;
  case LEME_GESTURE_DOWN:
    return dy;
  case LEME_GESTURE_LEFT:
    return -dx;
  case LEME_GESTURE_RIGHT:
    return dx;
  case LEME_GESTURE_NONE:
  case LEME_GESTURE_IN:
  case LEME_GESTURE_OUT:
  case LEME_GESTURE_BEGIN:
    break;
  }
  return 0.0;
}

static enum leme_gesture_direction
leme_input_gesture_opposite(enum leme_gesture_direction direction) {
  switch (direction) {
  case LEME_GESTURE_UP:
    return LEME_GESTURE_DOWN;
  case LEME_GESTURE_DOWN:
    return LEME_GESTURE_UP;
  case LEME_GESTURE_LEFT:
    return LEME_GESTURE_RIGHT;
  case LEME_GESTURE_RIGHT:
    return LEME_GESTURE_LEFT;
  case LEME_GESTURE_IN:
    return LEME_GESTURE_OUT;
  case LEME_GESTURE_OUT:
    return LEME_GESTURE_IN;
  case LEME_GESTURE_NONE:
  case LEME_GESTURE_BEGIN:
    break;
  }
  return LEME_GESTURE_NONE;
}

static enum leme_gesture_axis
leme_input_gesture_axis(const struct leme_binding *binding) {
  if (binding == NULL || binding->repeat) {
    return LEME_GESTURE_AXIS_NONE;
  }
  switch (binding->command.type) {
  case LEME_COMMAND_TOGGLE_OVERVIEW:
    return LEME_GESTURE_AXIS_OVERVIEW;
  case LEME_COMMAND_TOGGLE_SPECIAL:
    return LEME_GESTURE_AXIS_SPECIAL;
  case LEME_COMMAND_TOGGLE_FULLSCREEN:
    return LEME_GESTURE_AXIS_FULLSCREEN;
  default:
    return LEME_GESTURE_AXIS_NONE;
  }
}

static uint16_t leme_input_gesture_special(const struct leme_server *server,
                                           const struct leme_binding *binding) {
  return binding == NULL
             ? 0
             : leme_config_special_id(server->config, binding->command.text);
}

static enum leme_overview_layout
leme_input_gesture_overview(const struct leme_server *server,
                            const struct leme_binding *binding) {
  enum leme_overview_layout layout = leme_overview_open_layout(server);

  if (binding != NULL) {
    (void)leme_config_overview_layout(server->config, binding->command.text,
                                      &layout);
  }
  return layout;
}

static bool leme_input_gesture_axis_on(const struct leme_server *server,
                                       enum leme_gesture_axis axis,
                                       const struct leme_binding *opening) {
  switch (axis) {
  case LEME_GESTURE_AXIS_OVERVIEW:
    return server->overview != NULL &&
           (opening == NULL ||
            leme_overview_open_layout(server) ==
                leme_input_gesture_overview(server, opening));
  case LEME_GESTURE_AXIS_SPECIAL:
    return opening == NULL ? leme_special_shown(server->focused_output)
                           : leme_special_shown_id(server->focused_output) ==
                                 leme_input_gesture_special(server, opening);
  case LEME_GESTURE_AXIS_FULLSCREEN:
    return server->focused_view != NULL && server->focused_view->fullscreen;
  case LEME_GESTURE_AXIS_NONE:
    break;
  }
  return false;
}

static enum leme_gesture_axis_action leme_input_gesture_decide(
    const struct leme_server *server, const struct leme_binding *along,
    const struct leme_binding *against, enum leme_gesture_axis *axis) {
  const enum leme_gesture_axis ahead = leme_input_gesture_axis(along);
  const enum leme_gesture_axis behind = leme_input_gesture_axis(against);

  return leme_gesture_axis_decide(
      ahead, leme_input_gesture_axis_on(server, ahead, along), behind,
      leme_input_gesture_axis_on(server, behind, NULL), axis);
}

uint32_t leme_input_gesture_touch_fingers(const struct leme_server *server) {
  const struct leme_mode *mode = server->active_mode;
  const uint32_t modifiers = leme_input_modifiers(server);
  const bool bindings = !leme_input_protocols_shortcuts_inhibited(server);
  const uint32_t tag_swipe = server->config->gestures.workspace_switch.fingers;
  uint32_t fingers = tag_swipe < 32 ? 1u << tag_swipe : 0;

  if (leme_session_locked(server)) {
    return 0;
  }
  for (size_t i = 0; bindings && mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];
    const bool gesture = binding->trigger == LEME_BINDING_SWIPE ||
                         binding->trigger == LEME_BINDING_PINCH ||
                         binding->trigger == LEME_BINDING_HOLD;

    if (gesture && binding->modifiers == modifiers &&
        binding->source != LEME_SOURCE_PAD) {
      fingers |= 1u << binding->fingers;
    }
  }
  return fingers & ~7u;
}

uint32_t leme_input_gesture_screen_edges(const struct leme_server *server) {
  const struct leme_mode *mode = server->active_mode;
  const uint32_t modifiers = leme_input_modifiers(server);
  uint32_t edges = 0;

  if (leme_session_locked(server) ||
      leme_input_protocols_shortcuts_inhibited(server)) {
    return 0;
  }
  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];

    if (binding->trigger != LEME_BINDING_SCREEN ||
        binding->modifiers != modifiers) {
      continue;
    }
    edges |= leme_touch_gesture_edge_bit(binding->edge, binding->half);
    if (leme_input_gesture_axis_on(server, leme_input_gesture_axis(binding),
                                   NULL)) {
      edges |= leme_touch_gesture_edge_bit(
          leme_input_gesture_across(binding->edge), binding->half);
    }
  }
  return edges;
}

static const struct leme_overview_gesture_settings *
leme_input_gesture_scrub_settings(const struct leme_server *server) {
  return server->gesture_route.axis == LEME_GESTURE_AXIS_SPECIAL
             ? &server->config->gestures.special
             : &server->config->gestures.overview;
}

static double
leme_input_gesture_scrub_distance(const struct leme_server *server,
                                  const struct leme_gesture_event *event) {
  const enum leme_gesture_direction direction = server->gesture_route.direction;

  if (!event->direct) {
    return leme_input_gesture_scrub_settings(server)->distance;
  }
  return direction == LEME_GESTURE_LEFT || direction == LEME_GESTURE_RIGHT
             ? event->extent_x
             : event->extent_y;
}

static void leme_input_gesture_scrub_update(struct leme_server *server,
                                            double progress) {
  if (server->gesture_route.axis == LEME_GESTURE_AXIS_SPECIAL) {
    leme_special_scrub_update(server->focused_output, progress);
  } else {
    leme_overview_scrub_update(server, progress);
  }
}

static void leme_input_gesture_scrub_end(struct leme_server *server,
                                         bool commit, double velocity) {
  if (server->gesture_route.axis == LEME_GESTURE_AXIS_SPECIAL) {
    leme_special_scrub_end(server->focused_output, commit, velocity);
  } else {
    leme_overview_scrub_end(server, commit, velocity);
  }
}

static void
leme_input_gesture_scrub_release(struct leme_server *server,
                                 const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  leme_swipe_tracker_push(&state->tracker, 0.0, event->time_msec);
  const bool commit =
      !event->cancelled &&
      leme_swipe_commits(&state->tracker, state->progress,
                         leme_input_gesture_scrub_settings(server)->threshold,
                         event->time_msec);
  const double velocity =
      event->cancelled
          ? 0.0
          : leme_swipe_tracker_velocity(&state->tracker, event->time_msec);

  leme_input_gesture_scrub_end(server, commit, velocity);
}

static bool leme_input_gesture_scrub_begin(struct leme_server *server,
                                           enum leme_gesture_axis axis,
                                           const struct leme_binding *opening) {
  struct leme_gesture_state *state = &server->gesture_route;
  const struct leme_workspace_switch_gesture_settings *flick =
      &server->config->gestures.workspace_switch;
  struct wlr_input_device *device = state->device;

  if (axis == LEME_GESTURE_AXIS_SPECIAL
          ? !leme_special_scrub_begin(
                server->focused_output,
                leme_input_gesture_special(server, opening))
          : axis != LEME_GESTURE_AXIS_OVERVIEW ||
                !leme_overview_scrub_begin(
                    server, leme_input_gesture_overview(server, opening))) {
    return false;
  }
  state->route = LEME_GESTURE_ROUTE_SCRUB;
  state->axis = axis;
  state->progress = 0.0;
  leme_swipe_tracker_init(&state->tracker, flick->velocity_window_ms,
                          flick->deceleration);
  if (device != NULL && wlr_input_device_is_libinput(device)) {
    (void)leme_gesture_accel_begin(&server->gesture.accel,
                                   wlr_libinput_get_device_handle(device));
  }
  return true;
}

static bool leme_input_gesture_reached(const struct leme_server *server) {
  const struct leme_gesture_state *state = &server->gesture_route;
  const struct leme_gesture_bind_settings *binds =
      &server->config->gestures.binds;
  const enum leme_gesture_direction direction = state->direction;

  if (direction == LEME_GESTURE_IN) {
    return 1.0 - state->scale >= binds->scale;
  }
  if (direction == LEME_GESTURE_OUT) {
    return state->scale - 1.0 >= binds->scale;
  }
  return leme_input_gesture_along(direction, state->dx, state->dy) >=
         binds->distance;
}

static void leme_input_gesture_fire(struct leme_server *server) {
  struct leme_gesture_state *state = &server->gesture_route;
  const struct leme_binding *binding = state->binding;

  if (binding == NULL || !leme_input_gesture_reached(server)) {
    return;
  }
  state->binding = NULL;
  leme_input_gesture_run(server, binding);
}

static void leme_input_gesture_step(struct leme_server *server) {
  struct leme_gesture_state *state = &server->gesture_route;
  bool vertical = false;
  const int steps =
      leme_swipe_steps(&state->dx, &state->dy,
                       server->config->gestures.binds.distance, &vertical);
  const enum leme_gesture_direction direction =
      steps > 0 ? (vertical ? LEME_GESTURE_DOWN : LEME_GESTURE_RIGHT)
                : (vertical ? LEME_GESTURE_UP : LEME_GESTURE_LEFT);

  const bool forward =
      (steps > 0) != (state->source == LEME_SOURCE_PAD &&
                      leme_input_gesture_natural_scroll(server, state->device));

  for (int fired = 0; fired < abs(steps) && state->stepping; fired++) {
    const struct leme_binding *binding =
        leme_input_gesture_swipe_binding(server, direction);

    if (binding != NULL && binding->repeat) {
      leme_input_gesture_run(server, binding);
    } else if (state->select && !vertical) {
      leme_overview_act(server,
                        forward ? LEME_OVERVIEW_RIGHT : LEME_OVERVIEW_LEFT);
    } else {
      return;
    }
  }
}

static void leme_input_gesture_advance(struct leme_server *server) {
  if (server->gesture_route.stepping) {
    leme_input_gesture_step(server);
  } else if (server->config->gestures.binds.fire ==
             LEME_GESTURE_FIRE_THRESHOLD) {
    leme_input_gesture_fire(server);
  }
}

static enum leme_binding_source
leme_input_gesture_source(const struct leme_gesture_event *event) {
  return event->button != 0 ? LEME_SOURCE_MOUSE
         : event->direct    ? LEME_SOURCE_TOUCH
                            : LEME_SOURCE_PAD;
}

static bool leme_input_gesture_owns(const struct leme_server *server,
                                    enum leme_binding_trigger kind,
                                    const struct leme_gesture_event *event) {
  const struct leme_gesture_state *state = &server->gesture_route;

  return state->route != LEME_GESTURE_ROUTE_IDLE && state->kind == kind &&
         state->source == leme_input_gesture_source(event) &&
         (state->device == NULL || event->device == NULL ||
          state->device == event->device);
}

static bool leme_input_gesture_forward(struct leme_server *server) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (state->source != LEME_SOURCE_PAD) {
    *state = (struct leme_gesture_state){0};
    return false;
  }
  state->route = LEME_GESTURE_ROUTE_FORWARD;
  return true;
}

static void leme_input_gesture_start(struct leme_server *server,
                                     enum leme_binding_trigger kind,
                                     const struct leme_gesture_event *event) {
  leme_input_gesture_cancel(server);
  leme_session_notify_activity(server);
  server->gesture_route = (struct leme_gesture_state){
      .route = LEME_GESTURE_ROUTE_FORWARD,
      .kind = kind,
      .fingers = event->fingers,
      .modifiers = event->button != 0 ? server->mouse_bind.modifiers
                                      : leme_input_modifiers(server),
      .begin_msec = event->time_msec,
      .source = leme_input_gesture_source(event),
      .bindings = !leme_input_protocols_shortcuts_inhibited(server) &&
                  !leme_session_locked(server) &&
                  !leme_input_pointer_grab_active(server) &&
                  server->seat->drag == NULL,
      .scale = 1.0,
      .device = event->device,
      .button = event->button,
      .held = event->held,
  };
}

static void
leme_input_gesture_zoom_content(struct leme_server *server,
                                const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  state->zoom_content_x = event->x;
  state->zoom_content_y = event->y;
  leme_zoom_to_layout(server, &state->zoom_content_x, &state->zoom_content_y);
}

static bool
leme_input_gesture_zoom_begin(struct leme_server *server,
                              const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;
  struct leme_output *output =
      event->direct
          ? leme_output_at(server, event->x, event->y)
          : leme_output_at(server, server->cursor->x, server->cursor->y);

  if (output == NULL || !state->bindings || server->overview != NULL ||
      (state->kind == LEME_BINDING_SWIPE &&
       !(output->zoom.view.factor > LEME_ZOOM_MIN)) ||
      leme_input_gesture_binding(server, state->source, LEME_BINDING_PINCH,
                                 event->fingers, state->modifiers,
                                 LEME_GESTURE_NONE, LEME_EDGE_NONE) == NULL) {
    return false;
  }
  leme_output_set_focused(server, output, false);
  state->route = LEME_GESTURE_ROUTE_ZOOM;
  state->zoom_output = output;
  state->zoom_start = output->zoom.target;
  leme_input_gesture_zoom_content(server, event);
  return true;
}

static void
leme_input_gesture_zoom_update(struct leme_server *server,
                               const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;
  struct leme_output *output = state->zoom_output;
  const struct leme_workspace_switch_gesture_settings *flick =
      &server->config->gestures.workspace_switch;
  const struct leme_pinch_zoom_level level =
      leme_pinch_zoom_level(state->zoom_start, event->scale);

  state->zoom_start = leme_pinch_zoom_rebase(state->zoom_start, event->scale);
  if (level.overview && !state->zoom_overview && server->overview == NULL) {
    leme_zoom_track(output, LEME_ZOOM_MIN);
    leme_output_set_focused(server, output, false);
    state->zoom_overview =
        leme_overview_scrub_begin(server, leme_overview_open_layout(server));
    state->axis = LEME_GESTURE_AXIS_OVERVIEW;
    state->progress = 0.0;
    leme_swipe_tracker_init(&state->tracker, flick->velocity_window_ms,
                            flick->deceleration);
  }
  if (level.overview && state->zoom_overview) {
    leme_swipe_tracker_push(&state->tracker, level.progress - state->progress,
                            event->time_msec);
    state->progress = level.progress;
    leme_overview_scrub_update(server, level.progress);
    return;
  }
  if (state->zoom_overview) {
    leme_overview_close(server);
    state->zoom_overview = false;
    leme_input_gesture_zoom_content(server, event);
  }
  leme_zoom_track(output, level.factor);
  if (event->direct) {
    leme_zoom_hold(output, state->zoom_content_x, state->zoom_content_y,
                   event->x, event->y);
  } else if (output->zoom.view.factor > LEME_ZOOM_MIN) {
    leme_input_pointer_warp(server, event->device, event->time_msec,
                            server->cursor->x + event->dx,
                            server->cursor->y + event->dy);
    leme_zoom_follow(server, server->cursor->x, server->cursor->y);
  }
}

static void
leme_input_gesture_zoom_end(struct leme_server *server,
                            const struct leme_gesture_event *event) {
  if (server->gesture_route.zoom_overview) {
    leme_input_gesture_scrub_release(server, event);
  } else {
    leme_zoom_track_end(server->gesture_route.zoom_output);
  }
}

void leme_input_gesture_cancel(struct leme_server *server) {
  struct leme_gesture_state *state = &server->gesture_route;
  struct timespec now = {0};

  switch (state->route) {
  case LEME_GESTURE_ROUTE_IDLE:
    return;
  case LEME_GESTURE_ROUTE_PENDING:
  case LEME_GESTURE_ROUTE_WORKSPACE:
    if (state->workspace) {
      leme_input_workspace_gesture_cancel(server);
    }
    break;
  case LEME_GESTURE_ROUTE_BINDING:
    break;
  case LEME_GESTURE_ROUTE_SCRUB:
    leme_input_workspace_gesture_reset(server);
    leme_input_gesture_scrub_end(server, false, 0.0);
    break;
  case LEME_GESTURE_ROUTE_GRAB:
    leme_input_pointer_gesture_grab_end(server, true);
    break;
  case LEME_GESTURE_ROUTE_ZOOM:
    leme_input_gesture_zoom_end(
        server, &(const struct leme_gesture_event){.cancelled = true});
    break;
  case LEME_GESTURE_ROUTE_FORWARD: {
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    const uint32_t time_msec = (uint32_t)((uint64_t)now.tv_sec * 1000u +
                                          (uint64_t)now.tv_nsec / 1000000u);
    switch (state->kind) {
    case LEME_BINDING_SWIPE:
      wlr_pointer_gestures_v1_send_swipe_end(server->pointer_gestures,
                                             server->seat, time_msec, true);
      break;
    case LEME_BINDING_PINCH:
      wlr_pointer_gestures_v1_send_pinch_end(server->pointer_gestures,
                                             server->seat, time_msec, true);
      break;
    case LEME_BINDING_HOLD:
      wlr_pointer_gestures_v1_send_hold_end(server->pointer_gestures,
                                            server->seat, time_msec, true);
      break;
    case LEME_BINDING_KEY:
    case LEME_BINDING_EDGE:
    case LEME_BINDING_SWITCH:
    case LEME_BINDING_SCROLL:
    case LEME_BINDING_SCREEN:
    case LEME_BINDING_BUTTON:
      break;
    }
    break;
  }
  }
  server->gesture_route = (struct leme_gesture_state){0};
}

bool leme_input_gesture_switches_tags(const struct leme_server *server,
                                      const struct leme_gesture_event *event) {
  const uint32_t fingers = server->config->gestures.workspace_switch.fingers;

  return event->button != 0
             ? leme_input_mouse_tag_drag(server, event->button, event->held,
                                         server->mouse_bind.modifiers)
             : fingers != 0 && event->fingers == fingers;
}

void leme_input_gesture_swipe_begin(struct leme_server *server,
                                    const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  leme_input_gesture_start(server, LEME_BINDING_SWIPE, event);
  if (event->screen_edge != LEME_EDGE_NONE) {
    state->route = LEME_GESTURE_ROUTE_PENDING;
    return;
  }
  if (event->direct && leme_input_gesture_zoom_begin(server, event)) {
    return;
  }
  const struct leme_binding *grab =
      state->bindings && state->source != LEME_SOURCE_MOUSE
          ? leme_input_gesture_swipe_binding(server, LEME_GESTURE_NONE)
          : NULL;
  if (grab != NULL) {
    if (event->direct) {
      leme_input_cursor_touch(server);
    }
    if (leme_input_pointer_gesture_grab_begin(
            server, grab->command.type == LEME_COMMAND_GESTURE_RESIZE)) {
      state->route = LEME_GESTURE_ROUTE_GRAB;
    } else if (leme_input_gesture_forward(server)) {
      wlr_pointer_gestures_v1_send_swipe_begin(server->pointer_gestures,
                                               server->seat, event->time_msec,
                                               event->fingers);
    }
    return;
  }
  state->select = state->bindings && server->overview != NULL &&
                  leme_input_gesture_switches_tags(server, event);
  state->bindings = state->bindings &&
                    (state->source == LEME_SOURCE_MOUSE
                         ? leme_input_mouse_drags(server, state->button,
                                                  state->held, state->modifiers)
                         : leme_input_gesture_candidate(
                               server, state->source, LEME_BINDING_SWIPE,
                               event->fingers, state->modifiers));
  const bool taken =
      server->overview != NULL || leme_special_shown(server->focused_output) ||
      (state->bindings &&
       (leme_input_gesture_swipe_binding(server, LEME_GESTURE_LEFT) != NULL ||
        leme_input_gesture_swipe_binding(server, LEME_GESTURE_RIGHT) != NULL));
  switch (taken ? LEME_WORKSPACE_SWIPE_IGNORED
                : leme_input_workspace_swipe_begin(server, event)) {
  case LEME_WORKSPACE_SWIPE_IGNORED:
  case LEME_WORKSPACE_SWIPE_DECLINED:
    if (state->bindings || state->select) {
      state->route = LEME_GESTURE_ROUTE_PENDING;
    } else if (leme_input_gesture_forward(server)) {
      wlr_pointer_gestures_v1_send_swipe_begin(server->pointer_gestures,
                                               server->seat, event->time_msec,
                                               event->fingers);
    }
    break;
  case LEME_WORKSPACE_SWIPE_PENDING:
    state->route = LEME_GESTURE_ROUTE_PENDING;
    state->workspace = true;
    break;
  case LEME_WORKSPACE_SWIPE_ENGAGED:
    state->route = LEME_GESTURE_ROUTE_WORKSPACE;
    state->workspace = true;
    break;
  }
}

void leme_input_gesture_swipe_update(struct leme_server *server,
                                     const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (!leme_input_gesture_owns(server, LEME_BINDING_SWIPE, event)) {
    return;
  }
  leme_session_notify_activity(server);
  switch (state->route) {
  case LEME_GESTURE_ROUTE_IDLE:
    return;
  case LEME_GESTURE_ROUTE_FORWARD:
    wlr_pointer_gestures_v1_send_swipe_update(server->pointer_gestures,
                                              server->seat, event->time_msec,
                                              event->dx, event->dy);
    return;
  case LEME_GESTURE_ROUTE_WORKSPACE:
    (void)leme_input_workspace_swipe_update(server, event);
    return;
  case LEME_GESTURE_ROUTE_BINDING:
    state->dx += event->dx;
    state->dy += event->dy;
    leme_input_gesture_advance(server);
    return;
  case LEME_GESTURE_ROUTE_SCRUB: {
    const double progress = fmin(
        1.0,
        fmax(0.0, state->progress +
                      leme_input_gesture_along(state->direction, event->dx,
                                               event->dy) /
                          leme_input_gesture_scrub_distance(server, event)));

    leme_swipe_tracker_push(&state->tracker, progress - state->progress,
                            event->time_msec);
    state->progress = progress;
    leme_input_gesture_scrub_update(server, progress);
    return;
  }
  case LEME_GESTURE_ROUTE_GRAB:
    leme_input_pointer_gesture_grab_motion(server, event->time_msec, event->dx,
                                           event->dy);
    return;
  case LEME_GESTURE_ROUTE_ZOOM:
    leme_zoom_hold(state->zoom_output, state->zoom_content_x,
                   state->zoom_content_y, event->x, event->y);
    return;
  case LEME_GESTURE_ROUTE_PENDING:
    state->dx += event->dx;
    state->dy += event->dy;
    break;
  }
  if (state->workspace) {
    switch (leme_input_workspace_swipe_update(server, event)) {
    case LEME_WORKSPACE_SWIPE_PENDING:
      return;
    case LEME_WORKSPACE_SWIPE_ENGAGED:
      state->route = LEME_GESTURE_ROUTE_WORKSPACE;
      return;
    case LEME_WORKSPACE_SWIPE_IGNORED:
    case LEME_WORKSPACE_SWIPE_DECLINED:
      state->workspace = false;
      break;
    }
  }
  if (hypot(state->dx, state->dy) < LEME_GESTURE_DECIDE_DISTANCE) {
    return;
  }
  const enum leme_edge_side edge = event->screen_edge;
  const enum leme_gesture_direction direction =
      edge != LEME_EDGE_NONE ? leme_input_gesture_inward(edge)
      : fabs(state->dy) >= fabs(state->dx)
          ? (state->dy < 0.0 ? LEME_GESTURE_UP : LEME_GESTURE_DOWN)
          : (state->dx < 0.0 ? LEME_GESTURE_LEFT : LEME_GESTURE_RIGHT);
  const struct leme_binding *binding =
      !state->bindings ? NULL
      : edge != LEME_EDGE_NONE
          ? leme_input_gesture_screen(server, state->modifiers, edge,
                                      event->screen_half)
          : leme_input_gesture_swipe_binding(server, direction);
  const struct leme_binding *against =
      !state->bindings ? NULL
      : edge != LEME_EDGE_NONE
          ? leme_input_gesture_screen(server, state->modifiers,
                                      leme_input_gesture_across(edge),
                                      event->screen_half)
          : leme_input_gesture_swipe_binding(
                server, leme_input_gesture_opposite(direction));
  enum leme_gesture_axis axis = LEME_GESTURE_AXIS_NONE;
  const enum leme_gesture_axis_action action =
      leme_input_gesture_decide(server, binding, against, &axis);
  const bool acts =
      action == LEME_GESTURE_AXIS_OPEN || action == LEME_GESTURE_AXIS_CLOSE;

  state->direction = direction;
  if (acts &&
      leme_input_gesture_scrub_begin(
          server, axis, action == LEME_GESTURE_AXIS_OPEN ? binding : NULL)) {
    return;
  }
  if (action == LEME_GESTURE_AXIS_CLOSE) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    state->binding = against;
    leme_input_gesture_advance(server);
    return;
  }
  if (binding != NULL) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    state->stepping = binding->repeat;
    state->binding =
        binding->repeat || action == LEME_GESTURE_AXIS_SWALLOW ? NULL : binding;
    leme_input_gesture_advance(server);
    return;
  }
  if (state->select &&
      (direction == LEME_GESTURE_LEFT || direction == LEME_GESTURE_RIGHT)) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    state->stepping = true;
    leme_input_gesture_advance(server);
    return;
  }
  if (leme_input_gesture_forward(server)) {
    wlr_pointer_gestures_v1_send_swipe_begin(server->pointer_gestures,
                                             server->seat, state->begin_msec,
                                             state->fingers);
    wlr_pointer_gestures_v1_send_swipe_update(server->pointer_gestures,
                                              server->seat, event->time_msec,
                                              state->dx, state->dy);
  }
}

void leme_input_gesture_swipe_end(struct leme_server *server,
                                  const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (!leme_input_gesture_owns(server, LEME_BINDING_SWIPE, event)) {
    return;
  }
  leme_session_notify_activity(server);
  switch (state->route) {
  case LEME_GESTURE_ROUTE_IDLE:
    break;
  case LEME_GESTURE_ROUTE_GRAB:
    leme_input_pointer_gesture_grab_end(server, event->cancelled);
    break;
  case LEME_GESTURE_ROUTE_FORWARD:
    wlr_pointer_gestures_v1_send_swipe_end(server->pointer_gestures,
                                           server->seat, event->time_msec,
                                           event->cancelled);
    break;
  case LEME_GESTURE_ROUTE_PENDING:
  case LEME_GESTURE_ROUTE_WORKSPACE:
    if (state->workspace) {
      leme_input_workspace_swipe_end(server, event);
    }
    break;
  case LEME_GESTURE_ROUTE_BINDING:
    if (!event->cancelled) {
      leme_input_gesture_fire(server);
    }
    break;
  case LEME_GESTURE_ROUTE_SCRUB:
    leme_input_workspace_gesture_reset(server);
    leme_input_gesture_scrub_release(server, event);
    break;
  case LEME_GESTURE_ROUTE_ZOOM:
    leme_input_gesture_zoom_end(server, event);
    break;
  }
  server->gesture_route = (struct leme_gesture_state){0};
}

void leme_input_gesture_pinch_begin(struct leme_server *server,
                                    const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  leme_input_gesture_start(server, LEME_BINDING_PINCH, event);
  if (leme_input_gesture_zoom_begin(server, event)) {
    return;
  }
  if (state->bindings &&
      leme_input_gesture_candidate(server, state->source, LEME_BINDING_PINCH,
                                   event->fingers, state->modifiers)) {
    state->route = LEME_GESTURE_ROUTE_PENDING;
    return;
  }
  if (leme_input_gesture_forward(server)) {
    wlr_pointer_gestures_v1_send_pinch_begin(server->pointer_gestures,
                                             server->seat, event->time_msec,
                                             event->fingers);
  }
}

void leme_input_gesture_pinch_update(struct leme_server *server,
                                     const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (!leme_input_gesture_owns(server, LEME_BINDING_PINCH, event)) {
    return;
  }
  leme_session_notify_activity(server);
  state->scale = event->scale;
  if (state->route == LEME_GESTURE_ROUTE_ZOOM) {
    leme_input_gesture_zoom_update(server, event);
    return;
  }
  if (state->route == LEME_GESTURE_ROUTE_FORWARD) {
    wlr_pointer_gestures_v1_send_pinch_update(
        server->pointer_gestures, server->seat, event->time_msec, event->dx,
        event->dy, event->scale, event->rotation);
    return;
  }
  if (state->route == LEME_GESTURE_ROUTE_BINDING) {
    leme_input_gesture_advance(server);
    return;
  }
  if (state->route != LEME_GESTURE_ROUTE_PENDING) {
    return;
  }
  state->dx += event->dx;
  state->dy += event->dy;
  state->rotation += event->rotation;
  const bool scaled = fabs(state->scale - 1.0) >= LEME_GESTURE_PINCH_DECIDE;
  if (!scaled && fabs(state->rotation) < LEME_GESTURE_ROTATE_DECIDE) {
    return;
  }
  const enum leme_gesture_direction direction =
      state->scale < 1.0 ? LEME_GESTURE_IN : LEME_GESTURE_OUT;
  const struct leme_binding *binding =
      scaled ? leme_input_gesture_binding(
                   server, state->source, LEME_BINDING_PINCH, state->fingers,
                   state->modifiers, direction, LEME_EDGE_NONE)
             : NULL;
  const struct leme_binding *against =
      scaled ? leme_input_gesture_binding(
                   server, state->source, LEME_BINDING_PINCH, state->fingers,
                   state->modifiers, leme_input_gesture_opposite(direction),
                   LEME_EDGE_NONE)
             : NULL;
  enum leme_gesture_axis axis = LEME_GESTURE_AXIS_NONE;
  const enum leme_gesture_axis_action action =
      leme_input_gesture_decide(server, binding, against, &axis);

  state->direction = direction;
  state->binding = action == LEME_GESTURE_AXIS_CLOSE     ? against
                   : action == LEME_GESTURE_AXIS_SWALLOW ? NULL
                                                         : binding;
  if (state->binding != NULL || action == LEME_GESTURE_AXIS_SWALLOW) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    leme_input_gesture_advance(server);
    return;
  }
  if (leme_input_gesture_forward(server)) {
    wlr_pointer_gestures_v1_send_pinch_begin(server->pointer_gestures,
                                             server->seat, state->begin_msec,
                                             state->fingers);
    wlr_pointer_gestures_v1_send_pinch_update(
        server->pointer_gestures, server->seat, event->time_msec, state->dx,
        state->dy, state->scale, state->rotation);
  }
}

void leme_input_gesture_pinch_end(struct leme_server *server,
                                  const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (!leme_input_gesture_owns(server, LEME_BINDING_PINCH, event)) {
    return;
  }
  leme_session_notify_activity(server);
  if (state->route == LEME_GESTURE_ROUTE_FORWARD) {
    wlr_pointer_gestures_v1_send_pinch_end(server->pointer_gestures,
                                           server->seat, event->time_msec,
                                           event->cancelled);
  } else if (state->route == LEME_GESTURE_ROUTE_ZOOM) {
    leme_input_gesture_zoom_end(server, event);
  } else if (state->route == LEME_GESTURE_ROUTE_BINDING && !event->cancelled) {
    leme_input_gesture_fire(server);
  }
  server->gesture_route = (struct leme_gesture_state){0};
}

void leme_input_gesture_hold_begin(struct leme_server *server,
                                   const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  leme_input_gesture_start(server, LEME_BINDING_HOLD, event);
  const struct leme_binding *begin =
      state->bindings
          ? leme_input_gesture_binding(server, state->source, LEME_BINDING_HOLD,
                                       event->fingers, state->modifiers,
                                       LEME_GESTURE_BEGIN, LEME_EDGE_NONE)
          : NULL;
  if (begin != NULL) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    leme_input_gesture_run(server, begin);
    return;
  }
  state->binding =
      state->bindings
          ? leme_input_gesture_binding(server, state->source, LEME_BINDING_HOLD,
                                       event->fingers, state->modifiers,
                                       LEME_GESTURE_NONE, LEME_EDGE_NONE)
          : NULL;
  if (state->binding != NULL) {
    state->route = LEME_GESTURE_ROUTE_BINDING;
    return;
  }
  if (leme_input_gesture_forward(server)) {
    wlr_pointer_gestures_v1_send_hold_begin(server->pointer_gestures,
                                            server->seat, event->time_msec,
                                            event->fingers);
  }
}

void leme_input_gesture_hold_end(struct leme_server *server,
                                 const struct leme_gesture_event *event) {
  struct leme_gesture_state *state = &server->gesture_route;

  if (!leme_input_gesture_owns(server, LEME_BINDING_HOLD, event)) {
    return;
  }
  leme_session_notify_activity(server);
  if (state->route == LEME_GESTURE_ROUTE_FORWARD) {
    wlr_pointer_gestures_v1_send_hold_end(server->pointer_gestures,
                                          server->seat, event->time_msec,
                                          event->cancelled);
  } else if (!event->cancelled && state->binding != NULL) {
    leme_input_gesture_run(server, state->binding);
  }
  server->gesture_route = (struct leme_gesture_state){0};
}
