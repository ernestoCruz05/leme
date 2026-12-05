#include "input/ime.h"
#include "input/input.h"
#include "ipc/ipc.h"
#include "input/internal.h"
#include "input/public.h"
#include "public/server.h"

#include "config/config.h"
#include "config/live.h"
#include "core/command.h"
#include "core/server.h"
#include "desktop/desktop.h"
#include "desktop/buttons.h"
#include "desktop/drag.h"
#include "desktop/owner.h"
#include "overview/overview.h"
#include "protocols/input.h"
#include "protocols/session.h"

#include <assert.h>
#include <libinput.h>
#include <linux/input-event-codes.h>
#include <wlr/backend/libinput.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>

struct leme_keyboard {
  struct leme_server *server;
  struct wlr_keyboard *keyboard;
  struct leme_public_id public_id;
  bool public_keymap_configured;
  bool is_virtual;
  bool handled[KEY_MAX + 1];
  bool desktop_handled[KEY_MAX + 1];
  bool state_skipped[KEY_MAX + 1];
  struct wl_listener key;
  struct wl_listener keymap;
  struct wl_listener modifiers;
  struct wl_listener destroy;
  struct wl_list link;
};

static char *leme_input_join_layouts(const struct leme_config *config,
                                     bool variants) {
  char *result;
  char *cursor;
  size_t length = 1;
  size_t index;

  for (index = 0; index < config->keyboard_layout_count; index++) {
    const char *value = variants ? config->keyboard_layouts[index].variant
                                 : config->keyboard_layouts[index].name;
    const size_t value_length = value == NULL ? 0 : strlen(value);

    if (index > 0) {
      if (length == SIZE_MAX) {
        return NULL;
      }
      length++;
    }
    if (value_length > SIZE_MAX - length) {
      return NULL;
    }
    length += value_length;
  }
  result = malloc(length);
  if (result == NULL) {
    return NULL;
  }
  cursor = result;
  for (index = 0; index < config->keyboard_layout_count; index++) {
    const char *value = variants ? config->keyboard_layouts[index].variant
                                 : config->keyboard_layouts[index].name;
    size_t value_length = value == NULL ? 0 : strlen(value);

    if (index > 0) {
      *cursor++ = ',';
    }
    if (value_length > 0) {
      memcpy(cursor, value, value_length);
      cursor += value_length;
    }
  }
  *cursor = '\0';
  return result;
}

static char *leme_input_join_options(const struct leme_config *config) {
  size_t length = 1;
  size_t index;
  char *result;
  char *cursor;

  for (index = 0; index < config->keyboard_option_count; index++) {
    length += strlen(config->keyboard_options[index]) + 1;
  }
  result = malloc(length);
  if (result == NULL) {
    return NULL;
  }
  cursor = result;
  for (index = 0; index < config->keyboard_option_count; index++) {
    const size_t value_length = strlen(config->keyboard_options[index]);

    if (index > 0) {
      *cursor++ = ',';
    }
    memcpy(cursor, config->keyboard_options[index], value_length);
    cursor += value_length;
  }
  *cursor = '\0';
  return result;
}

struct xkb_keymap *leme_input_compile_keymap(const struct leme_config *config) {
  struct xkb_context *context;
  struct xkb_keymap *keymap;
  char *layouts;
  char *variants = NULL;
  char *options = NULL;
  bool have_variant = false;
  size_t index;

  if (config == NULL || config->keyboard_layout_count == 0) {
    return NULL;
  }
  layouts = leme_input_join_layouts(config, false);
  for (index = 0; index < config->keyboard_layout_count; index++) {
    have_variant =
        have_variant || config->keyboard_layouts[index].variant != NULL;
  }
  if (have_variant) {
    variants = leme_input_join_layouts(config, true);
  }
  if (config->keyboard_option_count > 0) {
    options = leme_input_join_options(config);
  }
  if (layouts == NULL || (have_variant && variants == NULL) ||
      (config->keyboard_option_count > 0 && options == NULL)) {
    free(layouts);
    free(variants);
    free(options);
    return NULL;
  }
  context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (context == NULL) {
    free(layouts);
    free(variants);
    free(options);
    return NULL;
  }
  const struct xkb_rule_names names = {
      .layout = layouts,
      .variant = variants,
      .options = options,
  };
  keymap =
      xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
  xkb_context_unref(context);
  free(layouts);
  free(variants);
  free(options);
  if (keymap != NULL &&
      xkb_keymap_num_layouts(keymap) != config->keyboard_layout_count) {
    xkb_keymap_unref(keymap);
    keymap = NULL;
  }
  return keymap;
}

bool leme_input_apply_keymap(struct leme_server *server,
                             struct xkb_keymap *keymap) {
  struct leme_keyboard *keyboard;

  if (server == NULL || keymap == NULL) {
    return false;
  }
  server->keyboard_layout = 0;
  leme_public_server_invalidate(server);
  if (server->cursor == NULL) {
    return true;
  }
  wl_list_for_each(keyboard, &server->keyboards, link) {
    if (keyboard->is_virtual) {
      continue;
    }
    if (!wlr_keyboard_set_keymap(keyboard->keyboard, keymap)) {
      wlr_log(WLR_ERROR, "%s", "leme: failed to apply keyboard keymap");
      return false;
    }
  }
  wl_list_for_each(keyboard, &server->keyboards, link) {
    struct wlr_keyboard_modifiers *modifiers = &keyboard->keyboard->modifiers;

    if (keyboard->is_virtual) {
      continue;
    }
    wlr_keyboard_notify_modifiers(keyboard->keyboard, modifiers->depressed,
                                  modifiers->latched, modifiers->locked,
                                  server->keyboard_layout);
  }
  return true;
}

static void
leme_input_apply_keyboard_layout_group(struct leme_server *server, size_t group,
                                       const struct leme_keyboard *source) {
  struct leme_keyboard *keyboard;
  server->keyboard_layout = (xkb_layout_index_t)group;
  wl_list_for_each(keyboard, &server->keyboards, link) {
    struct wlr_keyboard_modifiers *modifiers = &keyboard->keyboard->modifiers;
    if (keyboard->is_virtual || keyboard == source) {
      continue;
    }
    wlr_keyboard_notify_modifiers(keyboard->keyboard, modifiers->depressed,
                                  modifiers->latched, modifiers->locked,
                                  server->keyboard_layout);
  }
  if (server->config != NULL &&
      server->keyboard_layout < server->config->keyboard_layout_count) {
    wlr_log(WLR_INFO, "leme: keyboard layout=%s",
            server->config->keyboard_layouts[server->keyboard_layout].name);
  }
  leme_public_server_invalidate(server);
  leme_ipc_invalidate(server);
}

static bool format_layout_label(const struct leme_keyboard_layout *layout,
                                char *buffer, size_t capacity) {
  if (layout == NULL || layout->name == NULL) {
    return false;
  }
  if (layout->variant == NULL || layout->variant[0] == '\0') {
    int w = snprintf(buffer, capacity, "%s", layout->name);
    return w > 0 && (size_t)w < capacity;
  }
  int w = snprintf(buffer, capacity, "%s(%s)", layout->name, layout->variant);
  return w > 0 && (size_t)w < capacity;
}

bool leme_input_find_keyboard_layout(const struct leme_server *server,
                                     const char *label, size_t *out_index,
                                     bool *out_ambiguous) {
  if (out_index != NULL) {
    *out_index = 0;
  }
  if (out_ambiguous != NULL) {
    *out_ambiguous = false;
  }
  if (server == NULL || server->config == NULL || label == NULL ||
      server->config->keyboard_layout_count == 0) {
    return false;
  }
  size_t match_count = 0;
  size_t found_idx = 0;
  char buf[256];
  for (size_t i = 0; i < server->config->keyboard_layout_count; i++) {
    if (format_layout_label(&server->config->keyboard_layouts[i], buf,
                            sizeof(buf))) {
      if (strcmp(buf, label) == 0) {
        match_count++;
        found_idx = i;
      }
    }
  }
  if (match_count == 0) {
    return false;
  }
  if (match_count > 1) {
    if (out_ambiguous != NULL) {
      *out_ambiguous = true;
    }
    return false;
  }
  if (out_index != NULL) {
    *out_index = found_idx;
  }
  return true;
}

bool leme_input_select_keyboard_layout(struct leme_server *server,
                                       const char *label) {
  size_t index = 0;
  bool ambiguous = false;
  if (!leme_input_find_keyboard_layout(server, label, &index, &ambiguous)) {
    return false;
  }
  leme_input_apply_keyboard_layout_group(server, index, NULL);
  return true;
}

bool leme_input_cycle_keyboard_layout(struct leme_server *server) {
  if (server == NULL || server->config == NULL ||
      server->config->keyboard_layout_count == 0) {
    wlr_log(WLR_ERROR, "%s", "leme: no keyboard layout is configured");
    return false;
  }
  size_t count = server->config->keyboard_layout_count;
  size_t next_idx = (size_t)((server->keyboard_layout + 1) % count);
  leme_input_apply_keyboard_layout_group(server, next_idx, NULL);
  return true;
}

static void leme_input_binding_repeat_stop(struct leme_server *server) {
  server->binding_repeat = NULL;
  if (server->binding_repeat_timer != NULL) {
    wl_event_source_timer_update(server->binding_repeat_timer, 0);
  }
}

static struct leme_mode *leme_input_find_mode(const struct leme_server *server,
                                              const char *name) {
  for (size_t index = 0; index < server->mode_count; index++) {
    if (strcmp(server->modes[index].name, name) == 0) {
      return &server->modes[index];
    }
  }
  return NULL;
}

bool leme_input_set_mode(struct leme_server *server, const char *name) {
  struct leme_mode *mode;

  if (name == NULL) {
    return false;
  }
  leme_input_binding_repeat_stop(server);
  mode = leme_input_find_mode(server, name);
  if (mode == NULL) {
    return false;
  }
  server->active_mode = mode;
  leme_public_server_invalidate(server);
  leme_ipc_invalidate(server);
  return true;
}

void leme_input_replace_modes(struct leme_server *server,
                              struct leme_mode *modes, size_t mode_count) {
  const char *active_name =
      server->active_mode == NULL ? "common" : server->active_mode->name;

  leme_input_gesture_cancel(server);
  server->modes = modes;
  server->mode_count = mode_count;
  server->active_mode = NULL;
  if (!leme_input_set_mode(server, active_name)) {
    leme_input_set_mode(server, "common");
  }
}

static struct leme_binding *
leme_input_find_binding(const struct leme_mode *mode, uint32_t modifiers,
                        const xkb_keysym_t *syms, int count) {
  size_t binding_index;
  int symbol_index;

  if (mode == NULL) {
    return NULL;
  }
  modifiers &= WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT |
               WLR_MODIFIER_LOGO;
  for (binding_index = 0; binding_index < mode->binding_count;
       binding_index++) {
    struct leme_binding *binding = &mode->bindings[binding_index];
    if (binding->trigger != LEME_BINDING_KEY ||
        binding->modifiers != modifiers) {
      continue;
    }
    for (symbol_index = 0; symbol_index < count; symbol_index++) {
      if (binding->keysym == syms[symbol_index]) {
        return binding;
      }
    }
  }
  return NULL;
}

static void leme_input_handle_keymap(struct wl_listener *listener, void *data) {
  struct leme_keyboard *keyboard = wl_container_of(listener, keyboard, keymap);
  (void)data;
  keyboard->public_keymap_configured = false;
  leme_public_server_invalidate(keyboard->server);
}

static void leme_input_follow_keyboard_layout(struct leme_keyboard *keyboard) {
  struct leme_server *server = keyboard->server;
  xkb_layout_index_t layout;

  if (keyboard->is_virtual || keyboard->keyboard->xkb_state == NULL ||
      server->config == NULL) {
    return;
  }
  layout = xkb_state_serialize_layout(keyboard->keyboard->xkb_state,
                                      XKB_STATE_LAYOUT_LOCKED);
  if (layout == server->keyboard_layout ||
      layout >= server->config->keyboard_layout_count) {
    return;
  }
  leme_input_apply_keyboard_layout_group(server, layout, keyboard);
}

static void leme_input_handle_modifiers(struct wl_listener *listener,
                                        void *data) {
  struct leme_keyboard *keyboard =
      wl_container_of(listener, keyboard, modifiers);

  (void)data;
  leme_session_notify_activity(keyboard->server);
  leme_input_follow_keyboard_layout(keyboard);
  if (!leme_ime_handle_modifiers(keyboard->server, keyboard->keyboard)) {
    wlr_seat_set_keyboard(keyboard->server->seat, keyboard->keyboard);
    wlr_seat_keyboard_notify_modifiers(keyboard->server->seat,
                                       &keyboard->keyboard->modifiers);
  }
  leme_input_pointer_grab_modifiers_changed(keyboard->server);
  leme_desk_buttons_refresh(keyboard->server);
  leme_public_server_invalidate(keyboard->server);
}

static bool leme_input_keysym_locks(xkb_keysym_t keysym) {
  return keysym == XKB_KEY_Caps_Lock || keysym == XKB_KEY_Shift_Lock ||
         keysym == XKB_KEY_Num_Lock;
}

static bool leme_input_binding_reserved(const struct leme_binding *binding) {
  return (leme_command_spec(binding->command.type)->flags &
          LEME_COMMAND_FLAG_RESERVED) != 0;
}

static int leme_input_handle_binding_repeat(void *data) {
  struct leme_server *server = data;
  const struct leme_binding *binding = server->binding_repeat;

  if (binding == NULL) {
    return 0;
  }
  if ((leme_input_protocols_shortcuts_inhibited(server) &&
       !leme_input_binding_reserved(binding)) ||
      !leme_session_command_allowed(server, &binding->command)) {
    leme_input_binding_repeat_stop(server);
    return 0;
  }
  leme_command_execute(server, &binding->command);
  if (server->binding_repeat == binding) {
    wl_event_source_timer_update(server->binding_repeat_timer,
                                 server->binding_repeat_interval);
  }
  return 0;
}

static struct leme_binding *
leme_input_mode_binding(const struct leme_keyboard *keyboard,
                        const struct leme_mode *mode, xkb_keycode_t keycode,
                        xkb_layout_index_t active, uint32_t modifiers,
                        const xkb_keysym_t *syms, int count) {
  struct xkb_keymap *keymap = keyboard->keyboard->keymap;
  struct leme_binding *binding =
      leme_input_find_binding(mode, modifiers, syms, count);
  xkb_layout_index_t layouts;

  if (binding != NULL || mode == NULL || keymap == NULL) {
    return binding;
  }
  layouts = xkb_keymap_num_layouts_for_key(keymap, keycode);
  for (xkb_layout_index_t layout = 0; layout < layouts; layout++) {
    const xkb_keysym_t *other = NULL;
    int other_count;

    if (layout == active) {
      continue;
    }
    other_count =
        xkb_keymap_key_get_syms_by_level(keymap, keycode, layout, 0, &other);
    binding = leme_input_find_binding(mode, modifiers, other, other_count);
    if (binding != NULL) {
      return binding;
    }
  }
  return NULL;
}

static const struct leme_mode *
leme_input_overlay_mode(const struct leme_server *server) {
  return server->overview != NULL ? leme_input_find_mode(server, "overview")
                                  : NULL;
}

static bool leme_input_keysym_modifier(xkb_keysym_t keysym) {
  return (keysym >= XKB_KEY_Shift_L && keysym <= XKB_KEY_Hyper_R) ||
         keysym == XKB_KEY_ISO_Level3_Shift ||
         keysym == XKB_KEY_ISO_Level5_Shift || keysym == XKB_KEY_Mode_switch ||
         keysym == XKB_KEY_Num_Lock;
}

static void leme_input_handle_key(struct wl_listener *listener, void *data) {
  struct leme_keyboard *keyboard = wl_container_of(listener, keyboard, key);
  struct wlr_keyboard_key_event *event = data;
  struct leme_binding *binding = NULL;
  const xkb_keysym_t *syms = NULL;
  xkb_keycode_t keycode;
  xkb_layout_index_t layout;
  uint32_t modifiers;
  int count;
  int index;
  bool handled = false;
  bool inhibited;

  leme_session_notify_activity(keyboard->server);
  leme_input_binding_repeat_stop(keyboard->server);
  if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
      event->keycode < LEME_ARRAY_LENGTH(keyboard->desktop_handled) &&
      keyboard->desktop_handled[event->keycode]) {
    return;
  }
  keycode = event->keycode + 8;
  layout = xkb_state_key_get_layout(keyboard->keyboard->xkb_state, keycode);
  count = layout == XKB_LAYOUT_INVALID
              ? 0
              : xkb_keymap_key_get_syms_by_level(keyboard->keyboard->keymap,
                                                 keycode, layout, 0, &syms);
  modifiers = wlr_keyboard_get_modifiers(keyboard->keyboard);
  inhibited = leme_input_protocols_shortcuts_inhibited(keyboard->server);
  const bool typing = event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
                      (modifiers & (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT |
                                    WLR_MODIFIER_LOGO)) == 0 &&
                      xkb_keysym_to_utf32(xkb_state_key_get_one_sym(
                          keyboard->keyboard->xkb_state, keycode)) != 0;
  if (typing) {
    keyboard->server->typed_msec = event->time_msec;
  }
  if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
    if (leme_desk_drag_active(keyboard->server) &&
        event->keycode < LEME_ARRAY_LENGTH(keyboard->handled) &&
        xkb_state_key_get_one_sym(keyboard->keyboard->xkb_state, keycode) ==
            XKB_KEY_Escape) {
      leme_desk_drag_cancel(keyboard->server);
      keyboard->handled[event->keycode] = true;
      keyboard->desktop_handled[event->keycode] = true;
      return;
    }
    for (index = 0; index < count; index++) {
      if (syms[index] == XKB_KEY_Escape &&
          leme_input_pointer_grab_abort(keyboard->server)) {
        if (event->keycode < LEME_ARRAY_LENGTH(keyboard->handled)) {
          keyboard->handled[event->keycode] = true;
        }
        return;
      }
    }
    if (leme_desk_owner_modal(keyboard->server)) {
      binding = leme_input_mode_binding(
          keyboard, leme_input_overlay_mode(keyboard->server), keycode, layout,
          modifiers, syms, count);
      if (binding == NULL) {
        binding =
            leme_input_mode_binding(keyboard, keyboard->server->active_mode,
                                    keycode, layout, modifiers, syms, count);
      }
      char utf8[128] = {0};
      const int length = xkb_state_key_get_utf8(keyboard->keyboard->xkb_state,
                                                keycode, utf8, sizeof(utf8));
      const size_t used =
          length > 0 && (size_t)length < sizeof(utf8) ? (size_t)length : 0;
      const xkb_keysym_t symbol =
          xkb_state_key_get_one_sym(keyboard->keyboard->xkb_state, keycode);
      const bool reserved =
          inhibited || leme_session_locked(keyboard->server) ||
          event->keycode >= LEME_ARRAY_LENGTH(keyboard->handled) ||
          (binding != NULL && leme_input_binding_reserved(binding));
      if (leme_desk_owner_handle_key(keyboard->server, symbol, modifiers, utf8,
                                     used, reserved)) {
        keyboard->handled[event->keycode] = true;
        keyboard->desktop_handled[event->keycode] = true;
        return;
      }
    }
    bool oneshot = !inhibited && !leme_session_locked(keyboard->server) &&
                   keyboard->server->active_mode != NULL &&
                   keyboard->server->active_mode->oneshot;
    bool escape = false;

    for (index = 0; index < count; index++) {
      escape = escape || syms[index] == XKB_KEY_Escape;
      oneshot = oneshot && !leme_input_keysym_modifier(syms[index]);
    }
    const struct leme_mode *const overlay =
        leme_input_overlay_mode(keyboard->server);
    const struct leme_mode *const active = keyboard->server->active_mode;
    const bool entered = overlay != NULL && active != NULL &&
                         strcmp(active->name, "common") != 0;
    bool left = false;

    binding = leme_input_mode_binding(keyboard, entered ? active : overlay,
                                      keycode, layout, modifiers, syms, count);
    if (binding == NULL) {
      if (escape && !inhibited && !leme_session_locked(keyboard->server) &&
          (active == NULL || active->escape_exits)) {
        leme_input_set_mode(keyboard->server, "common");
        left = entered;
      }
      if (!left) {
        binding = leme_input_mode_binding(
            keyboard, entered ? overlay : keyboard->server->active_mode,
            keycode, layout, modifiers, syms, count);
      }
    }
    if (binding != NULL && inhibited && !leme_input_binding_reserved(binding)) {
      binding = NULL;
    }
    if (binding != NULL &&
        (leme_command_spec(binding->command.type)->flags &
         LEME_COMMAND_FLAG_GRID_ONLY) != 0 &&
        !leme_desk_focused(keyboard->server)) {
      binding = NULL;
    }
    if (binding != NULL &&
        !leme_session_command_allowed(keyboard->server, &binding->command)) {
      binding = NULL;
    }
    if (binding != NULL && binding->command.type == LEME_COMMAND_PASS) {
      if (event->keycode < LEME_ARRAY_LENGTH(keyboard->handled) &&
          leme_input_pass_press(keyboard->server, keyboard->keyboard,
                                binding->command.text, event->time_msec,
                                event->keycode)) {
        keyboard->handled[event->keycode] = true;
        if (oneshot) {
          leme_input_set_mode(keyboard->server, "common");
        }
        return;
      }
      binding = NULL;
    }
    if (binding != NULL) {
      const bool locks = leme_input_keysym_locks(binding->keysym);

      handled = true;
      if (event->keycode < LEME_ARRAY_LENGTH(keyboard->handled)) {
        keyboard->handled[event->keycode] = true;
        keyboard->state_skipped[event->keycode] = locks;
        if (locks) {
          event->update_state = false;
        }
      }
      leme_input_protocols_cancel_constraint(keyboard->server);
      if (binding->repeat && keyboard->keyboard->repeat_info.rate > 0) {
        struct leme_server *server = keyboard->server;
        const int32_t rate = keyboard->keyboard->repeat_info.rate;
        const int32_t delay = keyboard->keyboard->repeat_info.delay;

        if (server->binding_repeat_timer == NULL) {
          server->binding_repeat_timer = wl_event_loop_add_timer(
              wl_display_get_event_loop(server->display),
              leme_input_handle_binding_repeat, server);
        }
        if (server->binding_repeat_timer != NULL) {
          server->binding_repeat = binding;
          server->binding_repeat_interval = rate > 1000 ? 1 : 1000 / rate;
          wl_event_source_timer_update(server->binding_repeat_timer,
                                       delay > 0 ? delay : 1);
        }
      }
      oneshot = oneshot && binding->command.type != LEME_COMMAND_SET_MODE;
      leme_command_execute(keyboard->server, &binding->command);
    }
    if (oneshot && keyboard->server->active_mode != NULL &&
        keyboard->server->active_mode->oneshot) {
      leme_input_set_mode(keyboard->server, "common");
      if (event->keycode < LEME_ARRAY_LENGTH(keyboard->handled)) {
        handled = true;
        keyboard->handled[event->keycode] = true;
      }
    }
    if (!handled && keyboard->server->overview != NULL &&
        event->keycode < LEME_ARRAY_LENGTH(keyboard->handled)) {
      handled = true;
      keyboard->handled[event->keycode] = true;
      if (escape && !left) {
        leme_overview_act(keyboard->server, LEME_OVERVIEW_CANCEL);
      }
    }
    if (!handled && !inhibited &&
        event->keycode < LEME_ARRAY_LENGTH(keyboard->handled)) {
      for (index = 0; index < count; index++) {
        if (leme_desk_handle_key(keyboard->server, syms[index], modifiers)) {
          handled = true;
          keyboard->handled[event->keycode] = true;
          keyboard->desktop_handled[event->keycode] = true;
          break;
        }
      }
    }
  } else if (event->keycode < LEME_ARRAY_LENGTH(keyboard->handled) &&
             keyboard->handled[event->keycode]) {
    keyboard->handled[event->keycode] = false;
    keyboard->desktop_handled[event->keycode] = false;
    leme_input_pass_release(keyboard->server, keyboard->keyboard,
                            event->time_msec, event->keycode);
    if (keyboard->state_skipped[event->keycode]) {
      keyboard->state_skipped[event->keycode] = false;
      event->update_state = false;
    }
    handled = true;
  }
  if (!handled) {
    if (typing && keyboard->server->config != NULL &&
        keyboard->server->config->cursor.hide_when_typing) {
      leme_input_cursor_hide(keyboard->server);
    }
    if (!leme_ime_handle_key(keyboard->server, keyboard->keyboard, event)) {
      wlr_seat_set_keyboard(keyboard->server->seat, keyboard->keyboard);
      wlr_seat_keyboard_notify_key(keyboard->server->seat, event->time_msec,
                                   event->keycode, event->state);
    }
  }
}

static void leme_input_select_keyboard(struct leme_server *server) {
  struct leme_keyboard *keyboard;

  if (wl_list_empty(&server->keyboards)) {
    wlr_seat_set_keyboard(server->seat, NULL);
    return;
  }
  wl_list_for_each(keyboard, &server->keyboards, link) {
    if (!keyboard->is_virtual) {
      wlr_seat_set_keyboard(server->seat, keyboard->keyboard);
      return;
    }
  }
  keyboard = wl_container_of(server->keyboards.next, keyboard, link);
  wlr_seat_set_keyboard(server->seat, keyboard->keyboard);
}

static void leme_input_handle_keyboard_destroy(struct wl_listener *listener,
                                               void *data) {
  struct leme_keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
  struct leme_server *server = keyboard->server;

  (void)data;
  leme_input_binding_repeat_stop(server);
  leme_input_pass_keyboard_destroyed(server, keyboard->keyboard);
  wl_list_remove(&keyboard->keymap.link);
  wl_list_remove(&keyboard->key.link);
  wl_list_remove(&keyboard->modifiers.link);
  wl_list_remove(&keyboard->destroy.link);
  wl_list_remove(&keyboard->link);
  if (server->config_store != NULL) {
    struct leme_control_target target = {
        .kind = LEME_PUBLIC_INPUT,
        .id = keyboard->public_id,
    };
    leme_config_store_drop_target(server->config_store, &target);
  }
  free(keyboard);
  leme_input_select_keyboard(server);
  leme_input_update_capabilities(server);
  leme_public_server_invalidate(server);
}

static void leme_input_set_repeat(const struct leme_server *server,
                                  struct wlr_keyboard *keyboard) {
  const struct leme_config *config = server->config;

  wlr_keyboard_set_repeat_info(
      keyboard,
      config == NULL ? LEME_KEYBOARD_REPEAT_RATE_DEFAULT
                     : config->keyboard_repeat_rate,
      config == NULL ? LEME_KEYBOARD_REPEAT_DELAY_DEFAULT
                     : config->keyboard_repeat_delay);
}

static void leme_input_keyboard_attach(struct leme_server *server,
                                       struct wlr_keyboard *wlr_keyboard,
                                       bool is_virtual) {
  struct leme_keyboard *keyboard = calloc(1, sizeof(*keyboard));

  if (keyboard == NULL) {
    return;
  }
  keyboard->server = server;
  keyboard->keyboard = wlr_keyboard;
  keyboard->is_virtual = is_virtual;
  leme_input_set_repeat(server, wlr_keyboard);
  if (!is_virtual) {
    struct xkb_keymap *keymap = leme_input_compile_keymap(server->config);

    if (keymap == NULL || !wlr_keyboard_set_keymap(wlr_keyboard, keymap)) {
      wlr_log(WLR_ERROR, "%s", "leme: failed to configure keyboard");
      xkb_keymap_unref(keymap);
      free(keyboard);
      return;
    }
    xkb_keymap_unref(keymap);
    keyboard->public_keymap_configured = true;
  }
  if (leme_public_model_available(server->public_model) &&
      leme_public_model_issue_id(server->public_model, &keyboard->public_id) !=
          LEME_PUBLIC_OK) {
    leme_public_model_disable(server->public_model);
  }
  keyboard->key.notify = leme_input_handle_key;
  wl_signal_add(&keyboard->keyboard->events.key, &keyboard->key);
  keyboard->keymap.notify = leme_input_handle_keymap;
  wl_signal_add(&keyboard->keyboard->events.keymap, &keyboard->keymap);
  keyboard->modifiers.notify = leme_input_handle_modifiers;
  wl_signal_add(&keyboard->keyboard->events.modifiers, &keyboard->modifiers);
  keyboard->destroy.notify = leme_input_handle_keyboard_destroy;
  wl_signal_add(&wlr_keyboard->base.events.destroy, &keyboard->destroy);
  wl_list_insert(&server->keyboards, &keyboard->link);
  if (!is_virtual) {
    wlr_keyboard_notify_modifiers(
        keyboard->keyboard, keyboard->keyboard->modifiers.depressed,
        keyboard->keyboard->modifiers.latched,
        keyboard->keyboard->modifiers.locked, server->keyboard_layout);
    wlr_seat_set_keyboard(server->seat, keyboard->keyboard);
  }
  leme_public_server_invalidate(server);
}

void leme_input_apply_keyboard_repeat(struct leme_server *server) {
  struct leme_keyboard *keyboard;

  if (server->keyboards.next == NULL) {
    return;
  }
  wl_list_for_each(keyboard, &server->keyboards, link) {
    leme_input_set_repeat(server, keyboard->keyboard);
  }
}

void leme_input_keyboard_enter(struct leme_server *server,
                               struct wlr_surface *surface) {
  leme_desk_unfocus(server);
  struct wlr_keyboard *wlr_keyboard = wlr_seat_get_keyboard(server->seat);
  const struct leme_keyboard *source = NULL;
  const struct leme_keyboard *keyboard;
  uint32_t keycodes[WLR_KEYBOARD_KEYS_CAP];
  size_t count = 0;

  if (wlr_keyboard == NULL) {
    wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, NULL);
    return;
  }
  wl_list_for_each(keyboard, &server->keyboards, link) {
    if (keyboard->keyboard == wlr_keyboard) {
      source = keyboard;
    }
  }
  assert(source != NULL);
  for (size_t index = 0; index < wlr_keyboard->num_keycodes; index++) {
    const uint32_t keycode = wlr_keyboard->keycodes[index];

    if (keycode >= LEME_ARRAY_LENGTH(source->handled) ||
        !source->handled[keycode]) {
      keycodes[count++] = keycode;
    }
  }
  wlr_seat_keyboard_notify_enter(server->seat, surface, keycodes, count,
                                 &wlr_keyboard->modifiers);
}

void leme_input_keyboard_add(struct leme_server *server,
                             struct wlr_input_device *device) {
  leme_input_keyboard_attach(server, wlr_keyboard_from_input_device(device),
                             false);
}

void leme_input_virtual_keyboard_add(struct leme_server *server,
                                     struct wlr_keyboard *keyboard) {
  leme_input_keyboard_attach(server, keyboard, true);
}

void leme_input_public_keymap_committed(struct leme_server *server) {
  if (server == NULL || server->keyboards.next == NULL)
    return;
  struct leme_keyboard *keyboard = NULL;
  wl_list_for_each(keyboard, &server->keyboards, link)
      keyboard->public_keymap_configured = !keyboard->is_virtual;
  leme_public_server_invalidate(server);
}

enum leme_public_status
leme_input_public_keyboards(const struct leme_server *server,
                            leme_public_input_visitor visit, void *context) {
  if (server == NULL || visit == NULL || server->keyboards.next == NULL)
    return LEME_PUBLIC_INVALID;
  if (leme_session_locked(server))
    return LEME_PUBLIC_LOCKED;
  if (!leme_public_model_available(server->public_model))
    return LEME_PUBLIC_UNAVAILABLE;
  const struct leme_keyboard *keyboard = NULL;
  wl_list_for_each(keyboard, &server->keyboards, link) {
    struct wlr_input_device *base = &keyboard->keyboard->base;
    struct leme_public_input_info info = {
        .id = keyboard->public_id,
        .name = base->name,
        .seat = server->seat == NULL ? NULL : server->seat->name,
        .keyboard = true,
        .libinput = wlr_input_device_is_libinput(base)};
    if (info.libinput) {
      struct libinput_device *device = wlr_libinput_get_device_handle(base);
      if (device != NULL) {
        info.has_ids = true;
        info.vendor = libinput_device_get_id_vendor(device);
        info.product = libinput_device_get_id_product(device);
      }
    }
    if (keyboard->public_keymap_configured &&
        keyboard->keyboard->xkb_state != NULL &&
        keyboard->keyboard->keymap != NULL && server->config != NULL &&
        server->config->keyboard_layouts != NULL) {
      const xkb_layout_index_t group = xkb_state_serialize_layout(
          keyboard->keyboard->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
      if (group != XKB_LAYOUT_INVALID &&
          group < xkb_keymap_num_layouts(keyboard->keyboard->keymap) &&
          group < server->config->keyboard_layout_count) {
        info.keyboard_active = server->config->keyboard_layouts[group].name;
        info.keyboard_variant = server->config->keyboard_layouts[group].variant;
      }
    }
    const enum leme_public_status status = visit(context, &info);
    if (status != LEME_PUBLIC_OK)
      return status;
  }
  return LEME_PUBLIC_OK;
}

void leme_input_keyboards_finish(struct leme_server *server) {
  leme_public_server_invalidate(server);
  struct leme_keyboard *keyboard;
  struct leme_keyboard *temporary;

  wl_list_for_each_safe(keyboard, temporary, &server->keyboards, link) {
    wl_list_remove(&keyboard->keymap.link);
    wl_list_remove(&keyboard->key.link);
    wl_list_remove(&keyboard->modifiers.link);
    wl_list_remove(&keyboard->destroy.link);
    wl_list_remove(&keyboard->link);
    free(keyboard);
  }
}

bool leme_input_keyboard_resolve_id(const struct leme_server *server,
                                    struct leme_public_id id,
                                    struct leme_input_target_info *info) {
  if (server == NULL || info == NULL || server->keyboards.next == NULL) {
    return false;
  }
  const struct leme_keyboard *keyboard = NULL;
  wl_list_for_each(keyboard, &server->keyboards, link) {
    if (keyboard->public_id.serial == id.serial) {
      info->exists = true;
      info->is_keyboard = true;
      info->is_libinput =
          wlr_input_device_is_libinput(&keyboard->keyboard->base);
      return true;
    }
  }
  return false;
}
