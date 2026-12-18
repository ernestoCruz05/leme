#include "core/command.h"
#include "core/server.h"
#include "input/input.h"
#include "input/internal.h"
#include "input/pointer_internal.h"
#include "protocols/input.h"
#include "protocols/session.h"
#include "render/render.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>

static bool leme_input_button_ordered(uint32_t button) {
  return button == BTN_LEFT || button == BTN_RIGHT;
}

void leme_input_button_pair(uint32_t *held, uint32_t *button) {
  if (*held > *button && !leme_input_button_ordered(*held) &&
      !leme_input_button_ordered(*button)) {
    const uint32_t swap = *held;

    *held = *button;
    *button = swap;
  }
}

bool leme_input_button_held_back(const struct leme_binding *binding,
                                 uint32_t button) {
  if (binding->held == 0) {
    return binding->button == button && binding->direction != LEME_GESTURE_NONE;
  }
  return binding->held == button ||
         (binding->button == button && !leme_input_button_ordered(button) &&
          !leme_input_button_ordered(binding->held));
}

static bool leme_input_mouse_off(const struct leme_server *server,
                                 uint32_t modifiers) {
  return modifiers == 0 && leme_input_protocols_constraint_active(server);
}

const struct leme_binding *
leme_input_mouse_binding(const struct leme_server *server,
                         enum leme_binding_trigger trigger, uint32_t button,
                         uint32_t held, uint32_t modifiers,
                         enum leme_gesture_direction direction) {
  const struct leme_mode *mode = server->active_mode;

  if (leme_input_mouse_off(server, modifiers)) {
    return NULL;
  }
  if (trigger == LEME_BINDING_BUTTON) {
    leme_input_button_pair(&held, &button);
  }
  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    const struct leme_binding *binding = &mode->bindings[i];

    if (binding->trigger == trigger && binding->button == button &&
        binding->held == held && binding->modifiers == modifiers &&
        binding->direction == direction) {
      return binding;
    }
  }
  return NULL;
}

bool leme_input_mouse_tag_drag(const struct leme_server *server,
                               uint32_t button, uint32_t held,
                               uint32_t modifiers) {
  return held == 0 && modifiers == 0 &&
         button == server->config->gestures.workspace_switch.button &&
         !leme_input_mouse_off(server, modifiers);
}

bool leme_input_mouse_drags(const struct leme_server *server, uint32_t button,
                            uint32_t held, uint32_t modifiers) {
  static const enum leme_gesture_direction directions[] = {
      LEME_GESTURE_UP, LEME_GESTURE_DOWN, LEME_GESTURE_LEFT,
      LEME_GESTURE_RIGHT};

  for (size_t i = 0; i < sizeof(directions) / sizeof(*directions); i++) {
    if (leme_input_mouse_binding(server, LEME_BINDING_BUTTON, button, held,
                                 modifiers, directions[i]) != NULL) {
      return true;
    }
  }
  return leme_input_mouse_tag_drag(server, button, held, modifiers);
}

static bool leme_input_mouse_held_back(const struct leme_server *server,
                                       uint32_t button, uint32_t modifiers) {
  const struct leme_mode *mode = server->active_mode;

  if (leme_input_mouse_off(server, modifiers)) {
    return false;
  }
  for (size_t i = 0; mode != NULL && i < mode->binding_count; i++) {
    if (mode->bindings[i].modifiers == modifiers &&
        leme_input_button_held_back(&mode->bindings[i], button)) {
      return true;
    }
  }
  return leme_input_mouse_tag_drag(server, button, 0, modifiers);
}

const struct leme_binding *
leme_input_mouse_click_binding(const struct leme_server *server,
                               uint32_t button) {
  const struct leme_mouse_bind_state *state = &server->mouse_bind;
  const struct leme_binding *pair =
      state->first == 0
          ? NULL
          : leme_input_mouse_binding(server, LEME_BINDING_BUTTON, button,
                                     state->first, state->modifiers,
                                     LEME_GESTURE_NONE);

  return pair != NULL
             ? pair
             : leme_input_mouse_binding(server, LEME_BINDING_BUTTON, button, 0,
                                        leme_input_modifiers(server),
                                        LEME_GESTURE_NONE);
}

bool leme_input_mouse_grabs(const struct leme_binding *binding) {
  return binding != NULL &&
         (binding->command.type == LEME_COMMAND_GESTURE_MOVE ||
          binding->command.type == LEME_COMMAND_GESTURE_RESIZE);
}

static void leme_input_mouse_click(struct leme_server *server,
                                   uint32_t time_msec,
                                   const struct leme_binding *binding) {
  struct leme_render_hit hit;

  leme_input_process_motion(server, time_msec, &hit, true);
  if (hit.view == NULL && hit.container == NULL &&
      (leme_command_spec(binding->command.type)->flags &
       LEME_COMMAND_FLAG_NEEDS_VIEW) != 0) {
    return;
  }
  leme_input_focus_hit(server, &hit);
  leme_input_protocols_cancel_constraint(server);
  leme_input_gesture_run(server, binding);
}

static uint32_t leme_input_mouse_bit(uint32_t button) {
  return button >= BTN_MOUSE && button < BTN_JOYSTICK
             ? 1u << (button - BTN_MOUSE)
             : 0;
}

static bool leme_input_mouse_press(struct leme_server *server,
                                   const struct wlr_pointer_button_event *event,
                                   uint32_t bit) {
  struct leme_mouse_bind_state *state = &server->mouse_bind;
  const uint32_t button = event->button;
  const uint32_t modifiers = leme_input_modifiers(server);

  state->swallow &= ~bit;
  if (leme_session_locked(server) ||
      leme_input_protocols_shortcuts_inhibited(server) ||
      leme_input_pointer_grab_active(server) || server->seat->drag != NULL ||
      (server->desk_owner.owner != NULL && server->overview == NULL)) {
    return false;
  }
  if (state->second != 0 || state->dragging) {
    state->swallow |= bit;
    return true;
  }
  if (state->first != 0 && !state->used &&
      leme_input_mouse_drags(server, button, state->first, state->modifiers)) {
    state->second = button;
    state->drags = true;
    state->dx = 0.0;
    state->dy = 0.0;
    return true;
  }
  const struct leme_binding *click =
      leme_input_mouse_click_binding(server, button);
  if (leme_input_mouse_grabs(click)) {
    state->used = true;
    return false;
  }
  const bool held_back = leme_input_mouse_held_back(server, button, modifiers);
  if (held_back && state->first == 0) {
    *state = (struct leme_mouse_bind_state){
        .first = button,
        .modifiers = modifiers,
        .swallow = state->swallow,
        .drags = leme_input_mouse_drags(server, button, 0, modifiers),
    };
    return true;
  }
  if (click == NULL && !held_back) {
    return false;
  }
  state->swallow |= bit;
  if (click != NULL) {
    state->used = true;
    leme_input_mouse_click(server, event->time_msec, click);
  }
  return true;
}

static bool
leme_input_mouse_release(struct leme_server *server,
                         const struct wlr_pointer_button_event *event,
                         uint32_t bit) {
  const struct leme_mouse_bind_state state = server->mouse_bind;
  const uint32_t button = state.second != 0 ? state.second : state.first;
  const uint32_t held = state.second != 0 ? state.first : 0;

  if ((state.swallow & bit) != 0) {
    server->mouse_bind.swallow &= ~bit;
    return true;
  }
  if (event->button != state.first && event->button != state.second) {
    return false;
  }
  server->mouse_bind = (struct leme_mouse_bind_state){
      .swallow = state.swallow,
      .used = true,
  };
  if (event->button == state.first) {
    server->mouse_bind.swallow |= leme_input_mouse_bit(state.second);
  } else {
    server->mouse_bind.first = state.first;
    server->mouse_bind.modifiers = state.modifiers;
  }
  if (state.dragging) {
    leme_input_gesture_swipe_end(server, &(struct leme_gesture_event){
                                             .time_msec = event->time_msec,
                                             .button = button,
                                             .held = held,
                                         });
    return true;
  }
  if (state.used) {
    return true;
  }
  const struct leme_binding *click =
      leme_input_mouse_binding(server, LEME_BINDING_BUTTON, button, held,
                               state.modifiers, LEME_GESTURE_NONE);
  if (click != NULL) {
    leme_input_mouse_click(server, event->time_msec, click);
  } else if (held == 0) {
    (void)leme_input_pointer_button(server, event->time_msec, event->button,
                                    WL_POINTER_BUTTON_STATE_PRESSED);
    wlr_seat_pointer_notify_frame(server->seat);
    (void)leme_input_pointer_button(server, event->time_msec, event->button,
                                    WL_POINTER_BUTTON_STATE_RELEASED);
  }
  return true;
}

bool leme_input_mouse_bind_button(
    struct leme_server *server, const struct wlr_pointer_button_event *event) {
  const uint32_t bit = leme_input_mouse_bit(event->button);

  if (bit == 0) {
    return false;
  }
  return event->state == WL_POINTER_BUTTON_STATE_PRESSED
             ? leme_input_mouse_press(server, event, bit)
             : leme_input_mouse_release(server, event, bit);
}

bool leme_input_mouse_bind_motion(
    struct leme_server *server, const struct wlr_pointer_motion_event *event) {
  struct leme_mouse_bind_state *state = &server->mouse_bind;

  if (!state->drags || state->used) {
    return false;
  }
  struct leme_gesture_event swipe = {
      .time_msec = event->time_msec,
      .button = state->second != 0 ? state->second : state->first,
      .held = state->second != 0 ? state->first : 0,
      .dx = event->delta_x,
      .dy = event->delta_y,
  };
  if (!state->dragging) {
    struct leme_gesture_event before = swipe;

    before.dx = state->dx;
    before.dy = state->dy;
    state->dx += event->delta_x;
    state->dy += event->delta_y;
    if (hypot(state->dx, state->dy) < LEME_GESTURE_DECIDE_DISTANCE) {
      return true;
    }
    state->dragging = true;
    leme_input_gesture_swipe_begin(server, &swipe);
    leme_input_gesture_swipe_update(server, &before);
  }
  leme_input_gesture_swipe_update(server, &swipe);
  return true;
}
