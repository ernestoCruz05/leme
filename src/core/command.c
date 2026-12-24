#include "core/command.h"
#include "core/process.h"

#include "config/config.h"
#include "config/prepare.h"
#include "input/input.h"
#include "desktop/desktop.h"
#include "desktop/menu.h"
#include "desktop/target.h"
#include "core/server.h"
#include "mini/mini.h"
#include "output/output.h"
#include "overview/overview.h"
#include "workspace/tag.h"
#include "shell/scratchpad.h"
#include "shell/special.h"
#include "shell/sticky.h"
#include "shell/view.h"
#include "shell/container.h"
#include "shell/control.h"
#include "shell/xwayland.h"
#include "protocols/input.h"
#include "protocols/session.h"
#include "protocols/toplevel.h"
#include "render/workspace_transition.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/util/log.h>

#include "config/internal.h"

static bool leme_command_warp_cursor(const struct leme_server *server) {
  return server->config == NULL || server->config->output_policy.warp_cursor;
}

static struct leme_output *
leme_command_resolve_output(struct leme_server *server,
                            const struct leme_command *command) {
  if (command->has_direction) {
    return leme_output_adjacent(server, leme_output_focused(server),
                                command->direction);
  }
  return leme_output_by_name(server, command->text);
}

static void leme_command_refresh_tag(struct leme_server *server) {
  leme_view_refresh_tag_focus(server);
}

static bool leme_command_reload(struct leme_server *server) {
  const char *path = leme_config_path();
  struct leme_config *next;
  char *error = NULL;

  if (path == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: cannot resolve configuration path");
    return false;
  }
  next = leme_config_load(path, &error);
  if (next == NULL) {
    wlr_log(WLR_ERROR, "leme: reload failed: %s",
            error == NULL ? "unknown error" : error);
    free(error);
    return false;
  }
  free(error);

  struct leme_config_reload *plan = NULL;
  struct leme_control_error err = {0};
  enum leme_control_code code =
      leme_config_reload_prepare(server, next, &plan, &err);
  if (code != LEME_CONTROL_OK) {
    wlr_log(WLR_ERROR, "leme: reload failed: %s", err.message);
    leme_config_destroy(next);
    return false;
  }
  leme_config_reload_commit(server, plan);
  leme_config_reload_discard(&plan);
  wlr_log(WLR_INFO, "leme: reloaded %s", path);
  leme_server_report_diagnostics(server);
  return true;
}

static bool leme_command_place(struct leme_view *view,
                               const struct leme_command *command) {
  struct leme_container *container = view->container;
  const enum leme_view_placement current =
      container != NULL ? container->placement.kind : view->placement.kind;
  const enum leme_view_placement next =
      command->type == LEME_COMMAND_SNAP
          ? leme_placement_snap(current, command->direction)
          : command->placement;
  return container != NULL ? leme_container_set_placement(container, next)
                           : leme_view_set_placement(view, next);
}

static bool leme_command_window_menu(struct leme_server *server,
                                     const struct leme_view *view) {
  const struct leme_container *container = view->container;
  const struct leme_desk_target target =
      container != NULL
          ? (struct leme_desk_target){LEME_DESK_TARGET_CONTAINER, container->id}
          : (struct leme_desk_target){LEME_DESK_TARGET_VIEW,
                                      view->public_meta.id};
  const struct leme_box box = container != NULL ? container->box : view->box;
  return !view->fullscreen && leme_desk_menu_open(server, target, box.x, box.y);
}

bool leme_command_execute(struct leme_server *server,
                          const struct leme_command *command) {
  struct leme_tags *tags;
  struct leme_tag *tag;
  struct leme_view *view;

  if (server == NULL || command == NULL) {
    return false;
  }
  const struct leme_command_spec *spec = leme_command_spec(command->type);
  if ((spec->flags & LEME_COMMAND_FLAG_LOCKED_REFUSED) != 0 &&
      leme_session_locked(server)) {
    wlr_log(WLR_ERROR, "leme: %s refused while locked", spec->name);
    return false;
  }
  tags = leme_focused_tags(server);
  if (tags == NULL && (spec->flags & LEME_COMMAND_FLAG_NEEDS_TAGS) != 0) {
    wlr_log(WLR_ERROR, "%s",
            "leme: tag command refused without an enabled output");
    return false;
  }
  view = server->focused_view;
  if ((spec->flags & LEME_COMMAND_FLAG_NEEDS_VIEW) != 0 && view == NULL) {
    wlr_log(WLR_ERROR, "leme: %s requires a focused view", spec->name);
    return false;
  }
  if ((spec->flags & LEME_COMMAND_FLAG_STICKY_ROOT) != 0 &&
      leme_sticky_is_dependent(view)) {
    view = leme_sticky_group_root(view);
  }
  if ((spec->flags & LEME_COMMAND_FLAG_CANCELS_GRAB) != 0) {
    leme_input_pointer_grab_cancel_tiled(server);
  }
  if (command->type == LEME_COMMAND_FOCUS_TAG &&
      leme_overview_go(server, command->tag_id)) {
    return true;
  }
  if (command->type == LEME_COMMAND_TOGGLE_SPECIAL &&
      server->overview != NULL) {
    return false;
  }
  if (leme_special_shown(leme_output_focused(server)) &&
      (command->type == LEME_COMMAND_MINIMIZE_VIEW ||
       command->type == LEME_COMMAND_RESTORE_MINIMIZED ||
       command->type == LEME_COMMAND_SHOW_DESKTOP ||
       command->type == LEME_COMMAND_FOCUS_DESKTOP ||
       command->type == LEME_COMMAND_DESKTOP_MENU ||
       (spec->flags & LEME_COMMAND_FLAG_GRID_ONLY) != 0)) {
    return false;
  }
  if (command->type != LEME_COMMAND_TOGGLE_OVERVIEW &&
      (spec->flags &
       (LEME_COMMAND_FLAG_NEEDS_TAGS | LEME_COMMAND_FLAG_NEEDS_VIEW |
        LEME_COMMAND_FLAG_CANCELS_GRAB)) != 0) {
    leme_overview_close(server);
  }
  switch (command->type) {
  case LEME_COMMAND_FOCUS_NEXT_TAG:
  case LEME_COMMAND_FOCUS_PREVIOUS_TAG: {
    const enum leme_tag_change_direction direction =
        command->type == LEME_COMMAND_FOCUS_NEXT_TAG ? LEME_TAG_CHANGE_FORWARD
                                                     : LEME_TAG_CHANGE_BACKWARD;

    if (!command->occupied) {
      leme_tags_step(tags, direction);
    } else if (leme_tags_step_occupied(tags, direction) == NULL) {
      wlr_log(WLR_DEBUG, "%s", "leme: no other occupied tag");
    }
    leme_command_refresh_tag(server);
    return true;
  }
  case LEME_COMMAND_FOCUS_TAG:
    tag = leme_tags_focus_id(tags, command->tag_id);
    if (tag == NULL &&
        !(tags->focused_id == command->tag_id && tags->focused_is_candidate)) {
      wlr_log(WLR_ERROR, "leme: invalid tag id %u", command->tag_id);
      return false;
    }
    leme_command_refresh_tag(server);
    return true;
  case LEME_COMMAND_TOGGLE_OVERVIEW: {
    enum leme_overview_layout layout;

    if (!leme_config_overview_layout(server->config, command->text, &layout)) {
      return false;
    }
    leme_overview_toggle(server, layout);
  }
    return true;
  case LEME_COMMAND_TOGGLE_SPECIAL:
    if (!leme_special_toggle(
            leme_output_focused(server),
            leme_config_special_id(server->config, command->text))) {
      return false;
    }
    leme_command_refresh_tag(server);
    return true;
  case LEME_COMMAND_OVERVIEW:
    leme_overview_act(server, command->overview);
    return true;
  case LEME_COMMAND_OVERVIEW_SELECT:
  case LEME_COMMAND_OVERVIEW_SWAP:
    leme_overview_pick(server, command->tag_id,
                       command->type == LEME_COMMAND_OVERVIEW_SWAP);
    return true;
  case LEME_COMMAND_MOVE_TAG: {
    uint16_t ids[LEME_TAGS_RING_MAX];
    const size_t count = leme_tags_navigable(tags, ids, LEME_ARRAY_LENGTH(ids));
    uint16_t target = command->tag_id;

    for (size_t index = 0; command->has_direction && index < count; index++) {
      if (ids[index] != tags->focused_id) {
        continue;
      }
      if (command->direction == LEME_DIRECTION_RIGHT) {
        target = index + 1 < count ? ids[index + 1] : ids[index];
      } else {
        target = index > 0 ? ids[index - 1] : ids[index];
      }
    }
    if (target == tags->focused_id) {
      return true;
    }
    leme_render_workspace_transition_finish(tags->output);
    leme_input_workspace_gesture_cancel(server);
    if (!leme_tags_move(tags, tags->focused_id, target)) {
      wlr_log(WLR_ERROR, "leme: cannot move the tag to %u", target);
      return false;
    }
    leme_command_refresh_tag(server);
    return true;
  }
  case LEME_COMMAND_FOCUS_DIRECTION:
    if (!leme_view_focus_direction(server, command->direction)) {
      wlr_log(WLR_DEBUG, "%s", "leme: no directional focus candidate");
    }
    return true;
  case LEME_COMMAND_FOCUS_LAST_TAG:
    if (!leme_tags_focus_last(tags)) {
      wlr_log(WLR_ERROR, "%s", "leme: no previous tag");
      return false;
    }
    leme_command_refresh_tag(server);
    return true;
  case LEME_COMMAND_FOCUS_PREVIOUS_VIEW:
    if (!leme_view_focus_previous(server)) {
      wlr_log(WLR_DEBUG, "%s", "leme: no previous view");
    }
    return true;
  case LEME_COMMAND_FOCUS_URGENT: {
    struct leme_view *urgent = NULL;

    wl_list_for_each(view, &server->views, link) {
      if (view->mapped && view->public_meta.urgent &&
          (urgent == NULL ||
           view->public_meta.urgent_since > urgent->public_meta.urgent_since)) {
        urgent = view;
      }
    }
    if (urgent == NULL) {
      wlr_log(WLR_DEBUG, "%s", "leme: no urgent view");
      return true;
    }
    leme_input_pointer_grab_cancel_tiled(server);
    leme_toplevel_reveal_view(urgent);
    return true;
  }
  case LEME_COMMAND_MOVE_DIRECTION:
    if (!leme_view_move_direction(server, command->direction,
                                  command->amount)) {
      wlr_log(WLR_ERROR, "%s", "leme: cannot move focused view");
      return false;
    }
    return true;
  case LEME_COMMAND_MOVE_VIEW_TO_TAG: {
    const enum leme_tag_change_direction tag_direction =
        command->has_direction && command->direction == LEME_DIRECTION_LEFT
            ? LEME_TAG_CHANGE_BACKWARD
            : LEME_TAG_CHANGE_FORWARD;
    uint16_t target =
        command->tag_id == LEME_TAG_SPECIAL
            ? leme_config_special_id(server->config,
                                     leme_command_special_name(command))
            : command->tag_id;

    if (command->has_direction) {
      target = leme_tags_adjacent_id(tags, tag_direction);
      if (target == 0) {
        wlr_log(WLR_ERROR, "%s", "leme: no adjacent tag to move the view to");
        return false;
      }
    }
    if (leme_view_is_scratchpad(view)) {
      wlr_log(WLR_ERROR, "%s",
              "leme: cannot move a scratchpad member to a tag");
      return false;
    }
    leme_input_pointer_grab_cancel_tiled(server);
    if (leme_view_is_sticky(view)) {
      if (leme_tag_id_special(target) ||
          !leme_sticky_move_to_tag(view, target, command->follow)) {
        wlr_log(WLR_ERROR, "leme: cannot move sticky group to tag %u", target);
        return false;
      }
      return true;
    }
    if (leme_tag_id_special(target)
            ? !leme_special_send(view, target)
            : !leme_tags_move_view(tags, view, target)) {
      wlr_log(WLR_ERROR, "leme: cannot move view to tag %u", target);
      return false;
    }
    bool followed = false;

    if (command->follow) {
      followed =
          (command->has_direction
               ? leme_tags_focus_id_direction(tags, target, tag_direction)
               : leme_tags_focus_id(tags, target)) != NULL;
      if (!followed) {
        wlr_log(WLR_ERROR,
                "leme: moved the view to tag %u but cannot follow it", target);
      }
    }
    leme_command_refresh_tag(server);
    if (followed) {
      leme_view_focus(view);
    }
    return true;
  }
  case LEME_COMMAND_FOCUS_OUTPUT: {
    struct leme_output *target = leme_command_resolve_output(server, command);

    if (target == NULL || target == leme_output_focused(server)) {
      wlr_log(WLR_DEBUG, "%s", "leme: no output in that direction");
      return true;
    }
    leme_input_pointer_grab_cancel_tiled(server);
    leme_output_set_focused(server, target, leme_command_warp_cursor(server));
    return true;
  }
  case LEME_COMMAND_MOVE_VIEW_TO_OUTPUT: {
    struct leme_output *target;

    target = leme_command_resolve_output(server, command);
    if (target == NULL || target == leme_output_focused(server)) {
      wlr_log(WLR_DEBUG, "%s", "leme: no output in that direction");
      return true;
    }
    if (leme_view_is_scratchpad(view)) {
      wlr_log(WLR_ERROR, "%s",
              "leme: cannot move a scratchpad member to an output");
      return false;
    }
    leme_input_pointer_grab_cancel_tiled(server);
    if (leme_view_is_sticky(view)
            ? !leme_sticky_move_to_output(view, target, command->follow)
            : !leme_view_move_to_output(view, target, command->follow)) {
      wlr_log(WLR_ERROR, "%s",
              "leme: cannot move the focused view to that output");
      return false;
    }
    return true;
  }
  case LEME_COMMAND_SET_LAYOUT:
    if (!leme_tags_set_layout(tags, command->layout)) {
      wlr_log(WLR_ERROR, "%s", "leme: cannot set the layout");
      return false;
    }
    leme_view_refresh_begin(server);
    leme_view_arrange(server);
    leme_tags_refresh_visibility(tags);
    leme_view_refresh_end(server);
    return true;
  case LEME_COMMAND_SWITCH_LAYOUT:
    if (!leme_tags_cycle_layout(tags)) {
      wlr_log(WLR_ERROR, "%s", "leme: cannot switch the layout");
      return false;
    }
    leme_view_refresh_begin(server);
    leme_view_arrange(server);
    leme_tags_refresh_visibility(tags);
    leme_view_refresh_end(server);
    return true;
  case LEME_COMMAND_REMOVE_EMPTY_TAG:
    if (!leme_tags_remove_empty(tags, command->tag_id)) {
      wlr_log(WLR_ERROR, "leme: tag %u is invalid, occupied, or the last tag",
              command->tag_id);
      return false;
    }
    leme_command_refresh_tag(server);
    return true;
  case LEME_COMMAND_TOGGLE_FLOATING:
    return leme_view_set_floating(view, !view->floating);
  case LEME_COMMAND_TOGGLE_STICKY:
    return leme_sticky_toggle(view);
  case LEME_COMMAND_TOGGLE_FULLSCREEN:
    return leme_view_set_fullscreen(view, !view->fullscreen);
  case LEME_COMMAND_TOGGLE_MINI:
    return leme_mini_toggle(server, server->focused_view);
  case LEME_COMMAND_RESIZE:
    if (!leme_view_resize(server->focused_view, command->edge,
                          command->amount)) {
      wlr_log(WLR_ERROR, "%s", "leme: resize has no matching edge");
      return false;
    }
    return true;
  case LEME_COMMAND_MINIMIZE_VIEW:
    return leme_view_set_minimized(view, true);
  case LEME_COMMAND_RESTORE_MINIMIZED: {
    if (leme_session_locked(server)) {
      return false;
    }
    tag = tags->focused_is_candidate ? NULL : tags->table[tags->focused_id];
    if (tag == NULL || tag->layout.kind != LEME_LAYOUT_DESKTOP) {
      return true;
    }
    size_t capacity = 0;
    if (tag->containers.next != NULL) {
      const struct leme_container *container = NULL;
      wl_list_for_each(container, &tag->containers, link) {
        if (capacity == SIZE_MAX / sizeof(struct leme_public_id)) {
          return false;
        }
        capacity++;
      }
    }
    struct leme_public_id *seen =
        capacity == 0 ? NULL : calloc(capacity, sizeof(*seen));
    if (capacity > 0 && seen == NULL) {
      return false;
    }
    size_t count = 0;
    bool restored = true;
    wl_list_for_each(view, &tag->views, tag_link) {
      struct leme_desk_target unit = {0};
      if (!leme_view_minimized_unit(view, &unit)) {
        continue;
      }
      if (unit.kind == LEME_DESK_TARGET_CONTAINER) {
        bool duplicate = false;
        for (size_t i = 0; i < count; i++) {
          if (seen[i].serial == unit.id.serial) {
            duplicate = true;
            break;
          }
        }
        if (duplicate) {
          continue;
        }
        if (count >= capacity) {
          restored = false;
          break;
        }
        seen[count++] = unit.id;
      }
      if (!leme_view_set_minimized(view, false)) {
        restored = false;
      }
    }
    free(seen);
    return restored;
  }
  case LEME_COMMAND_CONTAINER_LAYOUT:
    return leme_container_action_allowed(view) &&
           leme_container_set_layout(view->container, command->layout);
  case LEME_COMMAND_CONTAINER_JOIN:
    return leme_container_join(view, command->direction);
  case LEME_COMMAND_CONTAINER_DETACH:
  case LEME_COMMAND_CONTAINER_DISSOLVE:
    if (!leme_container_action_allowed(view)) {
      return false;
    }
    return command->type == LEME_COMMAND_CONTAINER_DETACH
               ? leme_container_detach_current(view)
               : leme_container_dissolve(view->container);
  case LEME_COMMAND_SNAP:
  case LEME_COMMAND_PLACE:
    return leme_command_place(view, command);
  case LEME_COMMAND_WINDOW_MENU:
    return leme_command_window_menu(server, view);
  case LEME_COMMAND_SHOW_DESKTOP:
    return leme_view_show_desktop(server);
  case LEME_COMMAND_FOCUS_DESKTOP:
    return leme_desk_focus(server);
  case LEME_COMMAND_DESKTOP_MENU:
    return leme_desk_open_menu(server);
  case LEME_COMMAND_GRID_OPEN:
    return leme_desk_grid_act(server, LEME_DESK_GRID_OPEN);
  case LEME_COMMAND_GRID_TRASH:
    return leme_desk_grid_act(server, LEME_DESK_GRID_TRASH);
  case LEME_COMMAND_GRID_RENAME:
    return leme_desk_grid_act(server, LEME_DESK_GRID_RENAME);
  case LEME_COMMAND_GRID_NEW_FOLDER:
    return leme_desk_grid_act(server, LEME_DESK_GRID_NEW_FOLDER);
  case LEME_COMMAND_GRID_SELECT_ALL:
    return leme_desk_grid_act(server, LEME_DESK_GRID_SELECT_ALL);
  case LEME_COMMAND_GRID_CLEAR:
    return leme_desk_grid_act(server, LEME_DESK_GRID_CLEAR);
  case LEME_COMMAND_GRID_SELECT:
    return leme_desk_grid_select(server, command->direction, command->extend);
  case LEME_COMMAND_FOCUS_CYCLE:
    if (!leme_view_focus_cycle(server, command->backward)) {
      wlr_log(WLR_DEBUG, "%s", "leme: no window to cycle to");
    }
    return true;
  case LEME_COMMAND_CLOSE_VIEW:
    leme_view_protocol_close(server->focused_view);
    return true;
  case LEME_COMMAND_OUTPUT_ENABLE:
  case LEME_COMMAND_OUTPUT_DISABLE:
  case LEME_COMMAND_OUTPUT_TOGGLE:
  case LEME_COMMAND_OUTPUT_POWER: {
    struct leme_output *target = leme_output_find(server, command->text);

    if (target == NULL) {
      wlr_log(WLR_ERROR, "leme: no output named %s", command->text);
      return false;
    }
    const bool power = command->type == LEME_COMMAND_OUTPUT_POWER;
    const bool current = power ? target->power_on : !target->disabled;
    const bool on =
        command->type == LEME_COMMAND_OUTPUT_TOGGLE ||
                (power && command->output_switch == LEME_OUTPUT_SWITCH_TOGGLE)
            ? !current
            : command->type == LEME_COMMAND_OUTPUT_ENABLE ||
                  (power && command->output_switch == LEME_OUTPUT_SWITCH_ON);
    return power ? leme_output_set_power(target, on)
                 : leme_output_set_enabled(target, on);
  }
  case LEME_COMMAND_ROTATION_LOCK:
    leme_rotation_set_locked(
        server, command->output_switch == LEME_OUTPUT_SWITCH_TOGGLE
                    ? !leme_rotation_locked(server)
                    : command->output_switch == LEME_OUTPUT_SWITCH_ON);
    return true;
  case LEME_COMMAND_GESTURE_MOVE:
  case LEME_COMMAND_GESTURE_RESIZE:
    wlr_log(WLR_ERROR, "%s",
            "leme: gesture_move and gesture_resize only run from a swipe "
            "binding");
    return false;
  case LEME_COMMAND_GESTURE_ZOOM:
    wlr_log(WLR_ERROR, "%s",
            "leme: gesture_zoom only runs from a pinch binding");
    return false;
  case LEME_COMMAND_PASS:
    wlr_log(WLR_ERROR, "%s", "leme: pass only runs from a key binding");
    return false;
  case LEME_COMMAND_SPAWN:
    return leme_process_spawn_detached(server, command->argv);
  case LEME_COMMAND_ACT:
    return leme_server_control_act(server, command->text);
  case LEME_COMMAND_RELOAD_CONFIG:
    return leme_command_reload(server);
  case LEME_COMMAND_SET_MODE:
    if (!leme_input_set_mode(server, command->text)) {
      wlr_log(WLR_ERROR, "leme: unknown mode %s",
              command->text == NULL ? "(null)" : command->text);
      return false;
    }
    return true;
  case LEME_COMMAND_CYCLE_KEYBOARD_LAYOUT:
    return leme_input_cycle_keyboard_layout(server);
  case LEME_COMMAND_TOGGLE_SHORTCUTS_INHIBIT:
    return leme_input_protocols_toggle_shortcuts_inhibit(server);
  case LEME_COMMAND_SWITCH_VT:
    if (server->session == NULL) {
      wlr_log(WLR_ERROR, "%s", "leme: VT switching is unavailable");
      return false;
    }
    leme_input_pointer_grab_finish(server);
    if (!wlr_session_change_vt(server->session, command->vt)) {
      wlr_log(WLR_ERROR, "leme: failed to switch to VT %u", command->vt);
      return false;
    }
    return true;
  case LEME_COMMAND_QUIT:
    wl_display_terminate(server->display);
    return true;
  case LEME_COMMAND_SCRATCHPAD_SEND:
    return leme_scratchpad_send(server, server->focused_view);
  case LEME_COMMAND_SCRATCHPAD_TOGGLE:
    if (command->text != NULL) {
      return leme_scratchpad_toggle_named(server, command->text,
                                          leme_output_focused(server));
    }
    return leme_scratchpad_toggle_unnamed(server, leme_output_focused(server));
  case LEME_COMMAND_SCRATCHPAD_RETRIEVE:
    return leme_scratchpad_retrieve(server, tags);
  case LEME_COMMAND_ZOOM: {
    struct leme_output *output =
        leme_output_at(server, server->cursor->x, server->cursor->y);

    return output != NULL &&
           leme_zoom_set(output, command->factor, command->relative);
  }
  }
  wlr_log(WLR_ERROR, "%s", "leme: invalid command");
  return false;
}
