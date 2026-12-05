#include "input/ime.h"

#include "core/server.h"
#include "output/output.h"
#include "protocols/session.h"
#include "shell/layer.h"
#include "shell/view.h"

#include <stdlib.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#define LEME_IME_KEYS 768

struct leme_ime_text {
  struct leme_ime *ime;
  struct wlr_text_input_v3 *input;
  bool enabled;
  bool placed;
  struct wl_list link;
  struct wl_listener enable;
  struct wl_listener commit;
  struct wl_listener disable;
  struct wl_listener destroy;
};

struct leme_ime_popup {
  struct leme_ime *ime;
  struct wlr_input_popup_surface_v2 *popup;
  struct wlr_scene_tree *tree;
  struct wl_list link;
  struct wl_listener commit;
  struct wl_listener destroy;
};

struct leme_ime {
  struct leme_server *server;
  struct wlr_text_input_manager_v3 *text_manager;
  struct wlr_input_method_manager_v2 *method_manager;
  struct wlr_input_method_v2 *method;
  struct wlr_surface *focus;
  struct wl_list texts;
  struct wl_list popups;
  struct wl_listener new_text;
  struct wl_listener new_method;
  struct wl_listener focus_change;
  struct wl_listener method_commit;
  struct wl_listener method_destroy;
  struct wl_listener method_grab;
  struct wl_listener method_popup;
  struct wl_listener grab_destroy;
  bool grabbed;
  bool passed[LEME_IME_KEYS];
};

static struct leme_ime_text *leme_ime_active(const struct leme_ime *ime) {
  struct leme_ime_text *text = NULL;

  wl_list_for_each(text, &ime->texts, link) {
    if (text->enabled && text->input->focused_surface != NULL) {
      return text;
    }
  }
  return NULL;
}

static bool leme_ime_origin(const struct leme_ime *ime, int *x, int *y) {
  const struct leme_view *view =
      leme_view_from_surface(ime->server, ime->focus);

  if (view != NULL) {
    if (view->scene_tree == NULL ||
        !wlr_scene_node_coords(&view->scene_tree->node, x, y)) {
      return false;
    }
    if (view->xdg_toplevel != NULL) {
      *x -= view->xdg_toplevel->base->geometry.x;
      *y -= view->xdg_toplevel->base->geometry.y;
    }
    return true;
  }
  const struct wlr_layer_surface_v1 *surface =
      ime->focus == NULL
          ? NULL
          : wlr_layer_surface_v1_try_from_wlr_surface(ime->focus);
  const struct leme_layer_surface *layer =
      surface == NULL ? NULL : surface->data;

  return layer != NULL && layer->scene_layer_surface != NULL &&
         wlr_scene_node_coords(&layer->scene_layer_surface->tree->node, x, y);
}

static void leme_ime_popup_place(struct leme_ime_popup *popup) {
  const struct leme_ime *ime = popup->ime;
  const struct leme_ime_text *text = leme_ime_active(ime);
  const struct wlr_surface *surface = popup->popup->surface;
  int x = 0;
  int y = 0;
  const bool shown =
      text != NULL && surface->mapped && leme_ime_origin(ime, &x, &y);

  wlr_scene_node_set_enabled(&popup->tree->node, shown);
  if (!shown) {
    return;
  }
  const struct wlr_box cursor = text->placed
                                    ? text->input->current.cursor_rectangle
                                    : (struct wlr_box){0};
  const int anchor_x = x + cursor.x;
  const int anchor_y = y + cursor.y;
  const struct leme_output *output =
      leme_output_at(ime->server, anchor_x, anchor_y);
  int left = anchor_x;
  int top = anchor_y + cursor.height;

  if (output != NULL) {
    const struct leme_box area = leme_output_full_box(output);

    if (top + surface->current.height > area.y + area.height) {
      top = anchor_y - surface->current.height;
    }
    if (left + surface->current.width > area.x + area.width) {
      left = area.x + area.width - surface->current.width;
    }
    if (left < area.x) {
      left = area.x;
    }
  }
  wlr_scene_node_set_position(&popup->tree->node, left, top);
  wlr_scene_node_raise_to_top(&popup->tree->node);
  wlr_input_popup_surface_v2_send_text_input_rectangle(
      popup->popup, &(struct wlr_box){anchor_x - left, anchor_y - top,
                                      cursor.width, cursor.height});
}

static void leme_ime_popups_place(const struct leme_ime *ime) {
  struct leme_ime_popup *popup = NULL;

  wl_list_for_each(popup, &ime->popups, link) { leme_ime_popup_place(popup); }
}

static void leme_ime_send_state(const struct leme_ime *ime,
                                const struct wlr_text_input_v3 *input) {
  const struct wlr_text_input_v3_state *state = &input->current;

  if (ime->method == NULL) {
    return;
  }
  if ((input->active_features & WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT) !=
      0) {
    wlr_input_method_v2_send_surrounding_text(
        ime->method,
        state->surrounding.text == NULL ? "" : state->surrounding.text,
        state->surrounding.cursor, state->surrounding.anchor);
  }
  wlr_input_method_v2_send_text_change_cause(ime->method,
                                             state->text_change_cause);
  if ((input->active_features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE) != 0) {
    wlr_input_method_v2_send_content_type(ime->method, state->content_type.hint,
                                          state->content_type.purpose);
  }
  wlr_input_method_v2_send_done(ime->method);
}

static void leme_ime_deactivate(const struct leme_ime *ime) {
  if (ime->method == NULL || !ime->method->active) {
    return;
  }
  wlr_input_method_v2_send_deactivate(ime->method);
  wlr_input_method_v2_send_done(ime->method);
}

static void leme_ime_text_stop(struct leme_ime_text *text) {
  if (!text->enabled) {
    return;
  }
  text->enabled = false;
  text->placed = false;
  if (text->input->focused_surface != NULL) {
    leme_ime_deactivate(text->ime);
  }
  leme_ime_popups_place(text->ime);
}

static void leme_ime_text_leave(struct leme_ime_text *text) {
  if (text->input->focused_surface == NULL) {
    return;
  }
  leme_ime_text_stop(text);
  wlr_text_input_v3_send_leave(text->input);
}

static void leme_ime_enter(struct leme_ime *ime) {
  struct leme_ime_text *text = NULL;

  if (ime->method == NULL || ime->focus == NULL ||
      leme_session_locked(ime->server)) {
    return;
  }
  wl_list_for_each(text, &ime->texts, link) {
    if (text->input->focused_surface == NULL &&
        wl_resource_get_client(text->input->resource) ==
            wl_resource_get_client(ime->focus->resource)) {
      wlr_text_input_v3_send_enter(text->input, ime->focus);
    }
  }
}

static void leme_ime_text_update(struct leme_ime_text *text) {
  const struct leme_ime *ime = text->ime;

  if (!text->input->current_enabled || text->input->focused_surface == NULL) {
    return;
  }
  if (!text->enabled) {
    text->enabled = true;
    if (ime->method != NULL) {
      wlr_input_method_v2_send_activate(ime->method);
    }
  }
  if ((text->input->current.features &
       WLR_TEXT_INPUT_V3_FEATURE_CURSOR_RECTANGLE) != 0) {
    text->placed = true;
  }
  leme_ime_send_state(ime, text->input);
  leme_ime_popups_place(ime);
}

static void leme_ime_text_handle_enable(struct wl_listener *listener,
                                        void *data) {
  struct leme_ime_text *text = wl_container_of(listener, text, enable);

  (void)data;
  leme_ime_text_update(text);
}

static void leme_ime_text_handle_commit(struct wl_listener *listener,
                                        void *data) {
  struct leme_ime_text *text = wl_container_of(listener, text, commit);

  (void)data;
  leme_ime_text_update(text);
}

static void leme_ime_text_handle_disable(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime_text *text = wl_container_of(listener, text, disable);

  (void)data;
  leme_ime_text_stop(text);
}

static void leme_ime_text_free(struct leme_ime_text *text) {
  wl_list_remove(&text->enable.link);
  wl_list_remove(&text->commit.link);
  wl_list_remove(&text->disable.link);
  wl_list_remove(&text->destroy.link);
  wl_list_remove(&text->link);
  free(text);
}

static void leme_ime_text_handle_destroy(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime_text *text = wl_container_of(listener, text, destroy);

  (void)data;
  leme_ime_text_stop(text);
  leme_ime_text_free(text);
}

static void leme_ime_handle_new_text(struct wl_listener *listener, void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, new_text);
  struct wlr_text_input_v3 *input = data;
  struct leme_ime_text *text = calloc(1, sizeof(*text));

  if (text == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to track a text input");
    return;
  }
  text->ime = ime;
  text->input = input;
  text->enable.notify = leme_ime_text_handle_enable;
  text->commit.notify = leme_ime_text_handle_commit;
  text->disable.notify = leme_ime_text_handle_disable;
  text->destroy.notify = leme_ime_text_handle_destroy;
  wl_signal_add(&input->events.enable, &text->enable);
  wl_signal_add(&input->events.commit, &text->commit);
  wl_signal_add(&input->events.disable, &text->disable);
  wl_signal_add(&input->events.destroy, &text->destroy);
  wl_list_insert(&ime->texts, &text->link);
  leme_ime_enter(ime);
}

static void leme_ime_handle_method_commit(struct wl_listener *listener,
                                          void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, method_commit);
  const struct leme_ime_text *text = leme_ime_active(ime);
  const struct wlr_input_method_v2_state *state = &ime->method->current;

  (void)data;
  if (text == NULL) {
    return;
  }
  if (state->preedit.text != NULL) {
    wlr_text_input_v3_send_preedit_string(text->input, state->preedit.text,
                                          state->preedit.cursor_begin,
                                          state->preedit.cursor_end);
  }
  if (state->commit_text != NULL) {
    wlr_text_input_v3_send_commit_string(text->input, state->commit_text);
  }
  if (state->delete.before_length != 0 || state->delete.after_length != 0) {
    wlr_text_input_v3_send_delete_surrounding_text(
        text->input, state->delete.before_length, state->delete.after_length);
  }
  wlr_text_input_v3_send_done(text->input);
}

static void leme_ime_popup_free(struct leme_ime_popup *popup) {
  wl_list_remove(&popup->commit.link);
  wl_list_remove(&popup->destroy.link);
  wl_list_remove(&popup->link);
  wlr_scene_node_destroy(&popup->tree->node);
  free(popup);
}

static void leme_ime_popup_handle_commit(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime_popup *popup = wl_container_of(listener, popup, commit);

  (void)data;
  leme_ime_popup_place(popup);
}

static void leme_ime_popup_handle_destroy(struct wl_listener *listener,
                                          void *data) {
  struct leme_ime_popup *popup = wl_container_of(listener, popup, destroy);

  (void)data;
  leme_ime_popup_free(popup);
}

static void leme_ime_handle_method_popup(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, method_popup);
  struct wlr_input_popup_surface_v2 *surface = data;
  struct leme_ime_popup *popup = calloc(1, sizeof(*popup));

  if (popup != NULL) {
    popup->tree = wlr_scene_subsurface_tree_create(ime->server->scene_overlay,
                                                   surface->surface);
  }
  if (popup == NULL || popup->tree == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to show an input method popup");
    free(popup);
    return;
  }
  popup->ime = ime;
  popup->popup = surface;
  popup->commit.notify = leme_ime_popup_handle_commit;
  popup->destroy.notify = leme_ime_popup_handle_destroy;
  wl_signal_add(&surface->surface->events.commit, &popup->commit);
  wl_signal_add(&surface->events.destroy, &popup->destroy);
  wl_list_insert(&ime->popups, &popup->link);
  leme_ime_popup_place(popup);
}

static void leme_ime_grab_release(struct leme_ime *ime) {
  if (ime->grabbed) {
    wl_list_remove(&ime->grab_destroy.link);
    ime->grabbed = false;
  }
}

static void leme_ime_handle_grab_destroy(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, grab_destroy);
  const struct wlr_input_method_keyboard_grab_v2 *grab =
      ime->method == NULL ? NULL : ime->method->keyboard_grab;

  (void)data;
  leme_ime_grab_release(ime);
  if (grab != NULL && grab->keyboard != NULL) {
    wlr_seat_keyboard_notify_modifiers(ime->server->seat,
                                       &grab->keyboard->modifiers);
  }
}

static bool leme_ime_owns(const struct leme_ime *ime,
                          struct wlr_keyboard *keyboard) {
  const struct wlr_virtual_keyboard_v1 *virtual =
      wlr_input_device_get_virtual_keyboard(&keyboard->base);

  return virtual != NULL && ime->method != NULL &&
         wl_resource_get_client(virtual->resource) ==
             wl_resource_get_client(ime->method->resource);
}

static void leme_ime_handle_method_grab(struct wl_listener *listener,
                                        void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, method_grab);
  struct wlr_input_method_keyboard_grab_v2 *grab = data;
  struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(ime->server->seat);

  if (keyboard != NULL && !leme_ime_owns(ime, keyboard)) {
    wlr_input_method_keyboard_grab_v2_set_keyboard(grab, keyboard);
  }
  leme_ime_grab_release(ime);
  ime->grab_destroy.notify = leme_ime_handle_grab_destroy;
  wl_signal_add(&grab->events.destroy, &ime->grab_destroy);
  ime->grabbed = true;
}

static struct wlr_input_method_keyboard_grab_v2 *
leme_ime_grab(const struct leme_server *server, struct wlr_keyboard *keyboard) {
  const struct leme_ime *ime = server->ime;

  if (ime == NULL || ime->method == NULL ||
      ime->method->keyboard_grab == NULL || leme_session_locked(server) ||
      leme_ime_owns(ime, keyboard)) {
    return NULL;
  }
  return ime->method->keyboard_grab;
}

bool leme_ime_handle_key(struct leme_server *server,
                         struct wlr_keyboard *keyboard,
                         const struct wlr_keyboard_key_event *event) {
  struct leme_ime *ime = server->ime;
  const bool tracked = event->keycode < LEME_IME_KEYS;
  const bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;

  if (ime == NULL) {
    return false;
  }
  if (!pressed && tracked && ime->passed[event->keycode]) {
    ime->passed[event->keycode] = false;
    return false;
  }
  struct wlr_input_method_keyboard_grab_v2 *grab =
      leme_ime_grab(server, keyboard);

  if (grab == NULL) {
    if (pressed && tracked) {
      ime->passed[event->keycode] = true;
    }
    return false;
  }
  wlr_input_method_keyboard_grab_v2_set_keyboard(grab, keyboard);
  wlr_input_method_keyboard_grab_v2_send_key(grab, event->time_msec,
                                             event->keycode, event->state);
  return true;
}

bool leme_ime_handle_modifiers(struct leme_server *server,
                               struct wlr_keyboard *keyboard) {
  struct wlr_input_method_keyboard_grab_v2 *grab =
      leme_ime_grab(server, keyboard);

  if (grab == NULL) {
    return false;
  }
  wlr_input_method_keyboard_grab_v2_set_keyboard(grab, keyboard);
  wlr_input_method_keyboard_grab_v2_send_modifiers(grab, &keyboard->modifiers);
  return true;
}

static void leme_ime_method_release(struct leme_ime *ime) {
  wl_list_remove(&ime->method_commit.link);
  wl_list_remove(&ime->method_destroy.link);
  wl_list_remove(&ime->method_grab.link);
  wl_list_remove(&ime->method_popup.link);
  leme_ime_grab_release(ime);
  ime->method = NULL;
}

static void leme_ime_handle_method_destroy(struct wl_listener *listener,
                                           void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, method_destroy);
  struct leme_ime_text *text = NULL;

  (void)data;
  leme_ime_method_release(ime);
  wl_list_for_each(text, &ime->texts, link) { leme_ime_text_leave(text); }
}

static void leme_ime_handle_new_method(struct wl_listener *listener,
                                       void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, new_method);
  struct wlr_input_method_v2 *method = data;

  if (ime->method != NULL) {
    wlr_input_method_v2_send_unavailable(method);
    return;
  }
  ime->method = method;
  ime->method_commit.notify = leme_ime_handle_method_commit;
  ime->method_destroy.notify = leme_ime_handle_method_destroy;
  ime->method_grab.notify = leme_ime_handle_method_grab;
  ime->method_popup.notify = leme_ime_handle_method_popup;
  wl_signal_add(&method->events.new_popup_surface, &ime->method_popup);
  wl_signal_add(&method->events.commit, &ime->method_commit);
  wl_signal_add(&method->events.destroy, &ime->method_destroy);
  wl_signal_add(&method->events.grab_keyboard, &ime->method_grab);
  leme_ime_enter(ime);
}

static void leme_ime_handle_focus_change(struct wl_listener *listener,
                                         void *data) {
  struct leme_ime *ime = wl_container_of(listener, ime, focus_change);
  const struct wlr_seat_keyboard_focus_change_event *event = data;
  struct leme_ime_text *text = NULL;

  ime->focus = event->new_surface;
  wl_list_for_each(text, &ime->texts, link) {
    if (text->input->focused_surface != ime->focus) {
      leme_ime_text_leave(text);
    }
  }
  leme_ime_enter(ime);
  leme_ime_popups_place(ime);
}

struct leme_ime *leme_ime_create(struct leme_server *server) {
  struct leme_ime *ime = calloc(1, sizeof(*ime));

  if (ime == NULL) {
    return NULL;
  }
  ime->server = server;
  wl_list_init(&ime->texts);
  wl_list_init(&ime->popups);
  ime->text_manager = wlr_text_input_manager_v3_create(server->display);
  ime->method_manager = wlr_input_method_manager_v2_create(server->display);
  if (ime->text_manager == NULL || ime->method_manager == NULL) {
    free(ime);
    return NULL;
  }
  ime->new_text.notify = leme_ime_handle_new_text;
  ime->new_method.notify = leme_ime_handle_new_method;
  ime->focus_change.notify = leme_ime_handle_focus_change;
  wl_signal_add(&ime->text_manager->events.new_text_input, &ime->new_text);
  wl_signal_add(&ime->method_manager->events.new_input_method,
                &ime->new_method);
  wl_signal_add(&server->seat->keyboard_state.events.focus_change,
                &ime->focus_change);
  return ime;
}

void leme_ime_destroy(struct leme_ime *ime) {
  struct leme_ime_text *text = NULL;
  struct leme_ime_text *next = NULL;

  if (ime == NULL) {
    return;
  }
  wl_list_remove(&ime->new_text.link);
  wl_list_remove(&ime->new_method.link);
  wl_list_remove(&ime->focus_change.link);
  if (ime->method != NULL) {
    leme_ime_method_release(ime);
  }
  wl_list_for_each_safe(text, next, &ime->texts, link) {
    leme_ime_text_free(text);
  }
  struct leme_ime_popup *popup = NULL;
  struct leme_ime_popup *after = NULL;

  wl_list_for_each_safe(popup, after, &ime->popups, link) {
    leme_ime_popup_free(popup);
  }
  free(ime);
}
