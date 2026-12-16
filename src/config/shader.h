#ifndef LEME_CONFIG_SHADER_H
#define LEME_CONFIG_SHADER_H

#include "config/option.h"

#include <stdbool.h>
#include <stddef.h>

struct leme_config;
struct leme_scfg_directive;

#define LEME_SHADER_MAX_VALUES 16
#define LEME_SHADER_MAX_BYTES (64 * 1024)

struct leme_shader_value {
  char *name;
  bool color;
  float value[4];
};

struct leme_shader_config {
  char *name;
  char *path;
  char *source;
  bool animate;
  uint32_t fps;
  int line;
  size_t value_count;
  struct leme_shader_value values[LEME_SHADER_MAX_VALUES];
};

bool leme_config_parse_shader(struct leme_config *config,
                              const struct leme_scfg_directive *directive,
                              const char *path, char **error);
const struct leme_shader_config *
leme_config_find_shader(const struct leme_config *config, const char *name);
bool leme_config_shader_known(const struct leme_config *config,
                              const char *name);
enum leme_option_result
leme_config_parse_shader_name(const struct leme_option_parse *parse);
void leme_config_shaders_finish(struct leme_config *config);

#endif
