#ifndef LEME_GRAPHICS_H
#define LEME_GRAPHICS_H

#include <stdbool.h>

struct leme_server;
struct wlr_renderer;

const char *leme_graphics_renderer_name(struct wlr_renderer *renderer);
bool leme_graphics_init(struct leme_server *server);
void leme_graphics_finish(struct leme_server *server);
void leme_graphics_frame_drawn(struct leme_server *server);
bool leme_graphics_effects_supported(const struct leme_server *server);
void leme_graphics_report_effects(const struct leme_server *server);

#endif
