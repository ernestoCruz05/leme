#include "config/config.h"
#include "public/server.h"
#include "config/internal.h"
#include "config/option.h"

#include "core/command.h"
#ifdef LEME_HAVE_EFFECTS
#include "render/shader.h"
#endif
#include "core/server.h"
#include "core/session_environment.h"
#include "input/input.h"
#include "input/public.h"
#include "output/gpu.h"
#include "output/output.h"
#include "protocols/desktop.h"
#include "render/render.h"
#include "shell/special.h"
#include "shell/view.h"
#include "workspace/tag.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static bool leme_config_same_text(const char *first, const char *second) {
  if (first == NULL || second == NULL) {
    return first == second;
  }
  return strcmp(first, second) == 0;
}

static bool leme_config_validate_outputs(const struct leme_config *config,
                                         char **error) {
  size_t index;

  for (index = 0; index < config->output_count; index++) {
    const struct leme_output_config *entry = &config->outputs[index];
    size_t other;

    if (!isfinite(entry->scale) || entry->scale < 0.5f || entry->scale > 4.0f ||
        entry->transform < LEME_OUTPUT_TRANSFORM_NORMAL ||
        entry->transform > LEME_OUTPUT_TRANSFORM_270 || entry->name == NULL ||
        entry->name[0] == '\0' ||
        (entry->has_mode && (entry->width <= 0 || entry->height <= 0)) ||
        (entry->has_refresh && (!entry->has_mode || entry->refresh_mhz <= 0))) {
      leme_config_set_error(error, "config: invalid output configuration");
      return false;
    }
    if (entry->relation != LEME_OUTPUT_RELATION_NONE &&
        (entry->relative_to == NULL || entry->relative_to[0] == '\0' ||
         strcmp(entry->relative_to, entry->name) == 0)) {
      leme_config_set_error(
          error, "config: output %s has an invalid relative placement",
          entry->name);
      return false;
    }
    for (other = 0; other < index; other++) {
      if (strcmp(config->outputs[other].name, entry->name) == 0) {
        leme_config_set_error(error, "config: duplicate output %s",
                              entry->name);
        return false;
      }
    }
  }
  return true;
}

static bool leme_config_validate_scratchpads(const struct leme_config *config,
                                             char **error) {
  size_t index;

  if (config->scratchpad_count > 0 && config->scratchpads == NULL) {
    leme_config_set_error(error, "config: invalid scratchpad configuration");
    return false;
  }
  for (index = 0; index < config->scratchpad_count; index++) {
    const struct leme_scratchpad_config *scratchpad =
        &config->scratchpads[index];
    size_t previous;

    if (scratchpad->name == NULL || scratchpad->name[0] == '\0' ||
        strpbrk(scratchpad->name, " \t\n\r\f\v") != NULL ||
        scratchpad->identity == NULL || scratchpad->identity[0] == '\0' ||
        scratchpad->spawn == NULL || scratchpad->spawn[0] == NULL ||
        scratchpad->spawn[0][0] == '\0' || !isfinite(scratchpad->width) ||
        !isfinite(scratchpad->height) || scratchpad->width < 0.1 ||
        scratchpad->width > 1.0 || scratchpad->height < 0.1 ||
        scratchpad->height > 1.0 || scratchpad->spawn_timeout_ms < 1000 ||
        scratchpad->spawn_timeout_ms > 600000) {
      leme_config_set_error(error, "config: invalid scratchpad configuration");
      return false;
    }
    for (previous = 0; previous < index; previous++) {
      const struct leme_scratchpad_config *earlier =
          &config->scratchpads[previous];

      if (strcmp(earlier->name, scratchpad->name) == 0 ||
          strcmp(earlier->identity, scratchpad->identity) == 0) {
        leme_config_set_error(
            error, "config: duplicate scratchpad name or identity %s",
            scratchpad->name);
        return false;
      }
    }
  }
  return true;
}

static bool leme_config_validate_tag_rules(const struct leme_config *config,
                                           char **error) {
  size_t rule_index;
  size_t id_index;
  size_t other_rule;
  size_t other_id;

  for (rule_index = 0; rule_index < config->tag_rule_count; rule_index++) {
    const struct leme_tag_rule *rule = &config->tag_rules[rule_index];

    for (id_index = 0; id_index < rule->id_count; id_index++) {
      uint16_t id = rule->ids[id_index];

      if (!leme_tag_id_special(id) && (id == 0 || id > config->max_tags)) {
        leme_config_set_error(error,
                              "config: tag selector id %u is outside 1..%u", id,
                              config->max_tags);
        return false;
      }
      for (other_rule = 0; other_rule < rule_index; other_rule++) {
        const struct leme_tag_rule *previous = &config->tag_rules[other_rule];

        for (other_id = 0; other_id < previous->id_count; other_id++) {
          if (previous->ids[other_id] == id && id == LEME_TAG_SPECIAL) {
            leme_config_set_error(error, "%s",
                                  "config: tag special is covered by more "
                                  "than one tag block");
            return false;
          }
          if (previous->ids[other_id] == id && leme_tag_id_special(id)) {
            leme_config_set_error(error,
                                  "config: tag special:%s is covered by more "
                                  "than one tag block",
                                  leme_config_special_name(config, id));
            return false;
          }
          if (previous->ids[other_id] == id) {
            leme_config_set_error(error,
                                  "config: tag %u is covered by more than one "
                                  "tag block",
                                  id);
            return false;
          }
        }
      }
    }
  }
  return true;
}

static bool leme_config_has_mode(const struct leme_config *config,
                                 const char *name) {
  size_t index;

  for (index = 0; index < config->mode_count; index++) {
    if (strcmp(config->modes[index].name, name) == 0) {
      return true;
    }
  }
  return false;
}

bool leme_config_validate_command(const struct leme_config *config,
                                  const struct leme_command *command) {
  struct leme_command_word words[LEME_COMMAND_WORDS_MAX];
  size_t count;

  if (!leme_command_words(command, words, &count)) {
    return false;
  }
  switch (command->type) {
  case LEME_COMMAND_MOVE_VIEW_TO_TAG:
    return command->has_direction || command->tag_id <= config->max_tags ||
           (command->tag_id == LEME_TAG_SPECIAL &&
            leme_config_special_id(config,
                                   leme_command_special_name(command)) != 0);
  case LEME_COMMAND_TOGGLE_SPECIAL:
    return leme_config_special_id(config, command->text) != 0;
  case LEME_COMMAND_TOGGLE_OVERVIEW: {
    enum leme_overview_layout layout;

    return leme_config_overview_layout(config, command->text, &layout);
  }
  case LEME_COMMAND_MOVE_TAG:
    return command->has_direction || command->tag_id <= config->max_tags;
  case LEME_COMMAND_FOCUS_TAG:
  case LEME_COMMAND_REMOVE_EMPTY_TAG:
  case LEME_COMMAND_OVERVIEW_SELECT:
  case LEME_COMMAND_OVERVIEW_SWAP:
    return command->tag_id <= config->max_tags;
  case LEME_COMMAND_SET_MODE:
    return leme_config_has_mode(config, command->text);
  case LEME_COMMAND_SCRATCHPAD_TOGGLE:
    return command->text == NULL ||
           leme_config_scratchpad(config, command->text) != NULL;
  default:
    return true;
  }
}

static bool leme_config_pointer_settings_valid(
    const struct leme_pointer_settings *settings) {
  const uint32_t all_fields = (LEME_POINTER_SCROLL_FACTOR << 1) - 1;
  const uint32_t fields = settings->fields;

  return (fields & ~all_fields) == 0 &&
         leme_option_block_valid(&leme_pointer_block, settings, fields) &&
         ((fields & LEME_POINTER_DRAG_FINGERS) == 0 ||
          settings->drag_fingers == 0 || settings->drag_fingers == 3 ||
          settings->drag_fingers == 4);
}

bool leme_config_validate(const struct leme_config *config, char **error) {
  size_t mode_index;
  size_t binding_index;
  size_t previous;
  bool have_common = false;

  if (config == NULL || config->initial_tags == 0 || config->max_tags == 0 ||
      config->max_tags > 64 || config->initial_tags > config->max_tags) {
    leme_config_set_error(
        error, "config: initial_tags must be between 1 and max_tags (max 64)");
    return false;
  }
  if (config->gap_outer.top < 0 || config->gap_outer.right < 0 ||
      config->gap_outer.bottom < 0 || config->gap_outer.left < 0) {
    leme_config_set_error(error, "config: gap_outer sides must be nonnegative");
    return false;
  }
  if (!leme_option_block_valid(&leme_style_block, config, 0)) {
    leme_config_set_error(
        error, "config: gap, border_width, corner_radius and blur are out "
               "of range");
    return false;
  }
  if (!leme_option_block_valid(&leme_cursor_block, config, 0)) {
    leme_config_set_error(error, "config: cursor size must be between 1 and %d",
                          LEME_CURSOR_SIZE_MAX);
    return false;
  }
  if (config->gestures.workspace_switch.fingers == 2 ||
      (config->gestures.workspace_switch.fingers != 0 &&
       config->gestures.workspace_switch.fingers < 3)) {
    leme_config_set_error(error,
                          "config: invalid gestures workspace_switch fingers");
    return false;
  }
  if (!leme_option_block_valid(&leme_workspace_switch_block,
                               &config->gestures.workspace_switch, 0) ||
      !leme_option_block_valid(&leme_edges_block, &config->gestures.edges, 0) ||
      !leme_option_block_valid(&leme_gesture_binds_block,
                               &config->gestures.binds, 0) ||
      !leme_option_block_valid(&leme_gesture_overview_block,
                               &config->gestures.overview, 0) ||
      !leme_option_block_valid(&leme_gesture_special_block,
                               &config->gestures.special, 0)) {
    leme_config_set_error(error, "config: gestures settings are out of range");
    return false;
  }
  if (!leme_option_block_valid(&leme_output_policy_block, config, 0) ||
      !leme_option_block_valid(&leme_publication_block, config, 0) ||
      !leme_option_block_valid(&leme_config_errors_block, config, 0)) {
    leme_config_set_error(error, "config: a setting is out of range");
    return false;
  }
  if (!leme_config_validate_outputs(config, error)) {
    return false;
  }
  if (!leme_config_validate_tag_rules(config, error)) {
    return false;
  }
  for (size_t index = 0; index < config->window_rule_count; index++) {
    const char *name = config->window_rules[index].special;

    if (name != NULL && leme_config_special_id(config, name) == 0) {
      leme_config_set_error(error,
                            "config: a window rule uses special:%s, which no "
                            "tag block declares",
                            name);
      return false;
    }
  }
  if (!leme_config_validate_scratchpads(config, error)) {
    return false;
  }
  if (config->keyboard_layout_count == 0 || config->keyboard_layout_count > 4) {
    leme_config_set_error(
        error, "config: between one and four keyboard layouts are required");
    return false;
  }
  const uint32_t pointer_base = LEME_POINTER_PROFILE | LEME_POINTER_SPEED |
                                LEME_POINTER_NATURAL_SCROLL |
                                LEME_POINTER_LEFT_HANDED | LEME_POINTER_TAP;
  if ((config->pointer_defaults.fields & pointer_base) != pointer_base ||
      !leme_config_pointer_settings_valid(&config->pointer_defaults)) {
    leme_config_set_error(error, "config: invalid global pointer policy");
    return false;
  }
  for (previous = 0; previous < config->pointer_rule_count; previous++) {
    size_t earlier;

    if (config->pointer_rules[previous].name == NULL ||
        config->pointer_rules[previous].name[0] == '\0' ||
        !leme_config_pointer_settings_valid(
            &config->pointer_rules[previous].settings)) {
      leme_config_set_error(error, "config: invalid pointer rule");
      return false;
    }
    for (earlier = 0; earlier < previous; earlier++) {
      if (strcmp(config->pointer_rules[earlier].name,
                 config->pointer_rules[previous].name) == 0) {
        leme_config_set_error(error, "config: duplicate pointer device %s",
                              config->pointer_rules[previous].name);
        return false;
      }
    }
  }
  for (previous = 0; previous < config->keyboard_layout_count; previous++) {
    if (config->keyboard_layouts[previous].name == NULL ||
        config->keyboard_layouts[previous].name[0] == '\0') {
      leme_config_set_error(error, "config: invalid keyboard layout entry");
      return false;
    }
  }
  for (mode_index = 0; mode_index < config->mode_count; mode_index++) {
    const struct leme_mode *mode = &config->modes[mode_index];

    if (mode->name == NULL || mode->name[0] == '\0') {
      leme_config_set_error(error, "config: mode name cannot be empty");
      return false;
    }
    have_common = have_common || strcmp(mode->name, "common") == 0;
    for (previous = 0; previous < mode_index; previous++) {
      if (strcmp(config->modes[previous].name, mode->name) == 0) {
        leme_config_set_error(error, "config: duplicate mode %s", mode->name);
        return false;
      }
    }
    for (binding_index = 0; binding_index < mode->binding_count;
         binding_index++) {
      const struct leme_binding *binding = &mode->bindings[binding_index];
      if ((binding->trigger == LEME_BINDING_KEY &&
           binding->keysym == XKB_KEY_NoSymbol) ||
          !leme_config_validate_command(config, &binding->command)) {
        leme_config_set_error(error, "config: invalid binding in mode %s",
                              mode->name);
        return false;
      }
      for (previous = 0; previous < binding_index; previous++) {
        if (leme_config_bindings_overlap(&mode->bindings[previous], binding)) {
          leme_config_set_error(error, "config: duplicate binding in mode %s",
                                mode->name);
          return false;
        }
      }
    }
  }
  if (!have_common) {
    leme_config_set_error(error, "config: mode common is required");
    return false;
  }
  for (previous = 0; previous < config->environment_count; previous++) {
    size_t earlier;

    if (config->environment[previous].name == NULL ||
        config->environment[previous].name[0] == '\0' ||
        strchr(config->environment[previous].name, '=') != NULL ||
        config->environment[previous].value == NULL) {
      leme_config_set_error(error, "config: invalid environment entry");
      return false;
    }
    for (earlier = 0; earlier < previous; earlier++) {
      if (strcmp(config->environment[earlier].name,
                 config->environment[previous].name) == 0) {
        leme_config_set_error(error, "config: duplicate environment entry");
        return false;
      }
    }
  }
  for (previous = 0; previous < config->startup_count; previous++) {
    if (config->startup[previous].argv == NULL ||
        config->startup[previous].argv[0] == NULL) {
      leme_config_set_error(error, "config: invalid exec entry");
      return false;
    }
  }
  return true;
}

bool leme_config_apply(struct leme_server *server, struct leme_config *next,
                       char **error) {
  struct leme_config *old;
  struct xkb_keymap *keymap;
  struct leme_output *output;
  struct leme_tags_resize *resizes = NULL;
  size_t output_count = 0;
  size_t index = 0;

  if (!leme_config_validate(next, error)) {
    return false;
  }
  leme_config_keep_special_ids(next, server->config);
  if (server->outputs.next != NULL) {
    wl_list_for_each(output, &server->outputs, link) { output_count++; }
    if (output_count > 0) {
      if (output_count > SIZE_MAX / sizeof(*resizes)) {
        leme_config_set_error(error, "config: too many outputs");
        return false;
      }
      resizes = calloc(output_count, sizeof(*resizes));
      if (resizes == NULL) {
        leme_config_set_error(error, "config: failed to prepare tag tables");
        return false;
      }
      wl_list_for_each(output, &server->outputs, link) {
        if (!leme_tags_can_set_max(leme_output_tags(output), next->max_tags)) {
          leme_config_set_error(
              error, "config: maximum is below a materialized tag on %s",
              output->wlr_output->name);
          goto discard_resizes;
        }
        if (!leme_tags_prepare_set_max(leme_output_tags(output), next->max_tags,
                                       &resizes[index])) {
          leme_config_set_error(error,
                                "config: failed to prepare tag table on %s",
                                output->wlr_output->name);
          goto discard_resizes;
        }
        index++;
      }
    }
  }
  keymap = leme_input_compile_keymap(next);
  if (keymap == NULL) {
    leme_config_set_error(error,
                          "config: invalid keyboard layout configuration");
    goto discard_resizes;
  }
  if (!leme_output_test_config(server, next)) {
    leme_config_set_error(error, "config: output configuration failed");
    xkb_keymap_unref(keymap);
    goto discard_resizes;
  }
  if (!leme_input_apply_keymap(server, keymap)) {
    leme_config_set_error(error, "config: failed to apply keyboard keymap");
    xkb_keymap_unref(keymap);
    goto discard_resizes;
  }
  xkb_keymap_unref(keymap);
  if (!leme_output_apply_config(server, next, false)) {
    leme_config_set_error(error, "config: output configuration failed");
    goto discard_resizes;
  }

  old = server->config;
  for (index = 0; index < output_count; index++) {
    leme_tags_commit_set_max(&resizes[index]);
  }
  leme_special_reconcile_config(server, old, next);
  if (server->outputs.next != NULL) {
    wl_list_for_each(output, &server->outputs, link) {
      leme_tags_apply_settings(leme_output_tags(output), server->config, next);
    }
  }
  leme_scratchpad_reconcile_config(server, old, next);
  server->config = next;
#ifdef LEME_HAVE_EFFECTS
  leme_render_shaders_destroy(server->shaders);
  server->shaders = leme_render_shaders_create(server, next);
#endif
  leme_public_server_config_changed(server);
  leme_input_public_keymap_committed(server);
  leme_input_apply_keyboard_repeat(server);
  if (old == NULL || old->cursor.size != next->cursor.size ||
      !leme_config_same_text(old->cursor.theme, next->cursor.theme)) {
    leme_session_environment_cursor(server);
    if (server->desktop != NULL &&
        !leme_desktop_apply_cursor_config(server, next)) {
      wlr_log(WLR_ERROR, "%s",
              "leme: cursor theme unavailable; keeping the previous one");
    }
  }
  leme_input_replace_modes(server, next->modes, next->mode_count);
  leme_input_apply_pointer_config(server, next);
  leme_render_apply_fullscreen_coverage(server);
  leme_view_refresh_fullscreen(server);
  leme_view_refresh_begin(server);
  leme_view_arrange_instant(server);
  if (leme_output_focused(server) != NULL) {
    leme_render_refresh_views(server);
    leme_tags_refresh_visibility(leme_focused_tags(server));
  }
  leme_view_refresh_end(server);
  leme_gpu_apply_config(server);
  leme_config_destroy(old);
  free(resizes);
  return true;

discard_resizes:
  for (index = 0; index < output_count; index++) {
    leme_tags_discard_set_max(&resizes[index]);
  }
  free(resizes);
  return false;
}

void leme_config_launch_startup(struct leme_server *server) {
  size_t index;

  for (index = 0; index < server->config->startup_count; index++) {
    struct leme_command command = {
        .type = LEME_COMMAND_SPAWN,
        .argv = server->config->startup[index].argv,
    };
    leme_command_execute(server, &command);
  }
}
