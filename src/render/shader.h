#ifndef LEME_RENDER_SHADER_H
#define LEME_RENDER_SHADER_H

#include <stdbool.h>
#include <wlr/render/shader.h>

struct leme_config;
struct leme_server;
struct leme_shader_config;

struct leme_render_shaders *
leme_render_shaders_create(struct leme_server *server,
                           struct leme_config *config);
void leme_render_shaders_destroy(struct leme_render_shaders *shaders);
struct wlr_render_shader *
leme_render_shader_find(struct leme_server *server, const char *name,
                        enum wlr_render_shader_kind kind);
bool leme_render_shader_set_value(struct leme_server *server,
                                  const struct leme_shader_config *shader,
                                  size_t value, const float color[4]);
void leme_render_shaders_check(struct leme_config *config);
void leme_render_shader_apply_outputs(struct leme_server *server);

#endif
