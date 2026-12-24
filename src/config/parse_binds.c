#include "config/parse-internal.h"

#include "config/config.h"
#include "config/internal.h"
#include "config/scfg.h"
#include "control/action.h"
#include "core/command.h"

#include <inttypes.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_keyboard.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static enum leme_edge_side leme_config_parse_edge_side(const char *name) {
  return strcasecmp(name, "left") == 0     ? LEME_EDGE_LEFT
         : strcasecmp(name, "right") == 0  ? LEME_EDGE_RIGHT
         : strcasecmp(name, "top") == 0    ? LEME_EDGE_TOP
         : strcasecmp(name, "bottom") == 0 ? LEME_EDGE_BOTTOM
                                           : LEME_EDGE_NONE;
}

static bool leme_config_parse_trigger(const char *text,
                                      struct leme_binding *binding) {
  char *copy = strdup(text);
  char *key;
  char *prefix;
  char *save = NULL;
  char *token;
  char *separator;
  bool valid = true;

  if (copy == NULL) {
    return false;
  }
  binding->modifiers = 0;
  binding->trigger = LEME_BINDING_KEY;
  binding->fingers = 0;
  binding->direction = LEME_GESTURE_NONE;
  binding->edge = LEME_EDGE_NONE;
  binding->half = LEME_EDGE_WHOLE;
  binding->source = LEME_SOURCE_ANY;
  binding->switch_kind = LEME_SWITCH_NONE;
  binding->switch_on = false;
  binding->button = 0;
  binding->held = 0;
  separator = strrchr(copy, '+');
  if (separator == NULL) {
    key = copy;
    prefix = NULL;
  } else {
    *separator = '\0';
    key = separator + 1;
    prefix = copy;
  }
  if (key[0] == '\0' || (prefix != NULL && (prefix[0] == '\0' ||
                                            prefix[strlen(prefix) - 1] == '+' ||
                                            strstr(prefix, "++") != NULL))) {
    valid = false;
  }
  for (token = prefix == NULL ? NULL : strtok_r(prefix, "+", &save);
       valid && token != NULL; token = strtok_r(NULL, "+", &save)) {
    uint32_t modifier;

    if (strncasecmp(token, "button:", 7) == 0) {
      valid = binding->held == 0 &&
              leme_config_button_find(token + 7, &binding->held);
      continue;
    }
    if (strcasecmp(token, "SUPER") == 0) {
      modifier = WLR_MODIFIER_LOGO;
    } else if (strcasecmp(token, "ALT") == 0) {
      modifier = WLR_MODIFIER_ALT;
    } else if (strcasecmp(token, "CTRL") == 0 ||
               strcasecmp(token, "CONTROL") == 0) {
      modifier = WLR_MODIFIER_CTRL;
    } else if (strcasecmp(token, "SHIFT") == 0) {
      modifier = WLR_MODIFIER_SHIFT;
    } else {
      valid = false;
      break;
    }
    if ((binding->modifiers & modifier) != 0) {
      valid = false;
      break;
    }
    binding->modifiers |= modifier;
  }
  binding->keysym = XKB_KEY_NoSymbol;
  char *gesture = NULL;
  if (strncasecmp(key, "touch:", 6) == 0) {
    binding->source = LEME_SOURCE_TOUCH;
    key += 6;
  } else if (strncasecmp(key, "pad:", 4) == 0) {
    binding->source = LEME_SOURCE_PAD;
    key += 4;
  }
  if (strncasecmp(key, "swipe:", 6) == 0) {
    binding->trigger = LEME_BINDING_SWIPE;
    gesture = key + 6;
  } else if (strncasecmp(key, "pinch:", 6) == 0) {
    binding->trigger = LEME_BINDING_PINCH;
    gesture = key + 6;
  } else if (strncasecmp(key, "hold:", 5) == 0) {
    binding->trigger = LEME_BINDING_HOLD;
    gesture = key + 5;
  } else if (strncasecmp(key, "edge:", 5) == 0) {
    binding->trigger = LEME_BINDING_EDGE;
    gesture = key + 5;
  } else if (strncasecmp(key, "switch:", 7) == 0) {
    binding->trigger = LEME_BINDING_SWITCH;
    gesture = key + 7;
  } else if (strncasecmp(key, "scroll:", 7) == 0) {
    binding->trigger = LEME_BINDING_SCROLL;
    gesture = key + 7;
  } else if (strncasecmp(key, "screen:", 7) == 0) {
    binding->trigger = LEME_BINDING_SCREEN;
    gesture = key + 7;
  } else if (strncasecmp(key, "button:", 7) == 0) {
    binding->trigger = LEME_BINDING_BUTTON;
    gesture = key + 7;
  } else if (strncasecmp(key, "drag:", 5) == 0) {
    binding->trigger = LEME_BINDING_BUTTON;
    gesture = key + 5;
  }
  valid =
      valid && (binding->held == 0 || binding->trigger == LEME_BINDING_SCROLL ||
                binding->trigger == LEME_BINDING_BUTTON);
  if (binding->source != LEME_SOURCE_ANY &&
      binding->trigger != LEME_BINDING_SWIPE &&
      binding->trigger != LEME_BINDING_PINCH &&
      binding->trigger != LEME_BINDING_HOLD) {
    free(copy);
    return false;
  }
  if (gesture == NULL) {
    binding->keysym =
        valid ? xkb_keysym_from_name(key, XKB_KEYSYM_CASE_INSENSITIVE)
              : XKB_KEY_NoSymbol;
    valid = valid && binding->keysym != XKB_KEY_NoSymbol;
    free(copy);
    return valid;
  }
  char *direction = strchr(gesture, ':');
  if (direction != NULL) {
    *direction = '\0';
    direction++;
  }
  if (binding->trigger == LEME_BINDING_SWITCH) {
    binding->switch_kind = strcasecmp(gesture, "lid") == 0 ? LEME_SWITCH_LID
                           : strcasecmp(gesture, "tablet") == 0
                               ? LEME_SWITCH_TABLET
                               : LEME_SWITCH_NONE;
    binding->switch_on = direction != NULL && strcasecmp(direction, "on") == 0;
    valid = valid && binding->modifiers == 0 &&
            binding->switch_kind != LEME_SWITCH_NONE && direction != NULL &&
            (binding->switch_on || strcasecmp(direction, "off") == 0);
    free(copy);
    return valid;
  }
  if (binding->trigger == LEME_BINDING_SCREEN) {
    binding->fingers = 1;
    binding->edge = leme_config_parse_edge_side(gesture);
    const bool flat =
        binding->edge == LEME_EDGE_TOP || binding->edge == LEME_EDGE_BOTTOM;
    if (direction != NULL) {
      binding->half = strcasecmp(direction, flat ? "left" : "top") == 0
                          ? LEME_EDGE_FIRST
                      : strcasecmp(direction, flat ? "right" : "bottom") == 0
                          ? LEME_EDGE_SECOND
                          : LEME_EDGE_WHOLE;
    }
    valid = valid && binding->edge != LEME_EDGE_NONE &&
            (direction == NULL || binding->half != LEME_EDGE_WHOLE);
    free(copy);
    return valid;
  }
  if (binding->trigger == LEME_BINDING_SCROLL) {
    valid = valid && direction == NULL;
    direction = gesture;
  } else if (binding->trigger == LEME_BINDING_BUTTON) {
    const bool drag = strncasecmp(key, "drag:", 5) == 0;

    valid = valid && drag == (direction != NULL) &&
            leme_config_button_find(gesture, &binding->button) &&
            binding->held != binding->button;
    leme_input_button_pair(&binding->held, &binding->button);
  } else if (binding->trigger == LEME_BINDING_EDGE) {
    binding->fingers = 1;
    binding->edge = leme_config_parse_edge_side(gesture);
    valid = valid && binding->edge != LEME_EDGE_NONE;
  } else {
    const uint32_t least = binding->trigger == LEME_BINDING_SWIPE   ? 3
                           : binding->trigger == LEME_BINDING_PINCH ? 2
                                                                    : 1;
    valid =
        valid && gesture[0] >= '1' && gesture[0] <= '5' && gesture[1] == '\0';
    if (valid) {
      binding->fingers = (uint32_t)(gesture[0] - '0');
      valid = binding->fingers >= least;
    }
  }
  if (direction != NULL) {
    if (strcasecmp(direction, "up") == 0) {
      binding->direction = LEME_GESTURE_UP;
    } else if (strcasecmp(direction, "down") == 0) {
      binding->direction = LEME_GESTURE_DOWN;
    } else if (strcasecmp(direction, "left") == 0) {
      binding->direction = LEME_GESTURE_LEFT;
    } else if (strcasecmp(direction, "right") == 0) {
      binding->direction = LEME_GESTURE_RIGHT;
    } else if (strcasecmp(direction, "in") == 0) {
      binding->direction = LEME_GESTURE_IN;
    } else if (strcasecmp(direction, "out") == 0) {
      binding->direction = LEME_GESTURE_OUT;
    } else if (strcasecmp(direction, "begin") == 0) {
      binding->direction = LEME_GESTURE_BEGIN;
    } else {
      valid = false;
    }
  }
  switch (binding->trigger) {
  case LEME_BINDING_SWIPE:
  case LEME_BINDING_BUTTON:
    valid = valid && binding->direction != LEME_GESTURE_IN &&
            binding->direction != LEME_GESTURE_OUT &&
            binding->direction != LEME_GESTURE_BEGIN;
    break;
  case LEME_BINDING_PINCH:
    valid = valid && (binding->direction == LEME_GESTURE_NONE ||
                      binding->direction == LEME_GESTURE_IN ||
                      binding->direction == LEME_GESTURE_OUT);
    break;
  case LEME_BINDING_HOLD:
    valid = valid &&
            (direction == NULL || binding->direction == LEME_GESTURE_BEGIN);
    break;
  case LEME_BINDING_EDGE:
    valid = valid &&
            (binding->edge == LEME_EDGE_LEFT || binding->edge == LEME_EDGE_RIGHT
                 ? binding->direction == LEME_GESTURE_UP ||
                       binding->direction == LEME_GESTURE_DOWN
                 : binding->direction == LEME_GESTURE_LEFT ||
                       binding->direction == LEME_GESTURE_RIGHT);
    break;
  case LEME_BINDING_SCROLL:
    valid = valid && (binding->direction == LEME_GESTURE_UP ||
                      binding->direction == LEME_GESTURE_DOWN ||
                      binding->direction == LEME_GESTURE_LEFT ||
                      binding->direction == LEME_GESTURE_RIGHT);
    break;
  case LEME_BINDING_KEY:
  case LEME_BINDING_SWITCH:
  case LEME_BINDING_SCREEN:
    break;
  }
  free(copy);
  return valid;
}

bool leme_config_bindings_overlap(const struct leme_binding *first,
                                  const struct leme_binding *second) {
  if (first->trigger != second->trigger ||
      first->modifiers != second->modifiers) {
    return false;
  }
  if (first->trigger == LEME_BINDING_KEY) {
    return first->keysym == second->keysym;
  }
  if (first->trigger == LEME_BINDING_SWITCH) {
    return first->switch_kind == second->switch_kind &&
           first->switch_on == second->switch_on;
  }
  if (first->button != second->button || first->held != second->held) {
    return false;
  }
  if (first->trigger == LEME_BINDING_BUTTON) {
    return first->direction == second->direction;
  }
  return first->fingers == second->fingers && first->edge == second->edge &&
         first->half == second->half && first->source == second->source &&
         (first->direction == second->direction ||
          first->direction == LEME_GESTURE_NONE ||
          second->direction == LEME_GESTURE_NONE);
}

static bool leme_config_button_grabs(const struct leme_binding *grab,
                                     const struct leme_binding *other) {
  return grab->trigger == LEME_BINDING_BUTTON &&
         (grab->command.type == LEME_COMMAND_GESTURE_MOVE ||
          grab->command.type == LEME_COMMAND_GESTURE_RESIZE) &&
         grab->modifiers == other->modifiers &&
         (grab->held == 0
              ? leme_input_button_held_back(other, grab->button)
              : other->trigger == LEME_BINDING_BUTTON &&
                    other->button == grab->button && other->held == grab->held);
}

static size_t
leme_config_title_params(const struct leme_scfg_directive *entry) {
  return entry->params_len >= 2 && strcmp(entry->params[0], "title") == 0 ? 2
                                                                          : 0;
}

static bool leme_config_parse_command(struct leme_binding *binding,
                                      const struct leme_scfg_directive *entry,
                                      char **error) {
  const size_t first = leme_config_title_params(entry);

  if ((first == 0 && entry->params_len > 0 &&
       strcmp(entry->params[0], "title") == 0) ||
      (first == 2 && entry->params[1][0] == '\0')) {
    leme_config_set_error(error, "%s", "title requires text");
    return false;
  }
  const size_t skip =
      first +
      (entry->params_len > first && strcmp(entry->params[first], "repeat") == 0
           ? 1
           : 0);

  if (entry->params_len == skip) {
    leme_config_set_error(error, "%s", "binding requires a command");
    return false;
  }
  binding->repeat = skip > first;
  if (!leme_command_parse(&binding->command, entry->params + skip,
                          entry->params_len - skip, error)) {
    return false;
  }
  if (!leme_config_check_command(&binding->command, error)) {
    leme_command_finish(&binding->command);
    return false;
  }
  if (first == 2) {
    binding->title = strdup(entry->params[1]);
    if (binding->title == NULL) {
      leme_command_finish(&binding->command);
      leme_config_set_error(error, "%s", "out of memory");
      return false;
    }
  }
  return true;
}

bool leme_config_check_command(const struct leme_command *command,
                               char **error) {
  if (command->type != LEME_COMMAND_ACT) {
    return true;
  }
  struct leme_control_error failure = {0};
  const enum leme_control_code code = leme_control_check_act(
      (struct leme_public_text){command->text, strlen(command->text)},
      &failure);
  if (code == LEME_CONTROL_OK) {
    return true;
  }
  const char *message = failure.message[0] != '\0'
                            ? failure.message
                            : leme_control_code_to_string(code);
  if (failure.has_byte_offset) {
    leme_config_set_error(error, "act: %s at byte %zu", message,
                          failure.byte_offset);
  } else {
    leme_config_set_error(error, "act: %s", message);
  }
  return false;
}

static struct leme_bind_group *
leme_bind_scope_find(struct leme_bind_scope *scope, const char *name) {
  size_t index;

  for (index = 0; index < scope->count; index++) {
    if (strcmp(scope->groups[index].name, name) == 0) {
      return &scope->groups[index];
    }
  }
  return NULL;
}

static bool leme_bind_group_add_inherit(struct leme_bind_group *group,
                                        const char *name, const char *path,
                                        int lineno, char **error) {
  char **names =
      realloc(group->inherits, (group->inherit_count + 1) * sizeof(*names));

  if (names == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, lineno);
    return false;
  }
  group->inherits = names;
  group->inherits[group->inherit_count] = strdup(name);
  if (group->inherits[group->inherit_count] == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, lineno);
    return false;
  }
  group->inherit_count++;
  return true;
}

bool leme_config_parse_bind_block(struct leme_config *config,
                                  struct leme_bind_scope *scope,
                                  const struct leme_scfg_directive *directive,
                                  bool is_mode, const char *path,
                                  char **error) {
  struct leme_bind_group *groups;
  struct leme_bind_group *group;
  size_t index;
  bool seen_escape_exits = false;
  bool seen_oneshot = false;

  if (directive->params_len != 1) {
    leme_config_set_error(error, "%s:%d: %s requires one name", path,
                          directive->lineno, directive->name);
    return false;
  }
  if (leme_bind_scope_find(scope, directive->params[0]) != NULL) {
    leme_config_set_error(error, "%s:%d: duplicate binding block name %s", path,
                          directive->lineno, directive->params[0]);
    return false;
  }
  groups = realloc(scope->groups, (scope->count + 1) * sizeof(*groups));
  if (groups == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path,
                          directive->lineno);
    return false;
  }
  scope->groups = groups;
  group = &scope->groups[scope->count];
  *group = (struct leme_bind_group){0};
  group->is_mode = is_mode;
  group->escape_exits = true;
  group->lineno = directive->lineno;
  group->name = strdup(directive->params[0]);
  if (group->name == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path,
                          directive->lineno);
    return false;
  }
  scope->count++;

  const struct leme_scfg_directive **binding_directives = NULL;

  for (index = 0; index < directive->children.directives_len; index++) {
    const struct leme_scfg_directive *entry =
        &directive->children.directives[index];
    const struct leme_scfg_directive **dirs;
    struct leme_binding *bindings;
    struct leme_binding *binding;
    size_t previous;
    bool duplicate = false;

    if (entry->children.directives_len != 0) {
      if (!leme_config_reject(config, entry, -1,
                              "binding cannot contain a block")) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    if (strcmp(entry->name, "inherit") == 0) {
      if (entry->params_len != 1) {
        if (!leme_config_reject(config, entry, 0,
                                "inherit requires one bind group name")) {
          free(binding_directives);
          return false;
        }
        continue;
      }
      if (!leme_bind_group_add_inherit(group, entry->params[0], path,
                                       entry->lineno, error)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    if (strcmp(entry->name, "escape_exits") == 0) {
      if (!is_mode) {
        if (!leme_config_reject(config, entry, -1,
                                "escape_exits belongs to a binds block, "
                                "not a bind_group")) {
          free(binding_directives);
          return false;
        }
        continue;
      }
      if (seen_escape_exits || entry->params_len != 1) {
        if (!leme_config_reject(
                config, entry, -1,
                "escape_exits takes one value and may appear once")) {
          free(binding_directives);
          return false;
        }
        continue;
      }
      if (strcmp(entry->params[0], "true") == 0) {
        group->escape_exits = true;
      } else if (strcmp(entry->params[0], "false") == 0) {
        group->escape_exits = false;
      } else {
        if (!leme_config_reject(config, entry, 0,
                                "escape_exits must be true or false")) {
          free(binding_directives);
          return false;
        }
        continue;
      }
      seen_escape_exits = true;
      continue;
    }
    if (strcmp(entry->name, "oneshot") == 0) {
      const char *problem = NULL;

      if (!is_mode) {
        problem = "oneshot belongs to a binds block, not a bind_group";
      } else if (seen_oneshot || entry->params_len != 1) {
        problem = "oneshot takes one value and may appear once";
      } else if (strcmp(group->name, "common") == 0) {
        problem = "oneshot cannot be set on common";
      } else if (strcmp(entry->params[0], "true") == 0) {
        group->oneshot = true;
      } else if (strcmp(entry->params[0], "false") != 0) {
        problem = "oneshot must be true or false";
      }
      if (problem != NULL) {
        if (!leme_config_reject(config, entry, -1, problem)) {
          free(binding_directives);
          return false;
        }
        continue;
      }
      seen_oneshot = true;
      continue;
    }
    bindings = realloc(group->bindings,
                       (group->binding_count + 1) * sizeof(*bindings));
    if (bindings == NULL) {
      free(binding_directives);
      leme_config_set_error(error, "%s:%d: out of memory", path, entry->lineno);
      return false;
    }
    group->bindings = bindings;
    dirs =
        realloc(binding_directives, (group->binding_count + 1) * sizeof(*dirs));
    if (dirs == NULL) {
      free(binding_directives);
      leme_config_set_error(error, "%s:%d: out of memory", path, entry->lineno);
      return false;
    }
    binding_directives = dirs;
    binding = &group->bindings[group->binding_count];
    *binding = (struct leme_binding){0};
    binding->lineno = entry->lineno;
    if (!leme_config_parse_trigger(entry->name, binding)) {
      const char *what = "key specification";
      struct leme_reject_extra extra = {0};
      if (binding->trigger == LEME_BINDING_SWITCH &&
          binding->source == LEME_SOURCE_ANY) {
        what = "switch";
        extra.help = binding->modifiers != 0
                         ? "switch bindings take no modifiers"
                         : "switches are switch:lid and switch:tablet, each "
                           "with on or off";
      } else if (strstr(entry->name, "button:") != NULL ||
                 strstr(entry->name, "drag:") != NULL) {
        what = "mouse binding";
        extra.help =
            "a click is button:NAME and a drag is drag:NAME:DIR, with up, "
            "down, left or right; names are left, right, middle, side, extra, "
            "forward, back, task or a number from 272 to 287; button:NAME+ in "
            "front of a button, drag or scroll means held";
      } else if (binding->trigger != LEME_BINDING_KEY ||
                 binding->source != LEME_SOURCE_ANY) {
        what = "gesture";
        extra.help =
            "gestures are swipe:3-5 with up, down, left or right, "
            "pinch:2-5 with in or out, hold:1-5 or hold:1-5:begin, edge:left or "
            "edge:right with up or down, edge:top or "
            "edge:bottom with left or right, scroll with up, down, left "
            "or right, and screen:top, screen:bottom, screen:left or "
            "screen:right with an optional half; touch: or pad: in front of "
            "swipe, pinch and hold limits them to that device";
      }
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "invalid %s %s", what, entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    if ((binding->held != 0 ? binding->held : binding->button) == BTN_LEFT &&
        binding->modifiers == 0) {
      const struct leme_reject_extra extra = {
          .help = "add a modifier; plain left clicks belong to apps"};
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "%s would take every left click",
                                       entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    const bool stepped = (binding->trigger == LEME_BINDING_SWIPE ||
                          binding->trigger == LEME_BINDING_BUTTON) &&
                         binding->direction != LEME_GESTURE_NONE;
    const size_t first = leme_config_title_params(entry);
    if (binding->trigger != LEME_BINDING_KEY && !stepped &&
        entry->params_len > first &&
        strcmp(entry->params[first], "repeat") == 0) {
      if (!leme_config_reject(
              config, entry, (int)first,
              "repeat only works on keys, drags and swipes with a "
              "direction")) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    const uint32_t swipe_fingers = config->gestures.workspace_switch.fingers;
    if (binding->trigger == LEME_BINDING_SWIPE && swipe_fingers != 0 &&
        binding->fingers == swipe_fingers && binding->modifiers == 0 &&
        binding->direction != LEME_GESTURE_UP &&
        binding->direction != LEME_GESTURE_DOWN) {
      char help[96];
      (void)snprintf(help, sizeof(help),
                     "the tag swipe uses %" PRIu32
                     "-finger left and right swipes; add a modifier to bind "
                     "them",
                     swipe_fingers);
      const struct leme_reject_extra extra = {.help = help};
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "%s overlaps the tag swipe",
                                       entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    const uint32_t swipe_button = config->gestures.workspace_switch.button;
    const bool swipe_drag = binding->trigger == LEME_BINDING_BUTTON &&
                            binding->held == 0 && binding->modifiers == 0 &&
                            binding->button == swipe_button;
    if (swipe_drag && (binding->direction == LEME_GESTURE_LEFT ||
                       binding->direction == LEME_GESTURE_RIGHT)) {
      const struct leme_reject_extra extra = {
          .help = "workspace_switch uses this button for left and right drags; "
                  "add a modifier to bind them"};
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "%s overlaps the tag drag",
                                       entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    for (previous = 0; previous < group->binding_count; previous++) {
      if (leme_config_bindings_overlap(&group->bindings[previous], binding)) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) {
      const struct leme_reject_extra extra = {
          .secondary = binding_directives[previous],
          .secondary_label = "first defined here",
      };
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "duplicate binding %s", entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    if (!leme_config_parse_command(binding, entry, error)) {
      const bool kept = leme_config_reject(
          config, entry, 0, "invalid command for %s: %s", entry->name,
          *error != NULL ? *error : "invalid command");

      free(*error);
      *error = NULL;
      if (!kept) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    const int repeat_param = binding->title != NULL ? 2 : 0;
    const int command_param = repeat_param + (binding->repeat ? 1 : 0);
    const struct leme_command_spec *spec =
        leme_command_spec(binding->command.type);
    const bool gesture_command =
        (spec->flags & LEME_COMMAND_FLAG_GESTURE_ONLY) != 0;
    const bool pinch = binding->trigger == LEME_BINDING_PINCH;
    const bool zoom = binding->command.type == LEME_COMMAND_GESTURE_ZOOM;
    const bool free_gesture =
        (pinch || binding->trigger == LEME_BINDING_SWIPE) &&
        binding->direction == LEME_GESTURE_NONE;
    const bool click = binding->trigger == LEME_BINDING_BUTTON &&
                       binding->direction == LEME_GESTURE_NONE && !zoom;
    if (!click && (gesture_command != free_gesture ||
                   (gesture_command && zoom != pinch))) {
      leme_command_finish(&binding->command);
      free(binding->title);
      const bool kept =
          gesture_command
              ? leme_config_reject(
                    config, entry, command_param,
                    "%s only works on a %s binding without a direction",
                    spec->name, zoom ? "pinch" : "swipe or button")
              : leme_config_reject(
                    config, entry, -1,
                    "%s needs %s; other commands need a direction", entry->name,
                    pinch ? "gesture_zoom" : "gesture_move or gesture_resize");
      if (!kept) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    if (binding->command.type == LEME_COMMAND_PASS &&
        (binding->trigger != LEME_BINDING_KEY || binding->repeat)) {
      const struct leme_reject_extra extra = {
          .help = "a held key already repeats in the app that gets it"};
      const bool kept =
          binding->repeat
              ? leme_config_reject_detailed(config, entry, repeat_param, &extra,
                                            "%s", "pass cannot repeat")
              : leme_config_reject(config, entry, command_param,
                                   "pass only works on key bindings");

      leme_command_finish(&binding->command);
      free(binding->title);
      if (!kept) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    for (previous = 0; previous < group->binding_count; previous++) {
      if (leme_config_button_grabs(&group->bindings[previous], binding) ||
          leme_config_button_grabs(binding, &group->bindings[previous])) {
        break;
      }
    }
    if ((gesture_command && swipe_drag) || previous < group->binding_count) {
      const struct leme_reject_extra extra = {
          .help = "gesture_move and gesture_resize start on press, so the "
                  "button can't also be dragged in a direction or held",
          .secondary = previous < group->binding_count
                           ? binding_directives[previous]
                           : NULL,
          .secondary_label = "other use of the button",
      };
      leme_command_finish(&binding->command);
      free(binding->title);
      if (!leme_config_reject_detailed(config, entry, -1, &extra,
                                       "%s can't share its button",
                                       entry->name)) {
        free(binding_directives);
        return false;
      }
      continue;
    }
    binding_directives[group->binding_count] = entry;
    group->binding_count++;
  }
  free(binding_directives);
  return true;
}

static bool leme_bind_group_append(struct leme_bind_group *group,
                                   const struct leme_binding *binding,
                                   const char *origin, const char *path,
                                   char **error) {
  const struct leme_binding **resolved;
  const char **origins;
  size_t index;

  for (index = 0; index < group->resolved_count; index++) {
    if (!leme_config_bindings_overlap(group->resolved[index], binding)) {
      continue;
    }
    if (group->origin[index] == origin) {
      return true;
    }
    if (origin != group->name ||
        group->resolved[index]->direction != binding->direction) {
      leme_config_set_error(
          error, "%s:%d: groups %s and %s both bind the same key in %s", path,
          group->lineno, group->origin[index], origin, group->name);
      return false;
    }
    group->resolved[index] = binding;
    group->origin[index] = origin;
    return true;
  }
  resolved =
      realloc(group->resolved, (group->resolved_count + 1) * sizeof(*resolved));
  if (resolved == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
    return false;
  }
  group->resolved = resolved;
  origins =
      realloc(group->origin, (group->resolved_count + 1) * sizeof(*origins));
  if (origins == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
    return false;
  }
  group->origin = origins;
  group->resolved[group->resolved_count] = binding;
  group->origin[group->resolved_count] = origin;
  group->resolved_count++;
  return true;
}

static bool leme_bind_group_resolve(struct leme_bind_scope *scope,
                                    struct leme_bind_group *group,
                                    const char *path, char **error) {
  size_t index;
  size_t entry;

  if (group->state == LEME_BIND_RESOLVED) {
    return true;
  }
  if (group->state == LEME_BIND_RESOLVING) {
    leme_config_set_error(error, "%s:%d: bind group %s inherits itself", path,
                          group->lineno, group->name);
    return false;
  }
  group->state = LEME_BIND_RESOLVING;
  for (index = 0; index < group->inherit_count; index++) {
    struct leme_bind_group *parent =
        leme_bind_scope_find(scope, group->inherits[index]);

    if (parent == NULL) {
      leme_config_set_error(error, "%s:%d: %s inherits unknown bind group %s",
                            path, group->lineno, group->name,
                            group->inherits[index]);
      return false;
    }
    if (parent->is_mode) {
      leme_config_set_error(error,
                            "%s:%d: %s is a binding mode, not a bind group",
                            path, group->lineno, parent->name);
      return false;
    }
    if (parent->state == LEME_BIND_RESOLVING) {
      leme_config_set_error(
          error,
          parent == group
              ? "%s:%d: bind group %s inherits itself"
              : "%s:%d: bind groups %s and %s form an inheritance cycle",
          path, group->lineno, group->name, parent->name);
      return false;
    }
    if (!leme_bind_group_resolve(scope, parent, path, error)) {
      return false;
    }
    for (entry = 0; entry < parent->resolved_count; entry++) {
      if (!leme_bind_group_append(group, parent->resolved[entry],
                                  parent->origin[entry], path, error)) {
        return false;
      }
    }
  }
  for (index = 0; index < group->binding_count; index++) {
    if (!leme_bind_group_append(group, &group->bindings[index], group->name,
                                path, error)) {
      return false;
    }
  }
  group->state = LEME_BIND_RESOLVED;
  return true;
}

static bool leme_config_materialize_mode(struct leme_config *config,
                                         const struct leme_bind_group *group,
                                         const char *path, char **error) {
  struct leme_mode *modes;
  struct leme_mode *mode;
  size_t index;
  bool has_exit = false;

  modes = realloc(config->modes, (config->mode_count + 1) * sizeof(*modes));
  if (modes == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
    return false;
  }
  config->modes = modes;
  mode = &config->modes[config->mode_count];
  *mode = (struct leme_mode){0};
  mode->escape_exits = group->escape_exits;
  mode->oneshot = group->oneshot;
  mode->name = strdup(group->name);
  if (mode->name == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
    return false;
  }
  config->mode_count++;
  if (group->resolved_count == 0) {
    return true;
  }
  mode->bindings = calloc(group->resolved_count, sizeof(*mode->bindings));
  if (mode->bindings == NULL) {
    leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
    return false;
  }
  for (index = 0; index < group->resolved_count; index++) {
    const struct leme_binding *source = group->resolved[index];

    mode->bindings[index].modifiers = source->modifiers;
    mode->bindings[index].keysym = source->keysym;
    mode->bindings[index].trigger = source->trigger;
    mode->bindings[index].fingers = source->fingers;
    mode->bindings[index].direction = source->direction;
    mode->bindings[index].edge = source->edge;
    mode->bindings[index].half = source->half;
    mode->bindings[index].source = source->source;
    mode->bindings[index].switch_kind = source->switch_kind;
    mode->bindings[index].switch_on = source->switch_on;
    mode->bindings[index].button = source->button;
    mode->bindings[index].held = source->held;
    mode->bindings[index].lineno = source->lineno;
    mode->bindings[index].repeat = source->repeat;
    if (source->title != NULL) {
      mode->bindings[index].title = strdup(source->title);
      if (mode->bindings[index].title == NULL) {
        leme_config_set_error(error, "%s:%d: out of memory", path,
                              group->lineno);
        return false;
      }
    }
    if (!leme_config_copy_command(&mode->bindings[index].command,
                                  &source->command)) {
      free(mode->bindings[index].title);
      leme_config_set_error(error, "%s:%d: out of memory", path, group->lineno);
      return false;
    }
    mode->binding_count++;
    if (source->command.type == LEME_COMMAND_SET_MODE) {
      has_exit = true;
    }
  }
  if (!mode->escape_exits && !mode->oneshot && !has_exit) {
    leme_config_set_error(
        error, "%s:%d: mode %s keeps Escape but binds no mode command", path,
        group->lineno, mode->name);
    return false;
  }
  return true;
}

bool leme_config_resolve_binds(struct leme_config *config,
                               struct leme_bind_scope *scope, const char *path,
                               char **error) {
  size_t index;

  for (index = 0; index < scope->count; index++) {
    if (!scope->groups[index].is_mode) {
      continue;
    }
    if (!leme_bind_group_resolve(scope, &scope->groups[index], path, error)) {
      return false;
    }
    if (!leme_config_materialize_mode(config, &scope->groups[index], path,
                                      error)) {
      return false;
    }
  }
  for (index = 0; index < config->mode_count; index++) {
    if (strcmp(config->modes[index].name, "overview") == 0) {
      return true;
    }
  }
  if (!leme_config_add_overview_mode(config)) {
    leme_config_set_error(error, "%s:1: out of memory", path);
    return false;
  }
  return true;
}

void leme_bind_scope_finish(struct leme_bind_scope *scope) {
  size_t index;

  for (index = 0; index < scope->count; index++) {
    struct leme_bind_group *group = &scope->groups[index];
    size_t entry;

    for (entry = 0; entry < group->binding_count; entry++) {
      leme_config_finish_command(&group->bindings[entry].command);
      free(group->bindings[entry].title);
    }
    for (entry = 0; entry < group->inherit_count; entry++) {
      free(group->inherits[entry]);
    }
    free(group->bindings);
    free(group->inherits);
    free(group->resolved);
    free(group->origin);
    free(group->name);
  }
  free(scope->groups);
  *scope = (struct leme_bind_scope){0};
}

bool leme_config_drop_invalid_binds(struct leme_config *config) {
  size_t mode_index;

  for (mode_index = 0; mode_index < config->mode_count; mode_index++) {
    struct leme_mode *mode = &config->modes[mode_index];
    size_t index = 0;

    while (index < mode->binding_count) {
      struct leme_binding *binding = &mode->bindings[index];

      if (leme_config_validate_command(config, &binding->command)) {
        index++;
        continue;
      }
      if (!leme_diagnostics_add(
              &config->diagnostics, binding->lineno,
              "binding in mode %s refers to something undefined", mode->name)) {
        return false;
      }
      leme_config_finish_command(&binding->command);
      free(binding->title);
      memmove(binding, binding + 1,
              (mode->binding_count - index - 1) * sizeof(*binding));
      mode->binding_count--;
    }
  }
  return true;
}
