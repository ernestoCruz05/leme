#ifndef LEME_IME_H
#define LEME_IME_H

#include <stdbool.h>

struct leme_ime;
struct leme_server;
struct wlr_keyboard;
struct wlr_keyboard_key_event;

struct leme_ime *leme_ime_create(struct leme_server *server);
void leme_ime_destroy(struct leme_ime *ime);
bool leme_ime_handle_key(struct leme_server *server,
                         struct wlr_keyboard *keyboard,
                         const struct wlr_keyboard_key_event *event);
bool leme_ime_handle_modifiers(struct leme_server *server,
                               struct wlr_keyboard *keyboard);

#endif
