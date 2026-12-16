#include "config/shader.h"

#include "config/config.h"
#include "config/parse-internal.h"
#include "config/internal.h"
#include "config/option.h"
#include "config/scfg.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static enum leme_option_result leme_shader_rejected(bool reported) {
  return reported ? LEME_OPTION_REJECTED : LEME_OPTION_FATAL;
}

static bool leme_shader_value_name_valid(const char *name) {
  if (strncmp(name, "leme_", 5) == 0 || strncmp(name, "gl_", 3) == 0 ||
      !((name[0] >= 'A' && name[0] <= 'Z') ||
        (name[0] >= 'a' && name[0] <= 'z') || name[0] == '_')) {
    return false;
  }
  for (const char *c = name + 1; *c != '\0'; c++) {
    if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') ||
          (*c >= '0' && *c <= '9') || *c == '_')) {
      return false;
    }
  }
  return true;
}

static enum leme_option_result
leme_config_parse_shader_values(const struct leme_option_parse *parse) {
  struct leme_shader_config *shader = parse->target;
  const struct leme_scfg_directive *block = parse->entry;
  bool rejected = false;

  if (block->params_len != 0 || !block->has_block) {
    return leme_option_reject(parse, -1, NULL,
                              "`values` takes a block of `NAME VALUE` lines");
  }
  for (size_t index = 0; index < block->children.directives_len; index++) {
    const struct leme_scfg_directive *entry =
        &block->children.directives[index];
    struct leme_shader_value value = {0};
    double number = 0.0;
    bool known = false;

    if (shader->value_count == LEME_SHADER_MAX_VALUES) {
      return leme_shader_rejected(leme_config_reject(
          parse->config, entry, -1, "a shader takes at most %d values",
          LEME_SHADER_MAX_VALUES));
    }
    for (size_t seen = 0; seen < shader->value_count; seen++) {
      known = known || strcmp(shader->values[seen].name, entry->name) == 0;
    }
    if (!leme_shader_value_name_valid(entry->name)) {
      if (!leme_config_reject(parse->config, entry, -1,
                              "value name `%s` must be letters, digits and "
                              "`_`, not start with a digit, `leme_` or `gl_`",
                              entry->name)) {
        return LEME_OPTION_FATAL;
      }
      rejected = true;
      continue;
    }
    if (known) {
      if (!leme_config_reject(parse->config, entry, -1,
                              "value `%s` is already set in this shader",
                              entry->name)) {
        return LEME_OPTION_FATAL;
      }
      rejected = true;
      continue;
    }
    if (entry->params_len != 1 || entry->children.directives_len != 0) {
      if (!leme_config_reject(parse->config, entry, -1,
                              "`%s` takes one number or one \"#rrggbb\" colour",
                              entry->name)) {
        return LEME_OPTION_FATAL;
      }
      rejected = true;
      continue;
    }
    if (entry->params[0][0] == '#') {
      value.color = true;
      if (!leme_config_parse_color(entry->params[0], value.value)) {
        if (!leme_config_reject(parse->config, entry, 0,
                                "`%s` expects `#RRGGBB` or `#RRGGBBAA`",
                                entry->name)) {
          return LEME_OPTION_FATAL;
        }
        rejected = true;
        continue;
      }
    } else if (leme_config_parse_decimal(entry->params[0], &number)) {
      value.value[0] = (float)number;
    } else {
      if (!leme_config_reject(parse->config, entry, 0,
                              "`%s` expects a number or a \"#rrggbb\" colour",
                              entry->name)) {
        return LEME_OPTION_FATAL;
      }
      rejected = true;
      continue;
    }
    value.name = strdup(entry->name);
    if (value.name == NULL) {
      return LEME_OPTION_FATAL;
    }
    shader->values[shader->value_count++] = value;
  }
  return rejected ? LEME_OPTION_REJECTED : LEME_OPTION_ACCEPTED;
}

static const struct leme_option leme_shader_options[] = {
    {.name = "path",
     .kind = LEME_OPTION_STRING,
     .offset = offsetof(struct leme_shader_config, path)},
    {.name = "animate",
     .kind = LEME_OPTION_BOOL,
     .offset = offsetof(struct leme_shader_config, animate)},
    {.name = "fps",
     .kind = LEME_OPTION_U32,
     .offset = offsetof(struct leme_shader_config, fps),
     .min = 1,
     .max = 1000},
    {.name = "values",
     .kind = LEME_OPTION_CUSTOM,
     .flags = LEME_OPTION_MULTI,
     .parse = leme_config_parse_shader_values},
};

static const struct leme_option_block leme_shader_block = {
    .name = "shader",
    .options = leme_shader_options,
    .count = LEME_OPTION_COUNT(leme_shader_options),
};

static void leme_shader_config_finish(struct leme_shader_config *shader) {
  free(shader->name);
  free(shader->path);
  free(shader->source);
  for (size_t index = 0; index < shader->value_count; index++) {
    free(shader->values[index].name);
  }
}

static bool leme_shader_read(struct leme_config *config,
                             const struct leme_scfg_directive *at,
                             struct leme_shader_config *shader) {
  FILE *file = fopen(shader->path, "rb");
  if (file == NULL) {
    return leme_config_reject(config, at, 0, "shader `%s`: cannot read %s: %s",
                              shader->name, shader->path, strerror(errno));
  }
  char *source = malloc(LEME_SHADER_MAX_BYTES + 2);
  if (source == NULL) {
    (void)fclose(file);
    return false;
  }
  const size_t length = fread(source, 1, LEME_SHADER_MAX_BYTES + 1, file);
  const bool failed = ferror(file) != 0;
  (void)fclose(file);
  source[length] = '\0';
  if (failed || length > LEME_SHADER_MAX_BYTES ||
      memchr(source, '\0', length) != NULL) {
    free(source);
    return leme_config_reject(
        config, at, 0, "shader `%s`: %s %s", shader->name, shader->path,
        failed                           ? "could not be read"
        : length > LEME_SHADER_MAX_BYTES ? "is over 64 KiB"
                                         : "contains a NUL byte");
  }
  shader->source = source;
  return true;
}

bool leme_config_parse_shader(struct leme_config *config,
                              const struct leme_scfg_directive *directive,
                              const char *path, char **error) {
  struct leme_shader_config shader = {.line = directive->lineno};
  bool reported = true;

  if (directive->params_len != 1) {
    reported = leme_config_reject(
        config, directive, -1,
        "shader needs one name, as in `shader \"grey\" { path grey.glsl }`");
  } else if (strcmp(directive->params[0], "none") == 0) {
    reported = leme_config_reject(
        config, directive, 0,
        "`none` turns a shader off in rules and cannot name a shader block");
  } else if (leme_config_shader_known(config, directive->params[0])) {
    reported = leme_config_reject(config, directive, 0,
                                  "shader `%s` is already defined",
                                  directive->params[0]);
  } else {
    if (!leme_config_parse_options(config, directive, &leme_shader_block,
                                   &shader, NULL, NULL, path, error)) {
      leme_shader_config_finish(&shader);
      return false;
    }
    shader.name = strdup(directive->params[0]);
    reported = shader.name != NULL;
    if (reported && shader.path == NULL) {
      reported = leme_config_reject(config, directive, 0,
                                    "shader `%s` needs `path`", shader.name);
    } else if (reported) {
      const struct leme_scfg_directive *at = directive;
      const struct leme_scfg_directive *fps = NULL;
      for (size_t index = 0; index < directive->children.directives_len;
           index++) {
        const struct leme_scfg_directive *child =
            &directive->children.directives[index];
        if (strcmp(child->name, "path") == 0) {
          at = child;
        } else if (strcmp(child->name, "fps") == 0) {
          fps = child;
        }
      }
      if (fps != NULL && !shader.animate) {
        reported = leme_config_reject(config, fps, -1,
                                      "shader `%s`: `fps` needs `animate true`",
                                      shader.name);
      }
      char *resolved = leme_config_resolve_path(config, shader.path);
      if (resolved == NULL) {
        reported = reported &&
                   leme_config_reject(
                       config, at, 0,
                       "shader `%s`: the path cannot be resolved", shader.name);
      } else {
        free(shader.path);
        shader.path = resolved;
        reported = reported && leme_shader_read(config, at, &shader);
      }
    }
    struct leme_shader_config *shaders =
        reported ? realloc(config->shaders,
                           (config->shader_count + 1) * sizeof(*shaders))
                 : NULL;
    if (shaders == NULL) {
      leme_shader_config_finish(&shader);
      reported = false;
    } else {
      config->shaders = shaders;
      config->shaders[config->shader_count++] = shader;
    }
  }
  if (!reported) {
    leme_config_set_error(error, "%s:%d: out of memory", path,
                          directive->lineno);
  }
  return reported;
}

const struct leme_shader_config *
leme_config_find_shader(const struct leme_config *config, const char *name) {
  for (size_t index = 0; index < config->shader_count; index++) {
    if (strcmp(config->shaders[index].name, name) == 0) {
      return &config->shaders[index];
    }
  }
  return NULL;
}

enum leme_option_result
leme_config_parse_shader_name(const struct leme_option_parse *parse) {
  const char *name = parse->entry->params[0];
  char **slot = (char **)((char *)parse->target + parse->option->offset);

  if (!leme_config_shader_known(parse->config, name)) {
    return leme_option_reject(parse, 0, NULL, "no shader block is named `%s`",
                              name);
  }
  char *copy = strdup(name);
  if (copy == NULL) {
    return LEME_OPTION_FATAL;
  }
  free(*slot);
  *slot = copy;
  return LEME_OPTION_ACCEPTED;
}

bool leme_config_shader_known(const struct leme_config *config,
                              const char *name) {
  return strcmp(name, "none") == 0 ||
         leme_config_find_shader(config, name) != NULL;
}

void leme_config_shaders_finish(struct leme_config *config) {
  for (size_t index = 0; index < config->shader_count; index++) {
    leme_shader_config_finish(&config->shaders[index]);
  }
  free(config->shaders);
}
