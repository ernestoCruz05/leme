#ifndef LEME_TAG_H
#define LEME_TAG_H

#include "core/leme.h"
#include "workspace/layout.h"

#include <wayland-server-core.h>

struct leme_config;
struct leme_output;
struct leme_server;
struct leme_view;

struct leme_tags;
struct leme_tag_detach;
struct leme_tag_materialize;

struct leme_tags_resize {
  struct leme_tags *tags;
  uint16_t max_tags;
};

enum leme_tags_prepare_checkpoint {
  LEME_TAGS_PREPARE_DETACH_PLAN_ALLOCATION,
  LEME_TAGS_PREPARE_DETACH_REMAINING_ALLOCATION,
  LEME_TAGS_PREPARE_MATERIALIZE_TAG_ALLOCATION,
};

enum leme_tag_change_direction {
  LEME_TAG_CHANGE_BACKWARD = -1,
  LEME_TAG_CHANGE_NONE = 0,
  LEME_TAG_CHANGE_FORWARD = 1,
};

#define LEME_TAGS_MAX 64
#define LEME_TAG_SPECIAL (LEME_TAGS_MAX + 1)
#define LEME_SPECIAL_NAMED_MAX 7
#define LEME_TAG_SPECIAL_LAST (LEME_TAG_SPECIAL + LEME_SPECIAL_NAMED_MAX)
#define LEME_SPECIAL_NAME_MAX 32

static inline bool leme_tag_id_special(uint16_t id) {
  return id >= LEME_TAG_SPECIAL && id <= LEME_TAG_SPECIAL_LAST;
}

struct leme_tag_memory {
  enum leme_layout_kind kind;
  double mfact;
  uint16_t nmaster;
  bool valid;
};

struct leme_tag {
  uint16_t id;
  struct leme_tags *owner;
  struct leme_layout layout;
  struct wl_list views;
  struct wl_list containers;
  struct leme_view *focused_view;
};

#define LEME_TAGS_RING_MAX 65

struct leme_tags {
  struct leme_server *server;
  struct leme_output *output;
  uint16_t initial_tags;
  uint16_t max_tags;
  uint16_t focused_id;
  bool focused_is_candidate;
  uint16_t previous_id;
  bool previous_is_candidate;
  bool previous_valid;
  double position;
  bool position_active;
  enum leme_tag_change_direction last_change_direction;
  bool last_change_direction_valid;
  struct leme_tag **table;
  struct leme_tag_memory memory[LEME_TAG_SPECIAL_LAST + 1];
  uint16_t under_id;
  uint16_t special_drawn;
};

bool leme_tags_init(struct leme_tags *tags, uint16_t initial_tags,
                    uint16_t max_tags);
void leme_tags_finish(struct leme_tags *tags);
uint16_t leme_tags_next_id(const struct leme_tags *tags, uint16_t id);
bool leme_tags_id_valid(const struct leme_tags *tags, uint16_t id);
uint16_t leme_tags_ring_focus(const struct leme_tags *tags);
void leme_tags_set_special(struct leme_tags *tags, uint16_t id);
uint16_t leme_tags_drawn_special(const struct leme_tags *tags);
bool leme_tags_exchange_special(struct leme_tags *first,
                                struct leme_tags *second, uint16_t id);
bool leme_tag_drawn(const struct leme_tag *tag);
struct leme_box leme_tags_tag_area(const struct leme_tag *tag,
                                   struct leme_box usable_box);
bool leme_tags_can_set_max(const struct leme_tags *tags, uint16_t max_tags);
bool leme_tags_prepare_set_max(struct leme_tags *tags, uint16_t max_tags,
                               struct leme_tags_resize *resize);
void leme_tags_commit_set_max(struct leme_tags_resize *resize);
void leme_tags_discard_set_max(struct leme_tags_resize *resize);
struct leme_tag *leme_tags_focus_id(struct leme_tags *tags, uint16_t id);
struct leme_tag *
leme_tags_focus_id_direction(struct leme_tags *tags, uint16_t id,
                             enum leme_tag_change_direction direction);
struct leme_tag *leme_tags_step(struct leme_tags *tags,
                                enum leme_tag_change_direction direction);
struct leme_tag *
leme_tags_step_occupied(struct leme_tags *tags,
                        enum leme_tag_change_direction direction);
uint16_t leme_tags_adjacent_id(const struct leme_tags *tags,
                               enum leme_tag_change_direction direction);
bool leme_tags_focus_last(struct leme_tags *tags);
bool leme_tags_restore_focus(struct leme_tags *tags, uint16_t id);
bool leme_tags_remove_empty(struct leme_tags *tags, uint16_t id);
bool leme_tags_move(struct leme_tags *tags, uint16_t from, uint16_t to);
bool leme_tags_swap(struct leme_tags *tags, uint16_t first, uint16_t second);
bool leme_tags_assign_view_to(struct leme_tags *tags, struct leme_view *view,
                              uint16_t id);
struct leme_view *leme_tags_insert_anchor(const struct leme_tag *tag,
                                          const struct leme_view *added);
bool leme_tags_move_view(struct leme_tags *tags, struct leme_view *view,
                         uint16_t id);
bool leme_tags_adopt_view(struct leme_tags *destination, struct leme_view *view,
                          uint16_t id);
struct leme_view *leme_tag_fullscreen_view(const struct leme_tag *tag);
struct leme_view *leme_tags_directional_view(const struct leme_tags *tags,
                                             const struct leme_view *origin,
                                             enum leme_direction direction,
                                             bool tiled_only);
struct leme_view *
leme_tags_pointer_drop_target(const struct leme_tags *tags,
                              const struct leme_view *excluded, double layout_x,
                              double layout_y);
bool leme_tags_swap_list_order(struct leme_tag *tag, struct leme_view *first,
                               struct leme_view *second);
bool leme_tags_swap_directional(struct leme_tags *tags, struct leme_view *view,
                                enum leme_direction direction);
struct leme_box leme_tags_tiled_area(const struct leme_tag *tag,
                                     struct leme_box usable_box);
void leme_tags_arrange_current(struct leme_tags *tags,
                               struct leme_box usable_box, int gap);
void leme_tags_arrange_id(struct leme_tags *tags, uint16_t id,
                          struct leme_box usable_box, int gap);
bool leme_tags_prepare_detach(struct leme_view *view,
                              struct leme_tag_detach **detach);
void leme_tags_commit_detach(struct leme_view *view,
                             struct leme_tag_detach **detach);
void leme_tags_discard_detach(struct leme_tag_detach **detach);
bool leme_tags_prepare_materialize(struct leme_tags *tags, uint16_t id,
                                   struct leme_tag_materialize **plan);
struct leme_tag *
leme_tags_materialize_target(const struct leme_tag_materialize *plan);
void leme_tags_commit_materialize(struct leme_tag_materialize **plan);
void leme_tags_discard_materialize(struct leme_tag_materialize **plan);
void leme_tags_attach_floating_prepared(struct leme_tag *tag,
                                        struct leme_view *view, bool focused);
void leme_tags_remove_view(struct leme_view *view);
void leme_tags_refresh_visibility(struct leme_tags *tags);
void leme_tags_refresh_visibility_passive(struct leme_tags *tags);
bool leme_tags_set_layout(struct leme_tags *tags, enum leme_layout_kind kind);
bool leme_tag_set_layout(struct leme_tag *tag, enum leme_layout_kind kind);
bool leme_tags_cycle_layout(struct leme_tags *tags);
enum leme_layout_kind leme_tags_id_layout(const struct leme_tags *tags,
                                          uint16_t id);
void leme_tags_apply_settings(struct leme_tags *tags,
                              const struct leme_config *previous,
                              const struct leme_config *next);
size_t leme_tags_navigable(const struct leme_tags *tags, uint16_t *ids,
                           size_t capacity);
double leme_tags_ring_wrap(double position, size_t count);
size_t leme_tags_ring(const struct leme_tags *tags,
                      enum leme_tag_change_direction direction, uint16_t *ids,
                      size_t capacity);
size_t leme_tags_occupied_ring(const struct leme_tags *tags, uint16_t *ids,
                               size_t capacity);
double leme_tags_position(const struct leme_tags *tags);
void leme_tags_position_set(struct leme_tags *tags, double position);
#endif
