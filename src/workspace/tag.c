#include "core/gate.h"
#include "workspace/tag.h"
#include "desktop/desktop.h"
#include "public/server.h"

#include "config/config.h"
#include "input/input.h"
#include "shell/layer.h"
#include "shell/ownership.h"
#include "shell/ownership_internal.h"
#include "shell/view.h"
#include "shell/container.h"
#include "shell/special.h"
#include "core/server.h"
#include "output/output.h"
#include "overview/overview.h"
#include "protocols/publication.h"
#include "render/render.h"
#include "render/workspace_transition.h"
#include "input/input.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void leme_tag_apply_settings(struct leme_tag *tag,
                                    const struct leme_tag_settings *settings);

static bool leme_tags_view_tiled(const struct leme_view *view) {
  return view->mapped && !view->unmanaged &&
         leme_view_geometry_owner(view) == LEME_VIEW_GEOMETRY_TAG_LAYOUT &&
         !view->fullscreen && !view->detached;
}

static struct leme_view *leme_tags_recent_view(struct leme_server *server,
                                               const struct leme_tag *tag,
                                               const struct leme_view *excluded,
                                               bool tiled_only) {
  struct leme_view *view;

  wl_list_for_each(view, &server->focus_history, focus_link) {
    if (view != excluded && leme_ownership_tag(view) == tag &&
        (!tiled_only || !view->floating)) {
      return view;
    }
  }
  return NULL;
}

struct leme_view *leme_tags_insert_anchor(const struct leme_tag *tag,
                                          const struct leme_view *added) {
  if (tag->focused_view != NULL && tag->focused_view != added &&
      !tag->focused_view->floating) {
    return tag->focused_view;
  }
  return leme_tags_recent_view(added->server, tag, added, true);
}

static size_t leme_tags_tiled_views(const struct leme_tag *tag,
                                    struct leme_view **views, size_t capacity,
                                    bool include_fullscreen) {
  struct wl_list *link;
  size_t count = 0;

  for (link = tag->views.next; link != &tag->views; link = link->next) {
    struct leme_view *view = wl_container_of(link, view, tag_link);

    if (!view->mapped || view->unmanaged || view->floating || view->detached ||
        (!include_fullscreen &&
         (view->fullscreen ||
          leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_TAG_LAYOUT))) {
      continue;
    }
    if (count < capacity) {
      views[count] = view;
    }
    count++;
  }
  return count;
}

bool leme_tags_swap_list_order(struct leme_tag *tag, struct leme_view *first,
                               struct leme_view *second) {
  struct wl_list *first_prev;
  struct wl_list *second_prev;

  if (tag == NULL || first == NULL || second == NULL || first == second) {
    return false;
  }
  first_prev = first->tag_link.prev;
  second_prev = second->tag_link.prev;
  if (first_prev == &second->tag_link) {
    wl_list_remove(&second->tag_link);
    wl_list_insert(&first->tag_link, &second->tag_link);
    return true;
  }
  if (second_prev == &first->tag_link) {
    wl_list_remove(&first->tag_link);
    wl_list_insert(&second->tag_link, &first->tag_link);
    return true;
  }
  wl_list_remove(&first->tag_link);
  wl_list_remove(&second->tag_link);
  wl_list_insert(second_prev, &first->tag_link);
  wl_list_insert(first_prev, &second->tag_link);
  return true;
}

static bool leme_tag_settings_equal(const struct leme_tag_settings *left,
                                    const struct leme_tag_settings *right) {
  return left->layout == right->layout && left->drop_mode == right->drop_mode &&
         left->nmaster == right->nmaster && left->has_gap == right->has_gap &&
         left->gap == right->gap && left->mfact == right->mfact &&
         left->split_ratio == right->split_ratio &&
         left->inset == right->inset && left->dim == right->dim;
}

void leme_tags_apply_settings(struct leme_tags *tags,
                              const struct leme_config *previous,
                              const struct leme_config *next) {
  uint16_t id;

  if (tags == NULL || next == NULL) {
    return;
  }
  leme_public_server_invalidate(tags->server);
  for (id = 1; id != 0; id = leme_tags_next_id(tags, id)) {
    struct leme_tag_settings old_settings;
    struct leme_tag_settings new_settings;
    struct leme_tag *tag = tags->table[id];

    leme_config_tag_settings(next, id, &new_settings);
    if (previous != NULL) {
      leme_config_tag_settings(previous, id, &old_settings);
      if (leme_tag_settings_equal(&old_settings, &new_settings)) {
        continue;
      }
    }
    tags->memory[id].valid = false;
    if (tag == NULL) {
      continue;
    }
    if (!leme_tag_set_layout(tag, new_settings.layout)) {
      continue;
    }
    leme_tag_apply_settings(tag, &new_settings);
  }
}

bool leme_tag_set_layout(struct leme_tag *tag, enum leme_layout_kind kind) {
  if (tag == NULL || kind < LEME_LAYOUT_DWINDLE ||
      kind > LEME_LAYOUT_CENTERED_MASTER ||
      (leme_tag_id_special(tag->id) && kind == LEME_LAYOUT_DESKTOP)) {
    return false;
  }
  if (tag->layout.kind == kind) {
    return true;
  }
  struct leme_view *view;
  wl_list_for_each(view, &tag->views, tag_link) {
    leme_input_pointer_grab_cancel_view(view);
    leme_render_view_finish_animation(view);
    leme_view_remember_desktop_box(view, view->box);
  }
  const size_t count = leme_tags_tiled_views(tag, NULL, 0, true);
  if (count > SIZE_MAX / sizeof(struct leme_view *)) {
    return false;
  }
  struct leme_view **views = NULL;
  if (count > 0) {
    views = calloc(count, sizeof(*views));
    if (views == NULL) {
      return false;
    }
    if (leme_tags_tiled_views(tag, views, count, true) != count) {
      free(views);
      return false;
    }
  }
  struct leme_layout prepared = {0};
  if (!leme_layout_prepare(&tag->layout, kind, views, count, &prepared)) {
    free(views);
    return false;
  }
  free(views);
  const enum leme_layout_kind previous = tag->layout.kind;
  leme_container_tag_finish(tag);
  leme_layout_finish(&tag->layout);
  tag->layout = prepared;
  wl_list_for_each(view, &tag->views, tag_link) {
    leme_view_refresh_layout(view, previous);
  }
  if (tag->owner != NULL && tag->owner->server != NULL) {
    leme_tags_refresh_visibility_passive(tag->owner);
    leme_public_server_invalidate(tag->owner->server);
  }
  return true;
}

bool leme_tags_set_layout(struct leme_tags *tags, enum leme_layout_kind kind) {
  if (tags == NULL) {
    return false;
  }
  if (tags->table[tags->focused_id] == NULL) {
    struct leme_tag_memory *memory = &tags->memory[tags->focused_id];

    if (!memory->valid) {
      struct leme_layout defaults;

      leme_layout_init(&defaults, kind);
      *memory = (struct leme_tag_memory){
          .mfact = defaults.mfact,
          .nmaster = defaults.nmaster,
          .valid = true,
      };
      if (tags->server != NULL && tags->server->config != NULL) {
        struct leme_tag_settings settings;

        leme_config_tag_settings(tags->server->config, tags->focused_id,
                                 &settings);
        memory->mfact = settings.mfact;
        memory->nmaster = settings.nmaster;
      }
    }
    memory->kind = kind;
    leme_public_server_invalidate(tags->server);
    return true;
  }
  return leme_tag_set_layout(tags->table[tags->focused_id], kind);
}

enum leme_layout_kind leme_tags_id_layout(const struct leme_tags *tags,
                                          uint16_t id) {
  struct leme_tag_settings settings = {.layout = LEME_LAYOUT_DWINDLE};

  if (tags->table[id] != NULL) {
    return tags->table[id]->layout.kind;
  }
  if (tags->memory[id].valid) {
    return tags->memory[id].kind;
  }
  if (tags->server != NULL && tags->server->config != NULL) {
    leme_config_tag_settings(tags->server->config, id, &settings);
  }
  return settings.layout;
}

bool leme_tags_cycle_layout(struct leme_tags *tags) {
  if (tags == NULL || tags->server == NULL || tags->server->config == NULL ||
      tags->server->config->layout_cycle_count == 0) {
    return false;
  }
  const struct leme_config *config = tags->server->config;
  const enum leme_layout_kind current =
      leme_tags_id_layout(tags, tags->focused_id);
  size_t next = 0;

  for (size_t index = 0; index < config->layout_cycle_count; index++) {
    if (config->layout_cycle[index] == current) {
      next = (index + 1) % config->layout_cycle_count;
    }
  }
  if (leme_tag_id_special(tags->focused_id) &&
      config->layout_cycle[next] == LEME_LAYOUT_DESKTOP) {
    next = (next + 1) % config->layout_cycle_count;
  }
  return leme_tags_set_layout(tags, config->layout_cycle[next]);
}

static void leme_tag_apply_settings(struct leme_tag *tag,
                                    const struct leme_tag_settings *settings) {
  tag->layout.kind = settings->layout;
  tag->layout.mfact = settings->mfact;
  tag->layout.nmaster = settings->nmaster;
  tag->layout.split_ratio = settings->split_ratio;
  tag->layout.gap = settings->gap;
  tag->layout.has_gap = settings->has_gap;
}

static void leme_tag_init(struct leme_tags *tags, struct leme_tag *tag,
                          uint16_t id) {
  struct leme_tag_memory *memory = &tags->memory[id];

  assert(id <= LEME_TAG_SPECIAL_LAST);
  tag->id = id;
  tag->owner = tags;
  leme_layout_init(&tag->layout, LEME_LAYOUT_DWINDLE);
  if (tags->output != NULL) {
    tag->layout.area = leme_output_usable_box(tags->output);
  }
  if (tags->server != NULL && tags->server->config != NULL) {
    struct leme_tag_settings settings;

    leme_config_tag_settings(tags->server->config, id, &settings);
    leme_tag_apply_settings(tag, &settings);
  }
  if (memory->valid) {
    tag->layout.kind = memory->kind;
    tag->layout.mfact = memory->mfact;
    tag->layout.nmaster = memory->nmaster;
    memory->valid = false;
  }
  wl_list_init(&tag->views);
  wl_list_init(&tag->containers);
}

static struct leme_tag *materialize(struct leme_tags *tags, uint16_t id) {
  struct leme_tag *tag;

  if (!leme_tags_id_valid(tags, id)) {
    return NULL;
  }
  if (tags->table[id] != NULL) {
    return tags->table[id];
  }
  if (leme_gate_tags_prepare != NULL &&
      !leme_gate_tags_prepare(LEME_TAGS_PREPARE_MATERIALIZE_TAG_ALLOCATION,
                              NULL, tags)) {
    return NULL;
  }
  tag = calloc(1, sizeof(*tag));
  if (tag == NULL) {
    return NULL;
  }
  leme_tag_init(tags, tag, id);
  tags->table[id] = tag;
  leme_public_server_invalidate(tags->server);
  return tag;
}

static bool
leme_tags_set_focus_state(struct leme_tags *tags, uint16_t id,
                          bool is_candidate, bool record_previous,
                          enum leme_tag_change_direction direction) {
  struct leme_workspace_transition *transition;

  if (id == 0 || id > tags->max_tags ||
      (direction != LEME_TAG_CHANGE_FORWARD &&
       direction != LEME_TAG_CHANGE_BACKWARD)) {
    return false;
  }
  if (tags->focused_id == id && tags->focused_is_candidate == is_candidate) {
    return true;
  }
  transition = tags->output == NULL ||
                       (tags->server != NULL && tags->server->gesture.engaged)
                   ? NULL
                   : leme_render_workspace_transition_prepare(
                         tags->output, tags->focused_id, id, direction);
  if (record_previous) {
    tags->previous_id = tags->focused_id;
    tags->previous_is_candidate = tags->focused_is_candidate;
    tags->previous_valid = true;
  }
  tags->focused_id = id;
  tags->focused_is_candidate = is_candidate;
  tags->last_change_direction = direction;
  tags->last_change_direction_valid = true;
  leme_publication_invalidate(tags->server);
  leme_render_workspace_transition_commit(transition);
  return true;
}

bool leme_tags_init(struct leme_tags *tags, uint16_t initial_tags,
                    uint16_t max_tags) {
  uint16_t id;

  if (initial_tags == 0 || initial_tags > max_tags ||
      max_tags > LEME_TAGS_MAX) {
    return false;
  }
  tags->table = (struct leme_tag **)calloc((size_t)LEME_TAG_SPECIAL_LAST + 1,
                                           sizeof(*tags->table));
  if (tags->table == NULL) {
    return false;
  }
  tags->initial_tags = initial_tags;
  tags->max_tags = max_tags;
  for (id = 1; id <= initial_tags; id++) {
    if (materialize(tags, id) == NULL) {
      leme_tags_finish(tags);
      return false;
    }
  }
  for (id = LEME_TAG_SPECIAL; id <= LEME_TAG_SPECIAL_LAST; id++) {
    if (materialize(tags, id) == NULL) {
      leme_tags_finish(tags);
      return false;
    }
  }
  tags->focused_id = 1;
  return true;
}

uint16_t leme_tags_next_id(const struct leme_tags *tags, uint16_t id) {
  if (id < tags->max_tags) {
    return (uint16_t)(id + 1);
  }
  if (id < LEME_TAG_SPECIAL) {
    return LEME_TAG_SPECIAL;
  }
  return id < LEME_TAG_SPECIAL_LAST ? (uint16_t)(id + 1) : 0;
}

bool leme_tags_id_valid(const struct leme_tags *tags, uint16_t id) {
  return (id >= 1 && id <= tags->max_tags) || leme_tag_id_special(id);
}

uint16_t leme_tags_ring_focus(const struct leme_tags *tags) {
  return leme_tag_id_special(tags->focused_id) ? tags->under_id
                                               : tags->focused_id;
}

static bool leme_tags_ring_candidate(const struct leme_tags *tags) {
  return leme_tag_id_special(tags->focused_id)
             ? tags->table[tags->under_id] == NULL
             : tags->focused_is_candidate;
}

void leme_tags_set_special(struct leme_tags *tags, uint16_t id) {
  if (tags == NULL || tags->table == NULL || tags->focused_id == id ||
      (id != 0 && !leme_tag_id_special(id))) {
    return;
  }
  const bool shown = leme_tag_id_special(tags->focused_id);

  if (id != 0) {
    if (!shown) {
      tags->under_id = tags->focused_id;
    }
    tags->focused_id = id;
    tags->focused_is_candidate = false;
  } else if (shown) {
    tags->focused_id = tags->under_id;
    tags->focused_is_candidate = tags->table[tags->under_id] == NULL;
    tags->under_id = 0;
  } else {
    return;
  }
  leme_publication_invalidate(tags->server);
}

uint16_t leme_tags_drawn_special(const struct leme_tags *tags) {
  return leme_tag_id_special(tags->focused_id) ? tags->focused_id
                                               : tags->special_drawn;
}

bool leme_tags_exchange_special(struct leme_tags *first,
                                struct leme_tags *second, uint16_t id) {
  if (first == NULL || second == NULL || first == second ||
      !leme_tag_id_special(id) || first->table == NULL ||
      second->table == NULL || first->table[id] == NULL ||
      second->table[id] == NULL || leme_tags_drawn_special(first) == id ||
      leme_tags_drawn_special(second) == id) {
    return false;
  }
  struct leme_tag *moved = first->table[id];

  first->table[id] = second->table[id];
  second->table[id] = moved;
  first->table[id]->owner = first;
  second->table[id]->owner = second;
  leme_public_server_invalidate(first->server);
  return true;
}

bool leme_tag_drawn(const struct leme_tag *tag) {
  if (tag == NULL || tag->owner == NULL) {
    return false;
  }
  const struct leme_tags *tags = tag->owner;

  if (leme_tag_id_special(tag->id)) {
    return tags->focused_id == tag->id || tags->special_drawn == tag->id;
  }
  return tag->id == leme_tags_ring_focus(tags);
}

static void leme_tags_leave_special(struct leme_tags *tags) {
  if (leme_tags_drawn_special(tags) == 0) {
    return;
  }
  if (tags->output != NULL) {
    leme_special_dismiss(tags->output);
  }
  leme_tags_set_special(tags, 0);
  tags->special_drawn = 0;
}

void leme_tags_finish(struct leme_tags *tags) {
  uint16_t id;

  for (id = 1; id != 0; id = leme_tags_next_id(tags, id)) {
    struct leme_view *view;
    struct leme_view *next;

    if (tags->table == NULL || tags->table[id] == NULL) {
      continue;
    }
    leme_container_tag_finish(tags->table[id]);
    wl_list_for_each_safe(view, next, &tags->table[id]->views, tag_link) {
      wl_list_remove(&view->tag_link);
      wl_list_init(&view->tag_link);
      leme_ownership_release_tag(view, tags->table[id]);
    }
    leme_layout_finish(&tags->table[id]->layout);
    free(tags->table[id]);
  }
  free((void *)tags->table);
  *tags = (struct leme_tags){0};
}

bool leme_tags_can_set_max(const struct leme_tags *tags, uint16_t max_tags) {
  uint16_t id;

  if (max_tags == 0) {
    return false;
  }
  for (id = max_tags + 1; id > max_tags && id <= tags->max_tags; id++) {
    if (tags->table[id] != NULL) {
      return false;
    }
  }
  return true;
}

bool leme_tags_prepare_set_max(struct leme_tags *tags, uint16_t max_tags,
                               struct leme_tags_resize *resize) {
  if (tags == NULL || resize == NULL || tags->table == NULL ||
      max_tags > LEME_TAGS_MAX || !leme_tags_can_set_max(tags, max_tags)) {
    return false;
  }
  if (leme_tags_ring_focus(tags) > max_tags) {
    uint16_t id;

    id = 1;
    while (id <= max_tags && tags->table[id] == NULL) {
      id++;
    }
    if (id > max_tags) {
      return false;
    }
  }
  *resize = (struct leme_tags_resize){
      .tags = tags,
      .max_tags = max_tags,
  };
  return true;
}

void leme_tags_discard_set_max(struct leme_tags_resize *resize) {
  if (resize == NULL) {
    return;
  }
  *resize = (struct leme_tags_resize){0};
}

void leme_tags_commit_set_max(struct leme_tags_resize *resize) {
  struct leme_tags *tags;
  const uint16_t max_tags = resize == NULL ? 0 : resize->max_tags;

  if (resize == NULL || resize->tags == NULL || max_tags == 0) {
    return;
  }
  tags = resize->tags;
  tags->max_tags = max_tags;
  leme_public_server_invalidate(tags->server);
  if (tags->previous_valid && tags->previous_id > max_tags) {
    tags->previous_valid = false;
  }
  const bool special = leme_tag_id_special(tags->focused_id);
  uint16_t *focus = special ? &tags->under_id : &tags->focused_id;

  if (*focus > max_tags) {
    leme_render_output_animations_finish(tags->output);
    tags->last_change_direction_valid = false;
    *focus = 1;
    while (*focus <= max_tags && tags->table[*focus] == NULL) {
      (*focus)++;
    }
    if (!special) {
      tags->focused_is_candidate = false;
    }
  }
  *resize = (struct leme_tags_resize){0};
}

struct leme_tag *
leme_tags_focus_id_direction(struct leme_tags *tags, uint16_t id,
                             enum leme_tag_change_direction direction) {
  struct leme_tag *tag;
  bool is_candidate;

  if (leme_tag_id_special(id)) {
    return leme_tags_focus_id(tags, id);
  }
  if (id == 0 || id > tags->max_tags ||
      (direction != LEME_TAG_CHANGE_FORWARD &&
       direction != LEME_TAG_CHANGE_BACKWARD)) {
    return NULL;
  }
  leme_tags_leave_special(tags);
  tag = tags->table[id];
  is_candidate = tag == NULL;
  if (tags->focused_id == id) {
    tags->focused_is_candidate = is_candidate;
    return tag;
  }
  if (!leme_tags_set_focus_state(tags, id, is_candidate, true, direction)) {
    return NULL;
  }
  return tag;
}

struct leme_tag *leme_tags_focus_id(struct leme_tags *tags, uint16_t id) {
  enum leme_tag_change_direction direction;

  if (leme_tag_id_special(id)) {
    if (tags->output != NULL) {
      leme_special_set(tags->output, id);
    }
    leme_tags_set_special(tags, id);
    return tags->table[id];
  }
  if (id == 0 || id > tags->max_tags) {
    return NULL;
  }
  leme_tags_leave_special(tags);
  if (tags->focused_id == id) {
    const bool is_candidate = tags->table[id] == NULL;

    tags->focused_is_candidate = is_candidate;
    return tags->table[id];
  }
  direction = id > tags->focused_id ? LEME_TAG_CHANGE_FORWARD
                                    : LEME_TAG_CHANGE_BACKWARD;
  return leme_tags_focus_id_direction(tags, id, direction);
}

bool leme_tags_restore_focus(struct leme_tags *tags, uint16_t id) {
  if (tags == NULL || tags->table == NULL || id == 0 || id > tags->max_tags) {
    return false;
  }
  leme_tags_leave_special(tags);
  tags->focused_id = id;
  tags->focused_is_candidate = tags->table[id] == NULL;
  tags->previous_valid = false;
  leme_publication_invalidate(tags->server);
  return true;
}

static uint16_t leme_tags_last_materialized(const struct leme_tags *tags) {
  uint16_t id;

  if (tags == NULL || tags->table == NULL) {
    return 1;
  }
  for (id = tags->max_tags; id >= 1; id--) {
    if (tags->table[id] != NULL) {
      return id;
    }
  }
  return 1;
}

static uint16_t leme_tags_backward_wrap_id(const struct leme_tags *tags) {
  uint16_t last = leme_tags_last_materialized(tags);

  return last < tags->max_tags ? (uint16_t)(last + 1) : tags->max_tags;
}

struct leme_tag *leme_tags_step(struct leme_tags *tags,
                                enum leme_tag_change_direction direction) {
  uint16_t wrap_id;
  uint16_t id;
  uint16_t count;
  bool is_candidate;

  if (direction != LEME_TAG_CHANGE_FORWARD &&
      direction != LEME_TAG_CHANGE_BACKWARD) {
    return NULL;
  }
  leme_tags_leave_special(tags);
  wrap_id = leme_tags_backward_wrap_id(tags);
  if (tags->focused_is_candidate) {
    for (count = 0, id = tags->focused_id; count < tags->max_tags; count++) {
      id = direction > 0 ? (id == tags->max_tags ? 1 : id + 1)
                         : (id == 1 ? wrap_id : id - 1);
      if (tags->table[id] != NULL) {
        leme_tags_set_focus_state(tags, id, false, true, direction);
        return tags->table[id];
      }
    }
    return NULL;
  }
  id = direction > 0
           ? (tags->focused_id == tags->max_tags ? 1 : tags->focused_id + 1)
           : (tags->focused_id == 1 ? wrap_id : tags->focused_id - 1);
  is_candidate = tags->table[id] == NULL;
  leme_tags_set_focus_state(tags, id, is_candidate, true, direction);
  return is_candidate ? NULL : tags->table[id];
}

static bool leme_tags_occupied(const struct leme_tag *tag) {
  const struct leme_view *view = NULL;

  if (tag == NULL) {
    return false;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view->mapped && !view->unmanaged && leme_ownership_tag(view) == tag) {
      return true;
    }
  }
  return false;
}

struct leme_tag *
leme_tags_step_occupied(struct leme_tags *tags,
                        enum leme_tag_change_direction direction) {
  uint16_t id;
  uint16_t count;

  if (direction != LEME_TAG_CHANGE_FORWARD &&
      direction != LEME_TAG_CHANGE_BACKWARD) {
    return NULL;
  }
  leme_tags_leave_special(tags);
  for (count = 1, id = tags->focused_id; count < tags->max_tags; count++) {
    id = direction > 0 ? (id == tags->max_tags ? 1 : id + 1)
                       : (id == 1 ? tags->max_tags : id - 1);
    if (leme_tags_occupied(tags->table[id])) {
      leme_tags_set_focus_state(tags, id, false, true, direction);
      return tags->table[id];
    }
  }
  return NULL;
}

uint16_t leme_tags_adjacent_id(const struct leme_tags *tags,
                               enum leme_tag_change_direction direction) {
  uint16_t wrap_id;

  if (tags == NULL || (direction != LEME_TAG_CHANGE_FORWARD &&
                       direction != LEME_TAG_CHANGE_BACKWARD)) {
    return 0;
  }
  const uint16_t focus = leme_tags_ring_focus(tags);

  if (focus == 0 || focus > tags->max_tags) {
    return 0;
  }
  wrap_id = leme_tags_backward_wrap_id(tags);
  return direction > 0 ? (focus == tags->max_tags ? 1 : focus + 1)
                       : (focus == 1 ? wrap_id : focus - 1);
}

bool leme_tags_focus_last(struct leme_tags *tags) {
  struct leme_workspace_transition *transition;
  enum leme_tag_change_direction direction;
  uint16_t current_id;
  bool current_is_candidate;
  bool previous_is_candidate;

  leme_tags_leave_special(tags);
  if (!tags->previous_valid || tags->previous_id == 0 ||
      tags->previous_id > tags->max_tags) {
    return false;
  }
  previous_is_candidate =
      tags->previous_is_candidate && tags->table[tags->previous_id] == NULL;
  if (!previous_is_candidate && tags->table[tags->previous_id] == NULL) {
    tags->previous_valid = false;
    return false;
  }
  direction =
      tags->last_change_direction_valid
          ? (tags->last_change_direction == LEME_TAG_CHANGE_FORWARD
                 ? LEME_TAG_CHANGE_BACKWARD
                 : LEME_TAG_CHANGE_FORWARD)
          : (tags->previous_id > tags->focused_id ? LEME_TAG_CHANGE_FORWARD
                                                  : LEME_TAG_CHANGE_BACKWARD);
  transition = tags->output == NULL ? NULL
                                    : leme_render_workspace_transition_prepare(
                                          tags->output, tags->focused_id,
                                          tags->previous_id, direction);
  current_id = tags->focused_id;
  current_is_candidate = tags->focused_is_candidate;
  tags->focused_id = tags->previous_id;
  tags->focused_is_candidate = previous_is_candidate;
  tags->previous_id = current_id;
  tags->previous_is_candidate = current_is_candidate;
  tags->last_change_direction = direction;
  tags->last_change_direction_valid = true;
  leme_publication_invalidate(tags->server);
  leme_render_workspace_transition_commit(transition);
  return true;
}

static bool leme_tags_prune_empty(struct leme_tags *tags,
                                  struct leme_tag *tag) {
  uint16_t id;

  if (tag == NULL || tag->id <= tags->initial_tags ||
      leme_tag_id_special(tag->id) || !wl_list_empty(&tag->views)) {
    return false;
  }
  id = tag->id;
  if (tags->focused_id == id && !tags->focused_is_candidate) {
    tags->focused_is_candidate = true;
  }
  if (tags->previous_valid && tags->previous_id == id &&
      !tags->previous_is_candidate) {
    tags->previous_is_candidate = true;
  }
  tags->table[id] = NULL;
  tags->memory[id] = (struct leme_tag_memory){
      .kind = tag->layout.kind,
      .mfact = tag->layout.mfact,
      .nmaster = tag->layout.nmaster,
      .valid = true,
  };
  leme_public_server_invalidate(tags->server);
  leme_layout_finish(&tag->layout);
  free(tag);
  return true;
}

bool leme_tags_remove_empty(struct leme_tags *tags, uint16_t id) {
  if (id == 0 || id > tags->max_tags || id <= tags->initial_tags ||
      tags->table[id] == NULL) {
    return false;
  }
  return leme_tags_prune_empty(tags, tags->table[id]);
}

static bool leme_tags_reorder(struct leme_tags *tags, uint16_t from,
                              uint16_t to, bool swap) {
  uint16_t ids[LEME_TAGS_RING_MAX];

  leme_tags_leave_special(tags);
  const size_t count = leme_tags_navigable(tags, ids, LEME_ARRAY_LENGTH(ids));
  size_t source = count;
  size_t target = count;

  for (size_t index = 0; index < count; index++) {
    if (ids[index] == from) {
      source = index;
    }
    if (ids[index] == to) {
      target = index;
    }
  }
  if (source == count || target == count || source == target) {
    return false;
  }
  if (tags->focused_is_candidate) {
    if (materialize(tags, tags->focused_id) == NULL) {
      return false;
    }
    tags->focused_is_candidate = false;
  }
  struct leme_tag *moved = tags->table[from];
  const struct leme_tag *focused = tags->table[tags->focused_id];
  const struct leme_tag *previous =
      tags->previous_valid ? tags->table[tags->previous_id] : NULL;

  if (swap) {
    tags->table[from] = tags->table[to];
    tags->table[from]->id = from;
  }
  for (size_t index = source; !swap && index != target;) {
    const size_t next = source < target ? index + 1 : index - 1;

    tags->table[ids[index]] = tags->table[ids[next]];
    tags->table[ids[index]]->id = ids[index];
    index = next;
  }
  tags->table[to] = moved;
  moved->id = to;
  tags->focused_id = focused->id;
  if (previous != NULL) {
    tags->previous_id = previous->id;
  }
  for (size_t index = 0; index < count; index++) {
    (void)leme_tags_prune_empty(tags, tags->table[ids[index]]);
  }
  leme_public_server_invalidate(tags->server);
  leme_publication_invalidate(tags->server);
  return true;
}

bool leme_tags_move(struct leme_tags *tags, uint16_t from, uint16_t to) {
  return leme_tags_reorder(tags, from, to, false);
}

bool leme_tags_swap(struct leme_tags *tags, uint16_t first, uint16_t second) {
  return leme_tags_reorder(tags, first, second, true);
}

bool leme_tags_assign_view_to(struct leme_tags *tags, struct leme_view *view,
                              uint16_t id) {
  struct leme_tag *tag;

  if (tags == NULL || view == NULL || leme_ownership_tag(view) != NULL ||
      !leme_tags_id_valid(tags, id)) {
    return false;
  }
  tag = materialize(tags, id);
  if (tag == NULL) {
    return false;
  }
  if (tags->server == NULL) {
    tags->server = view->server;
  }
  if (id == tags->focused_id) {
    tags->focused_is_candidate = false;
  }
  leme_ownership_commit_tag(view, tag);
  wl_list_insert(&tag->views, &view->tag_link);
  if (!view->floating) {
    leme_layout_add_view(&tag->layout, leme_tags_insert_anchor(tag, view),
                         view);
  }
  return true;
}

bool leme_tags_adopt_view(struct leme_tags *destination, struct leme_view *view,
                          uint16_t id) {
  struct leme_tags *source_tags;
  struct leme_tag *source;
  struct leme_tag *target;

  if (destination == NULL || view == NULL || leme_ownership_tag(view) == NULL) {
    return false;
  }
  if (id == 0) {
    id = destination->focused_id;
  }
  if (!leme_tags_id_valid(destination, id)) {
    id = destination->max_tags;
  }
  source = leme_ownership_tag(view);
  source_tags = source->owner;
  target = materialize(destination, id);
  if (target == NULL) {
    return false;
  }
  if (source == target) {
    return true;
  }
  leme_container_remove_view(view);
  if (!view->floating && !view->detached) {
    leme_layout_remove_view(&source->layout, view);
  }
  if (source->focused_view == view) {
    source->focused_view =
        leme_tags_recent_view(view->server, source, view, false);
  }
  wl_list_remove(&view->tag_link);
  leme_ownership_replace_tag(view, source, target);
  wl_list_insert(&target->views, &view->tag_link);
  if (!view->floating && !view->detached) {
    leme_layout_add_view(&target->layout, leme_tags_insert_anchor(target, view),
                         view);
  }
  leme_view_refresh_layout(view, source->layout.kind);
  target->focused_view = view;
  if (target->id == destination->focused_id) {
    destination->focused_is_candidate = false;
  }
  if (source_tags != NULL && source_tags != destination) {
    (void)leme_tags_prune_empty(source_tags, source);
  }
  return true;
}

bool leme_tags_move_view(struct leme_tags *tags, struct leme_view *view,
                         uint16_t id) {
  struct leme_tag *source;
  struct leme_tag *destination;

  if (view == NULL || leme_ownership_tag(view) == NULL ||
      !leme_tags_id_valid(tags, id)) {
    return false;
  }
  destination = materialize(tags, id);
  if (destination == NULL) {
    return false;
  }
  source = leme_ownership_tag(view);
  if (source == destination) {
    return true;
  }
  leme_container_remove_view(view);
  if (!view->floating) {
    leme_layout_remove_view(&source->layout, view);
  }
  if (source->focused_view == view) {
    source->focused_view =
        leme_tags_recent_view(view->server, source, view, false);
  }
  wl_list_remove(&view->tag_link);
  leme_ownership_replace_tag(view, source, destination);
  wl_list_insert(&destination->views, &view->tag_link);
  if (!view->floating) {
    leme_layout_add_view(&destination->layout,
                         leme_tags_insert_anchor(destination, view), view);
  }
  leme_view_refresh_layout(view, source->layout.kind);
  destination->focused_view = view;
  (void)leme_tags_prune_empty(tags, source);
  return true;
}

struct leme_view *leme_tag_fullscreen_view(const struct leme_tag *tag) {
  if (tag == NULL) {
    return NULL;
  }
  struct leme_view *view = NULL;
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view->mapped && view->fullscreen) {
      return view;
    }
  }
  return NULL;
}

struct leme_view *leme_tags_directional_view(const struct leme_tags *tags,
                                             const struct leme_view *origin,
                                             enum leme_direction direction,
                                             bool tiled_only) {
  struct leme_layout_candidate *candidates;
  struct leme_view *fullscreen = NULL;
  struct leme_view *view;
  struct leme_view *result;
  struct leme_tag *tag;
  size_t count = 0;
  size_t index = 0;

  if (tags == NULL || tags->focused_is_candidate || tags->focused_id == 0 ||
      tags->focused_id > tags->max_tags) {
    return NULL;
  }
  tag = tags->table[tags->focused_id];
  if (tag == NULL) {
    return NULL;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view->mapped && view->fullscreen) {
      fullscreen = view;
      break;
    }
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (!leme_ownership_focus_eligible(view) || view->detached ||
        (fullscreen != NULL && view != fullscreen) ||
        (tiled_only && (view->floating || view->fullscreen))) {
      continue;
    }
    count++;
  }
  if (count == 0) {
    return NULL;
  }
  candidates = calloc(count, sizeof(*candidates));
  if (candidates == NULL) {
    return NULL;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (!leme_ownership_focus_eligible(view) || view->detached ||
        (fullscreen != NULL && view != fullscreen) ||
        (tiled_only && (view->floating || view->fullscreen))) {
      continue;
    }
    if (index >= count) {
      free(candidates);
      return NULL;
    }
    candidates[index++] = (struct leme_layout_candidate){
        .view = view,
        .box = view->box,
    };
  }
  if (index != count) {
    free(candidates);
    return NULL;
  }
  result =
      leme_layout_directional_candidate(candidates, count, origin, direction);
  free(candidates);
  return result;
}

struct leme_view *
leme_tags_pointer_drop_target(const struct leme_tags *tags,
                              const struct leme_view *excluded, double layout_x,
                              double layout_y) {
  struct leme_layout_candidate *candidates;
  struct leme_view *view;
  struct leme_view *result;
  struct leme_tag *tag;
  size_t count = 0;
  size_t index = 0;

  if (tags == NULL || tags->focused_is_candidate || tags->focused_id == 0 ||
      tags->focused_id > tags->max_tags) {
    return NULL;
  }
  tag = tags->table[tags->focused_id];
  if (tag == NULL || tag->layout.kind == LEME_LAYOUT_DESKTOP) {
    return NULL;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view->mapped && view->fullscreen) {
      return NULL;
    }
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view != excluded && view->mapped && !view->unmanaged &&
        !view->floating && !view->detached && !view->fullscreen) {
      count++;
    }
  }
  if (count == 0) {
    return NULL;
  }
  candidates = calloc(count, sizeof(*candidates));
  if (candidates == NULL) {
    return NULL;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view == excluded || !view->mapped || view->unmanaged ||
        view->floating || view->detached || view->fullscreen) {
      continue;
    }
    if (index >= count) {
      free(candidates);
      return NULL;
    }
    candidates[index++] = (struct leme_layout_candidate){
        .view = view,
        .box = view->box,
    };
  }
  if (index != count) {
    free(candidates);
    return NULL;
  }
  result = leme_layout_nearest_candidate(candidates, count, layout_x, layout_y);
  free(candidates);
  return result;
}

bool leme_tags_swap_directional(struct leme_tags *tags, struct leme_view *view,
                                enum leme_direction direction) {
  struct leme_view *neighbor;

  if (tags == NULL || view == NULL || leme_ownership_tag(view) == NULL ||
      leme_view_geometry_owner(view) != LEME_VIEW_GEOMETRY_TAG_LAYOUT ||
      view->detached || view->fullscreen) {
    return false;
  }
  neighbor = leme_tags_directional_view(tags, view, direction, true);
  if (neighbor == NULL) {
    return false;
  }
  if (leme_ownership_tag(view)->layout.kind == LEME_LAYOUT_DWINDLE) {
    return leme_layout_swap_views(leme_ownership_tag(view)->layout.root, view,
                                  neighbor);
  }
  return leme_tags_swap_list_order(leme_ownership_tag(view), view, neighbor);
}

static void leme_tags_apply_box(struct leme_view *view, struct leme_box box,
                                void *data) {
  (void)data;
  leme_view_apply_layout_box(
      view, box, view->server != NULL && !view->server->arrange_instant);
}

struct leme_box leme_tags_tag_area(const struct leme_tag *tag,
                                   struct leme_box usable_box) {
  if (tag == NULL || !leme_tag_id_special(tag->id) || tag->owner == NULL ||
      tag->owner->server == NULL || tag->owner->server->config == NULL) {
    return usable_box;
  }
  struct leme_tag_settings settings = {0};

  leme_config_tag_settings(tag->owner->server->config, tag->id, &settings);
  const int shorter = usable_box.width < usable_box.height ? usable_box.width
                                                           : usable_box.height;
  const int margin =
      settings.inset < shorter / 4 ? settings.inset : shorter / 4;

  if (margin <= 0) {
    return usable_box;
  }
  return (struct leme_box){
      .x = usable_box.x + margin,
      .y = usable_box.y + margin,
      .width = usable_box.width - 2 * margin,
      .height = usable_box.height - 2 * margin,
  };
}

static struct leme_box leme_tags_area_for_count(const struct leme_tag *tag,
                                                struct leme_box usable_box,
                                                size_t count) {
  if (tag == NULL || tag->owner == NULL || tag->owner->server == NULL ||
      tag->owner->server->config == NULL) {
    return usable_box;
  }
  const struct leme_config *config = tag->owner->server->config;
  return leme_layout_tiled_area(leme_tags_tag_area(tag, usable_box),
                                &config->gap_outer, config->smart_gaps, count);
}

struct leme_box leme_tags_tiled_area(const struct leme_tag *tag,
                                     struct leme_box usable_box) {
  return leme_tags_area_for_count(
      tag, usable_box,
      tag == NULL ? 0 : leme_tags_tiled_views(tag, NULL, 0, false));
}

static void leme_tags_arrange_tag(struct leme_tag *tag,
                                  struct leme_box usable_box, int gap) {
  struct leme_view **views;
  size_t count;

  if (tag == NULL || tag->layout.kind == LEME_LAYOUT_DESKTOP) {
    return;
  }
  count = leme_tags_tiled_views(tag, NULL, 0, false);
  usable_box = leme_tags_area_for_count(tag, usable_box, count);
  if (count == 0) {
    leme_layout_arrange_subject(&tag->layout, NULL, 0, usable_box, gap,
                                leme_tags_apply_box, NULL);
    return;
  }
  views = (struct leme_view **)calloc(count, sizeof(*views));
  if (views == NULL) {
    return;
  }
  if (leme_tags_tiled_views(tag, views, count, false) != count) {
    free((void *)views);
    return;
  }
  leme_layout_arrange_subject(&tag->layout, views, count, usable_box, gap,
                              leme_tags_apply_box, NULL);
  free((void *)views);
}

void leme_tags_arrange_id(struct leme_tags *tags, uint16_t id,
                          struct leme_box usable_box, int gap) {
  if (leme_tags_id_valid(tags, id)) {
    leme_tags_arrange_tag(tags->table[id], usable_box, gap);
  }
}

void leme_tags_arrange_current(struct leme_tags *tags,
                               struct leme_box usable_box, int gap) {
  const uint16_t special = leme_tags_drawn_special(tags);

  leme_tags_arrange_tag(tags->table[leme_tags_ring_focus(tags)], usable_box,
                        gap);
  if (special != 0) {
    leme_tags_arrange_tag(tags->table[special], usable_box, gap);
  }
}

struct leme_tag_detach {
  struct leme_tag *tag;
  struct leme_view **remaining;
  size_t remaining_count;
  struct leme_box area;
  int gap;
};

bool leme_tags_prepare_detach(struct leme_view *view,
                              struct leme_tag_detach **detach) {
  struct leme_tag_detach *plan;
  struct wl_list *link;
  size_t count = 0;
  size_t index = 0;

  if (view == NULL || detach == NULL || *detach != NULL ||
      leme_ownership_tag(view) == NULL) {
    return false;
  }
  for (link = leme_ownership_tag(view)->views.next;
       link != &leme_ownership_tag(view)->views; link = link->next) {
    struct leme_view *candidate = wl_container_of(link, candidate, tag_link);

    if (candidate != view && leme_tags_view_tiled(candidate)) {
      count++;
    }
  }
  if (leme_gate_tags_prepare != NULL &&
      !leme_gate_tags_prepare(LEME_TAGS_PREPARE_DETACH_PLAN_ALLOCATION, view,
                              leme_ownership_tag(view)->owner)) {
    return false;
  }
  plan = calloc(1, sizeof(*plan));
  if (plan == NULL) {
    return false;
  }
  if (count > SIZE_MAX / sizeof(*plan->remaining)) {
    free(plan);
    return false;
  }
  if (count > 0) {
    if (leme_gate_tags_prepare != NULL &&
        !leme_gate_tags_prepare(LEME_TAGS_PREPARE_DETACH_REMAINING_ALLOCATION,
                                view, leme_ownership_tag(view)->owner)) {
      free(plan);
      return false;
    }
    plan->remaining =
        (struct leme_view **)calloc(count, sizeof(*plan->remaining));
    if (plan->remaining == NULL) {
      free(plan);
      return false;
    }
    for (link = leme_ownership_tag(view)->views.next;
         link != &leme_ownership_tag(view)->views; link = link->next) {
      struct leme_view *candidate = wl_container_of(link, candidate, tag_link);

      if (candidate != view && leme_tags_view_tiled(candidate)) {
        if (index >= count) {
          free((void *)plan->remaining);
          free(plan);
          return false;
        }
        plan->remaining[index++] = candidate;
      }
    }
    if (index != count) {
      free((void *)plan->remaining);
      free(plan);
      return false;
    }
  }
  plan->tag = leme_ownership_tag(view);
  plan->remaining_count = count;
  if (leme_ownership_tag(view)->owner != NULL &&
      leme_ownership_tag(view)->owner->output != NULL) {
    plan->area = leme_tags_area_for_count(
        plan->tag, plan->tag->owner->output->usable_box, count);
  }
  if (leme_ownership_tag(view)->owner != NULL &&
      leme_ownership_tag(view)->owner->server != NULL &&
      leme_ownership_tag(view)->owner->server->config != NULL) {
    plan->gap = leme_ownership_tag(view)->owner->server->config->gap;
  }
  *detach = plan;
  return true;
}

void leme_tags_commit_detach(struct leme_view *view,
                             struct leme_tag_detach **detach) {
  struct leme_tag_detach *plan;
  struct leme_tag *tag;
  struct leme_tags *tags;

  if (view == NULL || detach == NULL || *detach == NULL) {
    return;
  }
  plan = *detach;
  *detach = NULL;
  tag = plan->tag;
  tags = tag == NULL ? NULL : tag->owner;
  assert(tag != NULL && leme_ownership_tag(view) == tag);
  leme_container_remove_view(view);
  if (!view->floating) {
    leme_layout_remove_view(&tag->layout, view);
  }
  if (tag->focused_view == view) {
    tag->focused_view = leme_tags_recent_view(view->server, tag, view, false);
  }
  wl_list_remove(&view->tag_link);
  wl_list_init(&view->tag_link);
  leme_ownership_release_tag(view, tag);
  if (tags != NULL && tags->output != NULL && leme_tag_drawn(tag)) {
    leme_layout_arrange_subject(&tag->layout, plan->remaining,
                                plan->remaining_count, plan->area, plan->gap,
                                leme_tags_apply_box, NULL);
  }
  if (tags != NULL) {
    (void)leme_tags_prune_empty(tags, tag);
  }
  free((void *)plan->remaining);
  free(plan);
}

void leme_tags_discard_detach(struct leme_tag_detach **detach) {
  if (detach == NULL || *detach == NULL) {
    return;
  }
  free((void *)(*detach)->remaining);
  free(*detach);
  *detach = NULL;
}

struct leme_tag_materialize {
  struct leme_tags *tags;
  struct leme_tag *tag;
  bool owned;
};

bool leme_tags_prepare_materialize(struct leme_tags *tags, uint16_t id,
                                   struct leme_tag_materialize **slot) {
  struct leme_tag_materialize *plan;
  struct leme_tag *tag;

  if (tags == NULL || slot == NULL || *slot != NULL || id == 0 ||
      id > tags->max_tags || tags->table == NULL) {
    return false;
  }
  plan = calloc(1, sizeof(*plan));
  if (plan == NULL) {
    return false;
  }
  tag = tags->table[id];
  if (tag == NULL) {
    if (leme_gate_tags_prepare != NULL &&
        !leme_gate_tags_prepare(LEME_TAGS_PREPARE_MATERIALIZE_TAG_ALLOCATION,
                                NULL, tags)) {
      free(plan);
      return false;
    }
    tag = calloc(1, sizeof(*tag));
    if (tag == NULL) {
      free(plan);
      return false;
    }
    leme_tag_init(tags, tag, id);
    plan->owned = true;
  }
  plan->tags = tags;
  plan->tag = tag;
  *slot = plan;
  return true;
}

struct leme_tag *
leme_tags_materialize_target(const struct leme_tag_materialize *plan) {
  return plan == NULL ? NULL : plan->tag;
}

void leme_tags_commit_materialize(struct leme_tag_materialize **slot) {
  struct leme_tag_materialize *plan;

  assert(slot != NULL && *slot != NULL);
  plan = *slot;
  *slot = NULL;
  if (plan->owned) {
    assert(plan->tags->table[plan->tag->id] == NULL);
    plan->tags->table[plan->tag->id] = plan->tag;
    leme_public_server_invalidate(plan->tags->server);
    plan->owned = false;
  }
  free(plan);
}

void leme_tags_discard_materialize(struct leme_tag_materialize **slot) {
  struct leme_tag_materialize *plan;

  if (slot == NULL || *slot == NULL) {
    return;
  }
  plan = *slot;
  *slot = NULL;
  if (plan->owned) {
    leme_layout_finish(&plan->tag->layout);
    free(plan->tag);
  }
  free(plan);
}

void leme_tags_attach_floating_prepared(struct leme_tag *tag,
                                        struct leme_view *view, bool focused) {
  struct leme_tags *tags;

  assert(tag != NULL && view != NULL && view->floating &&
         leme_ownership_kind(view) == LEME_VIEW_OWNER_NONE);
  tags = tag->owner;
  leme_ownership_commit_tag(view, tag);
  wl_list_insert(&tag->views, &view->tag_link);
  if (focused) {
    tag->focused_view = view;
  }
  if (tags != NULL && tag->id == tags->focused_id) {
    tags->focused_is_candidate = false;
  }
}

void leme_tags_remove_view(struct leme_view *view) {
  struct leme_tag *tag;
  struct leme_tags *tags;

  leme_container_remove_view(view);
  if (leme_ownership_tag(view) == NULL) {
    return;
  }
  tag = leme_ownership_tag(view);
  tags = tag->owner;
  if (!view->floating) {
    leme_layout_remove_view(&tag->layout, view);
  }
  if (tag->focused_view == view) {
    tag->focused_view = leme_tags_recent_view(view->server, tag, view, false);
  }
  wl_list_remove(&view->tag_link);
  wl_list_init(&view->tag_link);
  leme_ownership_release_tag(view, tag);
  if (tags != NULL) {
    (void)leme_tags_prune_empty(tags, tag);
  }
}

static void leme_tags_refresh_visibility_with_focus(struct leme_tags *tags,
                                                    bool update_focus) {
  struct leme_tag *current;
  struct leme_view *fullscreen;
  struct leme_view *focus = NULL;
  struct leme_view *view;

  if (tags == NULL) {
    return;
  }
  leme_view_refresh_reconcile(tags->server);
  leme_view_refresh_desktop(tags->server);
  current = tags->focused_is_candidate ? NULL : tags->table[tags->focused_id];
  fullscreen = leme_tag_fullscreen_view(current);
  if (current != NULL && leme_ownership_focus_eligible(current->focused_view) &&
      (fullscreen == NULL || current->focused_view == fullscreen ||
       leme_view_is_transient_of(current->focused_view, fullscreen))) {
    focus = current->focused_view;
  }
  for (uint16_t id = 1; id != 0; id = leme_tags_next_id(tags, id)) {
    struct leme_tag *tag = tags->table[id];

    if (tag == NULL) {
      continue;
    }
    const bool drawn = leme_tag_drawn(tag);
    const struct leme_view *mask = drawn ? leme_tag_fullscreen_view(tag) : NULL;

    if (tag->containers.next != NULL) {
      struct leme_container *container = NULL;
      wl_list_for_each(container, &tag->containers, link) {
        leme_render_container_set_visible(container, drawn && mask == NULL &&
                                                         !container->minimized);
      }
    }
    wl_list_for_each(view, &tag->views, tag_link) {
      const bool visible = leme_ownership_scene_visible(view) && drawn &&
                           (mask == NULL || mask == view ||
                            leme_view_is_transient_of(view, mask));

      leme_render_view_update_layer(view);
      leme_render_set_view_visible(view, visible);
      if (visible && focus == NULL && tag == current) {
        focus = view;
      }
    }
  }
  if (tags->server != NULL) {
    leme_input_pointer_rebase(tags->server);
  }
  if (!update_focus || (tags->server != NULL && tags->output != NULL &&
                        tags->server->focused_output != tags->output)) {
    return;
  }
  if (fullscreen == NULL && leme_desk_focused(tags->server)) {
    return;
  }
  if (focus != NULL) {
    leme_view_focus_ex(focus, current->layout.kind != LEME_LAYOUT_DESKTOP);
  } else if (tags->server != NULL &&
             !leme_layer_keyboard_is_exclusive(tags->server)) {
    leme_layer_release_for_view(tags->server);
    leme_view_clear_focus(tags->server);
  }
}

void leme_tags_refresh_visibility(struct leme_tags *tags) {
  struct leme_server *server = tags == NULL ? NULL : tags->server;
  leme_view_refresh_begin(server);
  leme_tags_refresh_visibility_with_focus(tags, true);
  leme_view_refresh_end(server);
  if (tags != NULL) {
    leme_overview_refresh(tags->output);
  }
}

void leme_tags_refresh_visibility_passive(struct leme_tags *tags) {
  struct leme_server *server = tags == NULL ? NULL : tags->server;
  leme_view_refresh_begin(server);
  leme_tags_refresh_visibility_with_focus(tags, false);
  leme_view_refresh_end(server);
  if (tags != NULL) {
    leme_overview_refresh(tags->output);
  }
}

static size_t leme_tags_collect_members(const struct leme_tags *tags,
                                        uint16_t candidate, uint16_t *ids,
                                        size_t capacity) {
  size_t count = 0;
  uint16_t id;

  if (tags == NULL || tags->table == NULL) {
    return 0;
  }
  for (id = 1; id <= tags->max_tags; id++) {
    const bool member =
        tags->table[id] != NULL ||
        (leme_tags_ring_candidate(tags) && leme_tags_ring_focus(tags) == id) ||
        id == candidate;

    if (!member) {
      continue;
    }
    if (ids != NULL && count < capacity) {
      ids[count] = id;
    }
    count++;
  }
  return count;
}

size_t leme_tags_navigable(const struct leme_tags *tags, uint16_t *ids,
                           size_t capacity) {
  return leme_tags_collect_members(tags, 0, ids, capacity);
}

double leme_tags_ring_wrap(double position, size_t count) {
  double wrapped;

  if (!isfinite(position) || count <= 1) {
    return 0.0;
  }
  wrapped = fmod(position, (double)count);
  if (wrapped < 0.0) {
    wrapped += (double)count;
  }
  if (wrapped >= (double)count || !isfinite(wrapped)) {
    wrapped = 0.0;
  }
  return wrapped;
}

size_t leme_tags_ring(const struct leme_tags *tags,
                      enum leme_tag_change_direction direction, uint16_t *ids,
                      size_t capacity) {
  uint16_t candidate = 0;
  size_t count;
  uint16_t wrap_id;

  if (tags == NULL || tags->table == NULL || leme_tags_ring_focus(tags) == 0 ||
      leme_tags_ring_focus(tags) > tags->max_tags) {
    return 0;
  }
  wrap_id = leme_tags_backward_wrap_id(tags);
  if (!leme_tags_ring_candidate(tags) &&
      (direction == LEME_TAG_CHANGE_FORWARD ||
       direction == LEME_TAG_CHANGE_BACKWARD)) {
    uint16_t walk = leme_tags_ring_focus(tags);
    size_t step;

    for (step = 0; step < tags->max_tags; step++) {
      walk = direction > 0 ? (walk == tags->max_tags ? 1 : (uint16_t)(walk + 1))
                           : (walk == 1 ? wrap_id : (uint16_t)(walk - 1));
      if (tags->table[walk] == NULL) {
        candidate = walk;
        break;
      }
    }
  }
  count = leme_tags_collect_members(tags, candidate, ids, capacity);
  return count > capacity ? capacity : count;
}

size_t leme_tags_occupied_ring(const struct leme_tags *tags, uint16_t *ids,
                               size_t capacity) {
  size_t count = 0;
  uint16_t id;

  for (id = 1; id <= tags->max_tags && count < capacity; id++) {
    if (id == leme_tags_ring_focus(tags) ||
        leme_tags_occupied(tags->table[id])) {
      ids[count++] = id;
    }
  }
  return count;
}

static bool leme_tags_ring_index(const struct leme_tags *tags, uint16_t tag_id,
                                 size_t *index_out) {
  uint16_t ids[LEME_TAGS_RING_MAX];
  size_t count;
  size_t i;

  if (tags == NULL) {
    return false;
  }
  count = leme_tags_ring(tags, LEME_TAG_CHANGE_FORWARD, ids,
                         LEME_ARRAY_LENGTH(ids));
  for (i = 0; i < count; i++) {
    if (ids[i] == tag_id) {
      if (index_out != NULL) {
        *index_out = i;
      }
      return true;
    }
  }
  return false;
}

double leme_tags_position(const struct leme_tags *tags) {
  size_t index = 0;

  if (tags == NULL) {
    return 0.0;
  }
  if (tags->position_active) {
    return tags->position;
  }
  if (leme_tags_ring_index(tags, leme_tags_ring_focus(tags), &index)) {
    return (double)index;
  }
  return 0.0;
}

void leme_tags_position_set(struct leme_tags *tags, double position) {
  if (tags == NULL) {
    return;
  }
  tags->position = position;
  tags->position_active = true;
}
