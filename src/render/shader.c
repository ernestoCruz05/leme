#include "render/shader.h"

#include "config/config.h"
#include "core/server.h"
#include "output/output.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/render/pixman.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/util/log.h>

#define LEME_RENDER_SHADER_KINDS 3

struct leme_render_shader_slot {
  struct wlr_render_shader *kinds[LEME_RENDER_SHADER_KINDS];
};

struct leme_render_shaders {
  struct leme_render_shader_slot *slots;
  size_t count;
};

static bool leme_render_shader_used(const struct leme_config *config,
                                    const char *name,
                                    enum wlr_render_shader_kind kind) {
  switch (kind) {
  case WLR_RENDER_SHADER_WINDOW:
    for (size_t event = 0; event < LEME_ANIMATION_EVENT_COUNT; event++) {
      const char *shader = config->animation[event].shader;
      if (shader != NULL && strcmp(shader, name) == 0) {
        return true;
      }
    }
    for (size_t index = 0; index < config->window_rule_count; index++) {
      const struct leme_window_rule *rule = &config->window_rules[index];
      if ((rule->fields & LEME_WINDOW_RULE_SHADER) != 0 &&
          strcmp(rule->shader, name) == 0) {
        return true;
      }
    }
    return false;
  case WLR_RENDER_SHADER_BORDER:
    return config->border_shader != NULL &&
           strcmp(config->border_shader, name) == 0;
  case WLR_RENDER_SHADER_OUTPUT:
    for (size_t index = 0; index < config->output_count; index++) {
      const char *shader = config->outputs[index].shader;
      if (shader != NULL && strcmp(shader, name) == 0) {
        return true;
      }
    }
    return false;
  }
  return false;
}

static void leme_render_shader_report(struct leme_config *config,
                                      const struct leme_shader_config *shader,
                                      const char *log) {
  bool reported = false;

  for (const char *line = log; line != NULL && *line != '\0';) {
    const char *end = strchr(line, '\n');
    const size_t length = end == NULL ? strlen(line) : (size_t)(end - line);
    char text[512];
    (void)snprintf(text, sizeof(text), "%.*s",
                   (int)(length < sizeof(text) ? length : sizeof(text) - 1),
                   line);
    line = end == NULL ? NULL : end + 1;

    size_t trimmed = strlen(text);
    while (trimmed > 0 &&
           (text[trimmed - 1] == ' ' || text[trimmed - 1] == '\r')) {
      text[--trimmed] = '\0';
    }
    const char *rest = strncmp(text, "ERROR: ", 7) == 0 ? text + 7 : text;
    if (rest[0] == '\0' || strstr(rest, "compilation terminated") != NULL ||
        strstr(rest, "compilation errors") != NULL) {
      continue;
    }
    long number = 0;
    if (rest[0] == '0' && (rest[1] == ':' || rest[1] == '(')) {
      char *after = NULL;
      number = strtol(rest + 2, &after, 10);
      rest = after + strspn(after, "()0123456789: ");
    }
    reported = true;
    if (number > 0) {
      (void)leme_diagnostics_add(&config->diagnostics, shader->line,
                                 "shader `%s`: %s:%ld: %s", shader->name,
                                 shader->path, number, rest);
    } else {
      (void)leme_diagnostics_add(&config->diagnostics, shader->line,
                                 "shader `%s`: %s", shader->name, rest);
    }
  }
  if (!reported) {
    (void)leme_diagnostics_add(&config->diagnostics, shader->line,
                               "shader `%s` could not be built", shader->name);
  }
}

void leme_render_shaders_destroy(struct leme_render_shaders *shaders) {
  if (shaders == NULL) {
    return;
  }
  for (size_t index = 0; index < shaders->count; index++) {
    for (size_t kind = 0; kind < LEME_RENDER_SHADER_KINDS; kind++) {
      wlr_render_shader_unref(shaders->slots[index].kinds[kind]);
    }
  }
  free(shaders->slots);
  free(shaders);
}

static void leme_render_shader_build(struct leme_server *server,
                                     struct leme_config *config,
                                     const struct leme_shader_config *shader,
                                     struct leme_render_shader_slot *slot,
                                     bool *warned) {
  struct wlr_render_shader_value values[LEME_SHADER_MAX_VALUES] = {0};

  for (size_t index = 0; index < shader->value_count; index++) {
    values[index] = (struct wlr_render_shader_value){
        .name = shader->values[index].name,
        .color = shader->values[index].color,
    };
  }
  for (size_t kind = 0; kind < LEME_RENDER_SHADER_KINDS; kind++) {
    if (shader->source == NULL ||
        !leme_render_shader_used(config, shader->name,
                                 (enum wlr_render_shader_kind)kind)) {
      continue;
    }
    if (wlr_renderer_is_pixman(server->renderer)) {
      if (!*warned) {
        (void)leme_diagnostics_add(
            &config->diagnostics, shader->line,
            "the pixman renderer cannot run shaders; `shader` blocks have no "
            "effect");
      }
      *warned = true;
      continue;
    }
    char *error = NULL;
    slot->kinds[kind] =
        wlr_render_shader_create(server->renderer,
                                 &(struct wlr_render_shader_source){
                                     .kind = (enum wlr_render_shader_kind)kind,
                                     .code = shader->source,
                                     .values = values,
                                     .value_count = shader->value_count,
                                     .animate = shader->animate,
                                     .fps = shader->fps,
                                 },
                                 &error);
    if (slot->kinds[kind] == NULL) {
      leme_render_shader_report(config, shader, error);
    } else {
      for (size_t index = 0; index < shader->value_count; index++) {
        wlr_render_shader_set_value(slot->kinds[kind], index,
                                    shader->values[index].value);
      }
    }
    free(error);
  }
}

struct leme_render_shaders *
leme_render_shaders_create(struct leme_server *server,
                           struct leme_config *config) {
  struct leme_render_shaders *shaders = calloc(1, sizeof(*shaders));
  bool warned = false;

  if (shaders != NULL && config->shader_count > 0) {
    shaders->slots = calloc(config->shader_count, sizeof(*shaders->slots));
    if (shaders->slots == NULL) {
      free(shaders);
      shaders = NULL;
    }
  }
  if (shaders == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: out of memory preparing shaders");
    return NULL;
  }
  shaders->count = config->shader_count;
  for (size_t index = 0; index < config->shader_count; index++) {
    leme_render_shader_build(server, config, &config->shaders[index],
                             &shaders->slots[index], &warned);
  }
  return shaders;
}

struct wlr_render_shader *
leme_render_shader_find(struct leme_server *server, const char *name,
                        enum wlr_render_shader_kind kind) {
  const struct leme_config *config = server->config;

  if (name == NULL || server->shaders == NULL || config == NULL) {
    return NULL;
  }
  for (size_t index = 0;
       index < config->shader_count && index < server->shaders->count;
       index++) {
    if (strcmp(config->shaders[index].name, name) == 0) {
      return server->shaders->slots[index].kinds[kind];
    }
  }
  return NULL;
}

bool leme_render_shader_set_value(struct leme_server *server,
                                  const struct leme_shader_config *shader,
                                  size_t value, const float color[4]) {
  const struct leme_config *config = server->config;

  if (server->shaders == NULL) {
    return false;
  }
  for (size_t index = 0;
       index < config->shader_count && index < server->shaders->count;
       index++) {
    if (&config->shaders[index] != shader) {
      continue;
    }
    for (size_t kind = 0; kind < LEME_RENDER_SHADER_KINDS; kind++) {
      if (server->shaders->slots[index].kinds[kind] != NULL) {
        wlr_render_shader_set_value(server->shaders->slots[index].kinds[kind],
                                    value, color);
      }
    }
    return true;
  }
  return false;
}

void leme_render_shaders_check(struct leme_config *config) {
  for (size_t index = 0; index < config->shader_count; index++) {
    const struct leme_shader_config *shader = &config->shaders[index];
    struct wlr_render_shader_value values[LEME_SHADER_MAX_VALUES] = {0};
    enum wlr_render_shader_kind kinds[LEME_RENDER_SHADER_KINDS];
    size_t kind_count = 0;

    if (shader->source == NULL) {
      continue;
    }
    for (size_t value = 0; value < shader->value_count; value++) {
      values[value] = (struct wlr_render_shader_value){
          .name = shader->values[value].name,
          .color = shader->values[value].color,
      };
    }
    for (size_t kind = 0; kind < LEME_RENDER_SHADER_KINDS; kind++) {
      if (leme_render_shader_used(config, shader->name,
                                  (enum wlr_render_shader_kind)kind)) {
        kinds[kind_count++] = (enum wlr_render_shader_kind)kind;
      }
    }
    if (kind_count == 0) {
      kinds[kind_count++] = WLR_RENDER_SHADER_WINDOW;
    }
    for (size_t kind = 0; kind < kind_count; kind++) {
      char *error = NULL;
      const bool compiled = wlr_render_shader_check(
          &(struct wlr_render_shader_source){
              .kind = kinds[kind],
              .code = shader->source,
              .values = values,
              .value_count = shader->value_count,
          },
          &error);
      if (!compiled) {
        leme_render_shader_report(config, shader, error);
      }
      free(error);
      if (!compiled) {
        break;
      }
    }
  }
}

void leme_render_shader_apply_outputs(struct leme_server *server) {
  struct leme_output *output;

  wl_list_for_each(output, &server->outputs, link) {
    if (output->scene_output == NULL) {
      continue;
    }
    const struct leme_output_config *entry =
        leme_output_config_for(server->config, output->wlr_output->name);
    wlr_scene_output_set_shader(
        output->scene_output,
        leme_render_shader_find(server, entry != NULL ? entry->shader : NULL,
                                WLR_RENDER_SHADER_OUTPUT));
  }
}
