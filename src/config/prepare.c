#include "config/prepare.h"

#include "config/config.h"
#include "config/internal.h"
#include "config/live-internal.h"
#include "config/live.h"
#include "core/server.h"
#include "desktop/owner.h"
#include "desktop/decoration.h"
#include "core/session_environment.h"
#include "desktop/desktop.h"
#include "desktop/menu.h"
#include "desktop/strip.h"
#include "input/input.h"
#include "input/public.h"
#include "output/output.h"
#include "protocols/desktop.h"
#include "public/server.h"
#include "render/render.h"
#ifdef LEME_HAVE_EFFECTS
#include "render/shader.h"
#endif
#include "shell/scratchpad.h"
#include "shell/special.h"
#include "shell/view.h"
#include "workspace/tag.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/log.h>

struct leme_config_reload {
  struct leme_config *next;
  struct leme_config *effective;
  struct wlr_xcursor_manager *cursor_manager;
  struct leme_tags_resize *resizes;
  size_t resize_count;
  struct xkb_keymap *keymap;
  struct leme_render_shaders *shaders;
  bool pointers_changed;
};

static bool leme_config_same_text(const char *first, const char *second) {
  if (first == NULL || second == NULL) {
    return first == second;
  }
  return strcmp(first, second) == 0;
}

static bool pointer_settings_equal(const struct leme_pointer_settings *a,
                                   const struct leme_pointer_settings *b) {
  if (a->fields != b->fields) {
    return false;
  }
  if ((a->fields & LEME_POINTER_PROFILE) && a->profile != b->profile) {
    return false;
  }
  if ((a->fields & LEME_POINTER_SPEED) && fabs(a->speed - b->speed) > 1e-9) {
    return false;
  }
  if ((a->fields & LEME_POINTER_NATURAL_SCROLL) &&
      a->natural_scroll != b->natural_scroll) {
    return false;
  }
  if ((a->fields & LEME_POINTER_LEFT_HANDED) &&
      a->left_handed != b->left_handed) {
    return false;
  }
  if ((a->fields & LEME_POINTER_TAP) && a->tap != b->tap) {
    return false;
  }
  if ((a->fields & LEME_POINTER_DISABLE_WHILE_TYPING) &&
      a->disable_while_typing != b->disable_while_typing) {
    return false;
  }
  if ((a->fields & LEME_POINTER_CLICK_METHOD) &&
      a->click_method != b->click_method) {
    return false;
  }
  if ((a->fields & LEME_POINTER_SCROLL_METHOD) &&
      a->scroll_method != b->scroll_method) {
    return false;
  }
  if ((a->fields & LEME_POINTER_SCROLL_BUTTON) &&
      a->scroll_button != b->scroll_button) {
    return false;
  }
  if ((a->fields & LEME_POINTER_MIDDLE_EMULATION) &&
      a->middle_emulation != b->middle_emulation) {
    return false;
  }
  if ((a->fields & LEME_POINTER_TAP_BUTTON_MAP) &&
      a->tap_button_map != b->tap_button_map) {
    return false;
  }
  if ((a->fields & LEME_POINTER_TAP_DRAG) && a->tap_drag != b->tap_drag) {
    return false;
  }
  if ((a->fields & LEME_POINTER_DRAG_LOCK) && a->drag_lock != b->drag_lock) {
    return false;
  }
  if ((a->fields & LEME_POINTER_DRAG_FINGERS) &&
      a->drag_fingers != b->drag_fingers) {
    return false;
  }
  if ((a->fields & LEME_POINTER_SCROLL_FACTOR) &&
      fabs(a->scroll_factor - b->scroll_factor) > 1e-9) {
    return false;
  }
  return true;
}

static bool pointer_rules_equal(const struct leme_config *a,
                                const struct leme_config *b) {
  if (a->pointer_rule_count != b->pointer_rule_count) {
    return false;
  }
  for (size_t i = 0; i < a->pointer_rule_count; ++i) {
    if (!leme_config_same_text(a->pointer_rules[i].name,
                               b->pointer_rules[i].name) ||
        !pointer_settings_equal(&a->pointer_rules[i].settings,
                                &b->pointer_rules[i].settings)) {
      return false;
    }
  }
  return true;
}

static bool leme_pointers_have_delta(const struct leme_server *server,
                                     const struct leme_config *next) {
  if (server == NULL || server->pointers.next == NULL ||
      wl_list_empty(&server->pointers) || server->config == NULL) {
    return false;
  }
  if (!pointer_settings_equal(&server->config->pointer_defaults,
                              &next->pointer_defaults) ||
      leme_config_swipe_fingers(server->config) !=
          leme_config_swipe_fingers(next)) {
    return true;
  }
  return !pointer_rules_equal(server->config, next);
}

static bool leme_keyboards_have_delta(const struct leme_server *server,
                                      const struct leme_config *next) {
  if (server == NULL || server->keyboards.next == NULL ||
      wl_list_empty(&server->keyboards)) {
    return false;
  }
  if (server->config == NULL) {
    return next->keyboard_layout_count > 0;
  }
  if (server->config->keyboard_layout_count != next->keyboard_layout_count) {
    return true;
  }
  for (size_t i = 0; i < next->keyboard_layout_count; ++i) {
    const struct leme_keyboard_layout *a = &next->keyboard_layouts[i];
    const struct leme_keyboard_layout *b = &server->config->keyboard_layouts[i];
    if (!leme_config_same_text(a->name, b->name) ||
        !leme_config_same_text(a->variant, b->variant)) {
      return true;
    }
  }
  if (server->config->keyboard_option_count != next->keyboard_option_count) {
    return true;
  }
  for (size_t i = 0; i < next->keyboard_option_count; ++i) {
    if (!leme_config_same_text(next->keyboard_options[i],
                               server->config->keyboard_options[i])) {
      return true;
    }
  }
  return false;
}

static enum leme_control_code
set_preflight_error(struct leme_control_error *error,
                    enum leme_control_code code, const char *msg) {
  if (error != NULL) {
    error->code = code;
    error->phase = LEME_CONTROL_PREFLIGHT;
    (void)snprintf(error->message, sizeof(error->message), "%.*s",
                   (int)sizeof(error->message) - 1, msg);
    (void)snprintf(error->expr_path, sizeof(error->expr_path), "/expr");
  }
  return code;
}

enum leme_control_code
leme_config_reload_prepare(struct leme_server *server, struct leme_config *next,
                           struct leme_config_reload **out,
                           struct leme_control_error *error) {
  if (server == NULL || next == NULL || out == NULL) {
    return set_preflight_error(error, LEME_CONTROL_INVALID_ARGUMENT,
                               "invalid reload arguments");
  }
  *out = NULL;

  char *val_err = NULL;
  if (!leme_config_validate(next, &val_err)) {
    char msg[256];
    (void)snprintf(msg, sizeof(msg), "%s",
                   val_err != NULL ? val_err : "invalid configuration");
    free(val_err);
    return set_preflight_error(error, LEME_CONTROL_INVALID_ARGUMENT, msg);
  }

  leme_config_keep_special_ids(next, server->config);

  if (!leme_output_test_config(server, next)) {
    return set_preflight_error(error, LEME_CONTROL_INVALID_ARGUMENT,
                               "output configuration rejected");
  }

  struct xkb_keymap *km = leme_input_compile_keymap(next);
  if (km == NULL) {
    return set_preflight_error(error, LEME_CONTROL_INVALID_ARGUMENT,
                               "invalid keyboard layout configuration");
  }
  if (!leme_keyboards_have_delta(server, next)) {
    xkb_keymap_unref(km);
    km = NULL;
  }

  struct leme_config_reload *plan = calloc(1, sizeof(*plan));
  if (plan == NULL) {
    xkb_keymap_unref(km);
    return set_preflight_error(error, LEME_CONTROL_OUT_OF_MEMORY,
                               "out of memory");
  }
  plan->next = next;
  plan->keymap = km;
  plan->pointers_changed = leme_pointers_have_delta(server, next);

  size_t output_count = 0;
  if (server->outputs.next != NULL) {
    struct leme_output *output;
    wl_list_for_each(output, &server->outputs, link) { output_count++; }
  }
  if (output_count > 0) {
    if (output_count > SIZE_MAX / sizeof(struct leme_tags_resize)) {
      plan->next = NULL;
      leme_config_reload_discard(&plan);
      return set_preflight_error(error, LEME_CONTROL_RESOURCE_LIMIT,
                                 "too many outputs");
    }
    struct leme_tags_resize *resizes = calloc(output_count, sizeof(*resizes));
    if (resizes == NULL) {
      plan->next = NULL;
      leme_config_reload_discard(&plan);
      return set_preflight_error(error, LEME_CONTROL_OUT_OF_MEMORY,
                                 "out of memory");
    }
    size_t index = 0;
    struct leme_output *output;
    wl_list_for_each(output, &server->outputs, link) {
      if (!leme_tags_can_set_max(leme_output_tags(output), next->max_tags)) {
        for (size_t k = 0; k < index; ++k) {
          leme_tags_discard_set_max(&resizes[k]);
        }
        free(resizes);
        plan->next = NULL;
        leme_config_reload_discard(&plan);
        char msg[256];
        (void)snprintf(msg, sizeof(msg),
                       "maximum is below a materialized tag on %s",
                       output->wlr_output->name);
        return set_preflight_error(error, LEME_CONTROL_INVALID_ARGUMENT, msg);
      }
      if (!leme_tags_prepare_set_max(leme_output_tags(output), next->max_tags,
                                     &resizes[index])) {
        for (size_t k = 0; k < index; ++k) {
          leme_tags_discard_set_max(&resizes[k]);
        }
        free(resizes);
        plan->next = NULL;
        leme_config_reload_discard(&plan);
        char msg[256];
        (void)snprintf(msg, sizeof(msg), "failed to prepare tag table on %s",
                       output->wlr_output->name);
        return set_preflight_error(error, LEME_CONTROL_OUT_OF_MEMORY, msg);
      }
      index++;
    }
    plan->resizes = resizes;
    plan->resize_count = output_count;
  }

  if (server->desktop != NULL &&
      (server->config == NULL ||
       server->config->cursor.size != next->cursor.size ||
       !leme_config_same_text(server->config->cursor.theme,
                              next->cursor.theme))) {
    plan->cursor_manager = leme_desktop_prepare_cursor_config(
        server, next->cursor.theme, next->cursor.size);
    if (plan->cursor_manager == NULL) {
      plan->next = NULL;
      leme_config_reload_discard(&plan);
      return set_preflight_error(error, LEME_CONTROL_RESOURCE_LIMIT,
                                 "cursor theme or size unavailable");
    }
  }

#ifdef LEME_HAVE_EFFECTS
  plan->shaders = leme_render_shaders_create(server, next);
#endif
  if (server->config_store != NULL) {
    enum leme_control_code copy_code =
        leme_config_effective_copy(next, &plan->effective, error);
    if (copy_code != LEME_CONTROL_OK) {
      plan->next = NULL;
      leme_config_reload_discard(&plan);
      return copy_code;
    }
  }

  *out = plan;
  return LEME_CONTROL_OK;
}

void leme_config_reload_commit(struct leme_server *server,
                               struct leme_config_reload *plan) {
  if (server == NULL || plan == NULL) {
    return;
  }

  leme_desk_owner_cancel(server);
  struct leme_config *old = server->config;
  struct leme_config *old_baseline = NULL;
  struct leme_config *next = plan->next;

  if (old != NULL && old->renderer != next->renderer) {
    wlr_log(WLR_INFO, "%s",
            "leme: style renderer changes apply at the next start");
  }
  if (plan->resizes != NULL) {
    for (size_t i = 0; i < plan->resize_count; ++i) {
      leme_tags_commit_set_max(&plan->resizes[i]);
    }
    free(plan->resizes);
    plan->resizes = NULL;
    plan->resize_count = 0;
  }
  leme_special_reconcile_config(server, old, next);

  if (server->outputs.next != NULL) {
    struct leme_output *output;
    wl_list_for_each(output, &server->outputs, link) {
      leme_tags_apply_settings(leme_output_tags(output), old, next);
    }
  }

  leme_scratchpad_reconcile_config(server, old, next);

  if (server->config_store != NULL) {
    old_baseline = server->config_store->baseline;
    server->config_store->baseline = next;
    server->config_store->effective = plan->effective;
    server->config = plan->effective;
    leme_config_store_clear_overrides(server->config_store);
  } else {
    server->config = next;
  }
  plan->next = NULL;
  plan->effective = NULL;
#ifdef LEME_HAVE_EFFECTS
  leme_render_shaders_destroy(server->shaders);
  server->shaders = plan->shaders;
  plan->shaders = NULL;
  leme_render_shader_apply_outputs(server);
#endif

  if (plan->keymap != NULL) {
    (void)leme_input_apply_keymap(server, plan->keymap);
    xkb_keymap_unref(plan->keymap);
    plan->keymap = NULL;
  }
  leme_public_server_config_changed(server);
  leme_input_public_keymap_committed(server);
  leme_input_apply_keyboard_repeat(server);

  if (plan->cursor_manager != NULL) {
    leme_session_environment_cursor(server);
    leme_desktop_commit_cursor_config(server, plan->cursor_manager);
    plan->cursor_manager = NULL;
  }

  if (!leme_output_apply_config(server, server->config, false)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: output configuration failed after reload; keeping the "
            "previous output layout");
  }
  if (server->outputs.next != NULL) {
    leme_output_apply_enabled(server, old, next);
  }
  leme_rotation_reload(server);
  if (plan->pointers_changed) {
    leme_input_apply_pointer_config(server, server->config);
  }
  leme_input_apply_touch_config(server);

  leme_input_replace_modes(server, next->modes, next->mode_count);
  leme_render_apply_fullscreen_coverage(server);
  leme_view_refresh_fullscreen(server);
  leme_desk_menu_close(server);
  leme_desk_frames_restyle(server);

  leme_view_refresh_begin(server);
  leme_view_arrange_instant(server);
  if (leme_output_focused(server) != NULL) {
    leme_render_refresh_views(server);
    leme_tags_refresh_visibility(leme_focused_tags(server));
  }
  leme_view_refresh_end(server);

  leme_desk_strip_refresh(server);
  if (!leme_desk_refresh(server)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: configuration reloaded, but desktop refresh failed");
  }

  if (old_baseline != NULL && old_baseline != old) {
    leme_config_destroy(old_baseline);
  }
  leme_config_destroy(old);
  leme_input_switches_sync(server);
}

void leme_config_reload_discard(struct leme_config_reload **plan_ptr) {
  if (plan_ptr == NULL || *plan_ptr == NULL) {
    return;
  }
  struct leme_config_reload *plan = *plan_ptr;
  *plan_ptr = NULL;

  if (plan->resizes != NULL) {
    for (size_t i = 0; i < plan->resize_count; ++i) {
      leme_tags_discard_set_max(&plan->resizes[i]);
    }
    free(plan->resizes);
  }
  if (plan->cursor_manager != NULL) {
    leme_desktop_discard_cursor_config(plan->cursor_manager);
  }
  if (plan->keymap != NULL) {
    xkb_keymap_unref(plan->keymap);
  }
#ifdef LEME_HAVE_EFFECTS
  leme_render_shaders_destroy(plan->shaders);
#endif
  if (plan->effective != NULL) {
    leme_config_destroy(plan->effective);
  }
  if (plan->next != NULL) {
    leme_config_destroy(plan->next);
  }
  free(plan);
}
