#ifndef LEME_INPUT_H
#define LEME_INPUT_H

#include "core/command.h"
#include "input/edge_tracker.h"

#include <stddef.h>
#include <stdint.h>
#include <xkbcommon/xkbcommon.h>

enum leme_binding_trigger {
  LEME_BINDING_KEY,
  LEME_BINDING_SWIPE,
  LEME_BINDING_PINCH,
  LEME_BINDING_HOLD,
  LEME_BINDING_EDGE,
  LEME_BINDING_SWITCH,
  LEME_BINDING_SCROLL,
  LEME_BINDING_SCREEN,
  LEME_BINDING_BUTTON,
};

enum leme_binding_source {
  LEME_SOURCE_ANY,
  LEME_SOURCE_PAD,
  LEME_SOURCE_TOUCH,
  LEME_SOURCE_MOUSE,
};

enum leme_switch_kind {
  LEME_SWITCH_NONE,
  LEME_SWITCH_LID,
  LEME_SWITCH_TABLET,
};

enum leme_gesture_direction {
  LEME_GESTURE_NONE,
  LEME_GESTURE_UP,
  LEME_GESTURE_DOWN,
  LEME_GESTURE_LEFT,
  LEME_GESTURE_RIGHT,
  LEME_GESTURE_IN,
  LEME_GESTURE_OUT,
  LEME_GESTURE_BEGIN,
};

struct leme_binding {
  uint32_t modifiers;
  xkb_keysym_t keysym;
  enum leme_binding_trigger trigger;
  uint32_t fingers;
  enum leme_gesture_direction direction;
  enum leme_edge_side edge;
  enum leme_edge_half half;
  enum leme_binding_source source;
  enum leme_switch_kind switch_kind;
  bool switch_on;
  uint32_t button;
  uint32_t held;
  struct leme_command command;
  char *title;
  int lineno;
  bool repeat;
};

struct leme_mode {
  char *name;
  struct leme_binding *bindings;
  size_t binding_count;
  bool escape_exits;
  bool oneshot;
};

struct leme_config;
struct leme_server;
struct leme_tags;
struct leme_view;
struct leme_container;
struct wlr_surface;

struct xkb_keymap *leme_input_compile_keymap(const struct leme_config *config);
bool leme_input_apply_keymap(struct leme_server *server,
                             struct xkb_keymap *keymap);
bool leme_input_cycle_keyboard_layout(struct leme_server *server);
bool leme_input_select_keyboard_layout(struct leme_server *server,
                                       const char *label);
void leme_input_apply_touch_config(struct leme_server *server);
void leme_input_apply_pointer_config(struct leme_server *server,
                                     const struct leme_config *config);
void leme_input_init(struct leme_server *server);
void leme_input_finish(struct leme_server *server);
void leme_input_switches_sync(struct leme_server *server);
void leme_input_replace_modes(struct leme_server *server,
                              struct leme_mode *modes, size_t mode_count);
bool leme_input_set_mode(struct leme_server *server, const char *name);
void leme_input_keyboard_enter(struct leme_server *server,
                               struct wlr_surface *surface);
void leme_input_apply_keyboard_repeat(struct leme_server *server);
void leme_input_refresh_pointer_focus(struct leme_server *server,
                                      uint32_t time_msec);
bool leme_input_idle(const struct leme_server *server);
bool leme_input_interacting(const struct leme_server *server);
uint32_t leme_input_modifiers(const struct leme_server *server);
void leme_input_button_pair(uint32_t *held, uint32_t *button);
bool leme_input_button_held_back(const struct leme_binding *binding,
                                 uint32_t button);
void leme_input_pointer_rebase(struct leme_server *server);
void leme_input_pointer_notify_warp(struct leme_server *server,
                                    uint32_t time_msec);
bool leme_input_pointer_grab_active(const struct leme_server *server);
bool leme_input_pointer_grabbing(const struct leme_server *server,
                                 const struct leme_view *view);
bool leme_input_pointer_grab_moves_container(
    const struct leme_container *container);
bool leme_input_pointer_grab_start_container(struct leme_container *container,
                                             uint32_t button);
bool leme_input_pointer_grab_start_decoration(struct leme_view *view,
                                              uint32_t button);
bool leme_input_pointer_grab_start_xdg(struct leme_view *view, bool resize,
                                       uint32_t serial, uint32_t wlr_edges);
bool leme_input_pointer_grab_start_container_surface(
    struct leme_container *container, struct wlr_surface *origin, bool resize,
    uint32_t serial, uint32_t wlr_edges);
bool leme_input_pointer_grab_start_surface(struct leme_view *view,
                                           struct wlr_surface *origin,
                                           bool resize, uint32_t serial,
                                           uint32_t wlr_edges);
bool leme_input_pointer_grab_start_xwayland(struct leme_view *view, bool resize,
                                            uint32_t wlr_edges);
void leme_input_pointer_grab_cancel(struct leme_server *server);
void leme_input_pointer_grab_modifiers_changed(struct leme_server *server);
bool leme_input_pointer_grab_abort(struct leme_server *server);
void leme_input_pointer_grab_cancel_tiled(struct leme_server *server);
void leme_input_pointer_grab_cancel_tiled_on(struct leme_server *server,
                                             const struct leme_tags *tags,
                                             uint16_t tag_id);
void leme_input_pointer_grab_cancel_view(struct leme_view *view);
void leme_input_pointer_grab_finish(struct leme_server *server);
void leme_input_workspace_gesture_reset(struct leme_server *server);
void leme_input_workspace_gesture_cancel(struct leme_server *server);
void leme_input_gesture_cancel(struct leme_server *server);

#endif
