#include "overview/overview.h"

#include "config/config.h"
#include "core/server.h"
#include "desktop/owner.h"
#include "desktop/pixels.h"
#include "input/input.h"
#include "output/output.h"
#include "protocols/desktop.h"
#include "protocols/input.h"
#include "render/animation.h"
#include "render/render.h"
#include "render/workspace_transition.h"
#include "shell/special.h"
#include "shell/view.h"
#include "workspace/tag.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>

#define LEME_OVERVIEW_COLUMNS 5
#define LEME_OVERVIEW_LABEL 28
#define LEME_OVERVIEW_RING 3
#define LEME_OVERVIEW_DRAG 8.0
#define LEME_OVERVIEW_DIM 0.6f
#define LEME_OVERVIEW_CARD 0.08f
#define LEME_OVERVIEW_WINDOWS 64

struct leme_overview_slot {
  uint16_t id;
  struct leme_box box;
  struct leme_box strip;
  struct leme_box shown;
  struct leme_box from;
  struct leme_box to;
  float alpha;
  float alpha_from;
  float alpha_to;
  struct wlr_scene_tree *frame;
  struct wlr_scene_rect *card;
  struct wl_array bases;
};

struct leme_overview {
  struct leme_output *output;
  enum leme_overview_layout layout;
  struct wlr_scene_tree *tree;
  struct wlr_scene_tree *chrome;
  struct wlr_scene_tree *ring;
  struct wlr_scene_tree *window_ring;
  struct wlr_scene_tree *carry_ring;
  struct wlr_scene_tree *drop_ring;
  struct wlr_scene_tree *motion;
  struct leme_view *window;
  struct leme_view *focus;
  struct leme_view *held;
  struct leme_view *carried;
  size_t drop;
  struct wlr_scene_rect *dim;
  struct wl_event_source *settled;
  struct leme_overview_slot slots[LEME_TAGS_RING_MAX];
  size_t count;
  size_t columns;
  size_t selected;
  size_t pressed;
  size_t lifted;
  size_t over;
  double press_x;
  double press_y;
  float dim_alpha;
  float dim_from;
  float dim_to;
  uint16_t picked;
  double progress;
  double target;
  bool dragging;
  bool moved;
  bool building;
  bool closing;
  bool scrubbing;
};

static const struct leme_desk_owner leme_overview_owner;

static bool leme_overview_busy(const struct leme_overview *overview) {
  return overview->closing || overview->scrubbing;
}

static int leme_overview_scaled(int length, int from, int to) {
  const int scaled = (int)((int64_t)length * to / from);

  return scaled < 1 ? 1 : scaled;
}

static void leme_overview_layout_strip(struct leme_overview *overview) {
  const struct leme_box usable = leme_output_usable_box(overview->output);
  const struct leme_box full = leme_output_full_box(overview->output);
  const struct leme_config *config = overview->output->server->config;
  const int count = (int)overview->count;
  const int margin = usable.width / 40 < 8 ? 8 : usable.width / 40;
  int small = (usable.width - margin * (count + 1)) / count;

  if (small > usable.width / 5) {
    small = usable.width / 5;
  }
  if (small < 1) {
    small = 1;
  }
  const int small_height = leme_overview_scaled(small, full.width, full.height);
  const int band = small_height + LEME_OVERVIEW_LABEL;
  const bool top = config->overview.strip == LEME_OVERVIEW_STRIP_TOP;
  const int band_y =
      top ? usable.y + margin : usable.y + usable.height - margin - band;
  const int row_width = count * small + (count - 1) * margin;
  const int room_width = usable.width - 2 * margin;
  const int room_height = usable.height - band - 3 * margin;
  int height = room_height < 1 ? 1 : room_height;
  int width = leme_overview_scaled(height, full.height, full.width);

  if (width > room_width && room_width > 0) {
    width = room_width;
    height = leme_overview_scaled(width, full.width, full.height);
  }
  overview->columns = overview->count;
  for (int index = 0; index < count; index++) {
    overview->slots[index].strip = (struct leme_box){
        .x = usable.x + (usable.width - row_width) / 2 +
             index * (small + margin),
        .y = band_y,
        .width = small,
        .height = small_height,
    };
    overview->slots[index].box = overview->slots[index].strip;
  }
  if (overview->lifted >= overview->count &&
      overview->selected < overview->count) {
    overview->slots[overview->selected].box = (struct leme_box){
        .x = usable.x + (usable.width - width) / 2,
        .y = (top ? band_y + band + margin : usable.y + margin) +
             (room_height - height) / 2,
        .width = width,
        .height = height,
    };
  }
}

static void leme_overview_layout(struct leme_overview *overview) {
  if (overview->layout == LEME_OVERVIEW_LAYOUT_STRIP) {
    leme_overview_layout_strip(overview);
    return;
  }
  const struct leme_box usable = leme_output_usable_box(overview->output);
  const struct leme_box full = leme_output_full_box(overview->output);
  const int count = (int)overview->count;
  const int rows = (count + LEME_OVERVIEW_COLUMNS - 1) / LEME_OVERVIEW_COLUMNS;
  const int columns = (count + rows - 1) / rows;
  const int margin = usable.width / 40 < 8 ? 8 : usable.width / 40;
  int width = (usable.width - margin * (columns + 1)) / columns;
  const int room =
      (usable.height - margin * (rows + 1)) / rows - LEME_OVERVIEW_LABEL;

  if (width > usable.width * 2 / 5) {
    width = usable.width * 2 / 5;
  }
  int height = (int)((int64_t)width * full.height / full.width);
  const int lane = (usable.height - LEME_OVERVIEW_LABEL - 16) * 20 / 67;
  const int limit = rows == 1 && lane < room ? lane : room;
  if (height > limit) {
    height = limit;
    width = (int)((int64_t)height * full.width / full.height);
  }
  if (width < 1) {
    width = 1;
  }
  if (height < 1) {
    height = 1;
  }
  const int grid = rows * (height + LEME_OVERVIEW_LABEL) + (rows - 1) * margin;

  overview->columns = (size_t)columns;
  for (int index = 0; index < count; index++) {
    const int row = index / columns;
    const int in_row = row == rows - 1 ? count - columns * (rows - 1) : columns;
    const int row_width = in_row * width + (in_row - 1) * margin;

    overview->slots[index].box = (struct leme_box){
        .x = usable.x + (usable.width - row_width) / 2 +
             (index % columns) * (width + margin),
        .y = usable.y + (usable.height - grid) / 2 +
             row * (height + LEME_OVERVIEW_LABEL + margin),
        .width = width,
        .height = height,
    };
    overview->slots[index].strip = overview->slots[index].box;
  }
}

static struct wlr_scene_tree *
leme_overview_frame(struct leme_overview *overview, struct leme_box box,
                    int gap) {
  const struct leme_config *config = overview->output->server->config;
  const struct leme_box edges[] = {
      {box.x - gap, box.y - gap, box.width + 2 * gap, LEME_OVERVIEW_RING},
      {box.x - gap, box.y + box.height + gap - LEME_OVERVIEW_RING,
       box.width + 2 * gap, LEME_OVERVIEW_RING},
      {box.x - gap, box.y - gap, LEME_OVERVIEW_RING, box.height + 2 * gap},
      {box.x + box.width + gap - LEME_OVERVIEW_RING, box.y - gap,
       LEME_OVERVIEW_RING, box.height + 2 * gap},
  };
  struct wlr_scene_tree *tree = wlr_scene_tree_create(overview->chrome);

  if (tree == NULL) {
    return NULL;
  }
  for (size_t edge = 0; edge < LEME_ARRAY_LENGTH(edges); edge++) {
    struct wlr_scene_rect *rect = wlr_scene_rect_create(
        tree, edges[edge].width, edges[edge].height, config->border_active);

    if (rect != NULL) {
      wlr_scene_node_set_position(&rect->node, edges[edge].x, edges[edge].y);
    }
  }
  return tree;
}

static void leme_overview_select(struct leme_overview *overview, size_t index) {
  static const float card[4] = {LEME_OVERVIEW_CARD, LEME_OVERVIEW_CARD,
                                LEME_OVERVIEW_CARD, LEME_OVERVIEW_CARD};
  const struct leme_box box = overview->slots[index].strip;

  overview->selected = index;
  if (overview->ring != NULL) {
    wlr_scene_node_destroy(&overview->ring->node);
  }
  overview->ring = leme_overview_frame(overview, box, 2 * LEME_OVERVIEW_RING);
  if (overview->ring != NULL &&
      overview->layout == LEME_OVERVIEW_LAYOUT_STRIP &&
      overview->lifted >= overview->count) {
    (void)leme_desk_pixels_rect(overview->ring, box, card, 8, false);
  }
}

static struct leme_tag *
leme_overview_big(const struct leme_overview *overview) {
  if (overview->layout != LEME_OVERVIEW_LAYOUT_STRIP ||
      overview->lifted < overview->count ||
      overview->selected >= overview->count) {
    return NULL;
  }
  return overview->output->tags.table[overview->slots[overview->selected].id];
}

static bool leme_overview_holds(const struct leme_tag *tag,
                                const struct leme_view *wanted) {
  const struct leme_view *view = NULL;

  if (tag == NULL || wanted == NULL) {
    return false;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    if (view == wanted) {
      return leme_ownership_scene_visible(view);
    }
  }
  return false;
}

static struct leme_box
leme_overview_window_box(const struct leme_overview *overview,
                         const struct leme_view *view) {
  const struct leme_box full = leme_output_full_box(overview->output);
  const struct leme_box slot = overview->slots[overview->selected].box;
  const int left =
      slot.x + (int)((int64_t)(view->box.x - full.x) * slot.width / full.width);
  const int top = slot.y + (int)((int64_t)(view->box.y - full.y) * slot.height /
                                 full.height);

  return (struct leme_box){
      .x = left,
      .y = top,
      .width = leme_overview_scaled(view->box.width, full.width, slot.width),
      .height =
          leme_overview_scaled(view->box.height, full.height, slot.height),
  };
}

static struct leme_view *
leme_overview_window_at(const struct leme_overview *overview, double x,
                        double y) {
  const struct leme_tag *tag = leme_overview_big(overview);
  struct leme_view *only = leme_tag_fullscreen_view(tag);
  struct leme_view *view = NULL;

  if (tag == NULL) {
    return NULL;
  }
  for (int floating = 1; floating >= 0; floating--) {
    wl_list_for_each(view, &tag->views, tag_link) {
      if (!leme_ownership_scene_visible(view) ||
          (only != NULL && view != only) ||
          (view->floating ? 1 : 0) != floating) {
        continue;
      }
      const struct leme_box box = leme_overview_window_box(overview, view);

      if (x >= box.x && y >= box.y && x < box.x + box.width &&
          y < box.y + box.height) {
        return view;
      }
    }
  }
  return NULL;
}

static void leme_overview_mark(struct leme_overview *overview,
                               struct leme_view *view) {
  if (overview->window_ring != NULL) {
    wlr_scene_node_destroy(&overview->window_ring->node);
    overview->window_ring = NULL;
  }
  overview->window =
      leme_overview_holds(leme_overview_big(overview), view) ? view : NULL;
  if (overview->window != NULL && overview->motion == NULL &&
      overview->chrome != NULL) {
    overview->window_ring = leme_overview_frame(
        overview, leme_overview_window_box(overview, overview->window), 0);
  }
}

static void leme_overview_step_window(struct leme_overview *overview,
                                      bool forward) {
  const struct leme_tag *tag = leme_overview_big(overview);
  struct leme_view *views[LEME_OVERVIEW_WINDOWS];
  struct leme_view *view = NULL;
  size_t count = 0;
  size_t current = 0;

  if (tag == NULL) {
    return;
  }
  const struct leme_view *from = leme_overview_holds(tag, overview->window)
                                     ? overview->window
                                     : tag->focused_view;

  wl_list_for_each(view, &tag->views, tag_link) {
    if (leme_ownership_scene_visible(view) && count < LEME_OVERVIEW_WINDOWS) {
      if (view == from) {
        current = count;
      }
      views[count++] = view;
    }
  }
  if (count == 0) {
    return;
  }
  leme_overview_mark(overview,
                     views[(current + (forward ? 1 : count - 1)) % count]);
}

static void leme_overview_place(const struct leme_overview *overview,
                                struct leme_overview_slot *slot) {
  const struct leme_box full = leme_output_full_box(overview->output);
  const float shade = LEME_OVERVIEW_CARD * slot->alpha;
  const float card[4] = {shade, shade, shade, shade};

  wlr_scene_node_set_position(&slot->frame->node, slot->shown.x, slot->shown.y);
  wlr_scene_rect_set_size(slot->card, slot->shown.width, slot->shown.height);
  wlr_scene_rect_set_color(slot->card, card);
  leme_render_view_scale_nodes(
      &slot->bases, (double)slot->shown.width / (double)full.width,
      (double)slot->shown.height / (double)full.height);
  leme_render_view_fade_nodes(&slot->bases, slot->alpha);
}

static int leme_overview_mix(int from, int to, double progress) {
  return from + (int)lround((double)(to - from) * progress);
}

static void leme_overview_step(struct leme_overview *overview,
                               double progress) {
  const float fade = progress < 0.0   ? 0.0f
                     : progress > 1.0 ? 1.0f
                                      : (float)progress;

  for (size_t index = 0; index < overview->count; index++) {
    struct leme_overview_slot *slot = &overview->slots[index];

    slot->shown = (struct leme_box){
        leme_overview_mix(slot->from.x, slot->to.x, progress),
        leme_overview_mix(slot->from.y, slot->to.y, progress),
        leme_overview_mix(slot->from.width, slot->to.width, progress),
        leme_overview_mix(slot->from.height, slot->to.height, progress),
    };
    if (slot->shown.width < 1) {
      slot->shown.width = 1;
    }
    if (slot->shown.height < 1) {
      slot->shown.height = 1;
    }
    slot->alpha = slot->alpha_from + (slot->alpha_to - slot->alpha_from) * fade;
    leme_overview_place(overview, slot);
  }
  overview->dim_alpha =
      overview->dim_from + (overview->dim_to - overview->dim_from) * fade;
  wlr_scene_rect_set_color(
      overview->dim,
      (float[4]){0.0f, 0.0f, 0.0f, LEME_OVERVIEW_DIM * overview->dim_alpha});
}

static void leme_overview_stop(struct leme_overview *overview) {
  if (overview->motion == NULL) {
    return;
  }
  leme_animation_manager_cancel_data(&overview->output->server->animations,
                                     overview);
  wlr_scene_node_destroy(&overview->motion->node);
  overview->motion = NULL;
}

static void leme_overview_clear(struct leme_overview *overview) {
  leme_overview_stop(overview);
  for (size_t index = 0; index < overview->count; index++) {
    wl_array_release(&overview->slots[index].bases);
    wl_array_init(&overview->slots[index].bases);
  }
  overview->count = 0;
  if (overview->tree != NULL) {
    wlr_scene_node_destroy(&overview->tree->node);
  }
  overview->tree = NULL;
  overview->chrome = NULL;
  overview->ring = NULL;
  overview->window_ring = NULL;
  overview->carry_ring = NULL;
  overview->drop_ring = NULL;
  overview->window = NULL;
  overview->held = NULL;
  overview->carried = NULL;
  overview->dim = NULL;
}

static bool leme_overview_build(struct leme_overview *overview) {
  static const float text[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  struct leme_output *output = overview->output;
  struct leme_tags *tags = &output->tags;
  const struct leme_box full = leme_output_full_box(output);
  const uint16_t chosen = overview->count == 0
                              ? tags->focused_id
                              : overview->slots[overview->selected].id;
  uint16_t ids[LEME_TAGS_RING_MAX];

  leme_overview_clear(overview);
  overview->tree = wlr_scene_tree_create(output->server->scene_overview);
  if (overview->tree == NULL) {
    return false;
  }
  overview->dim =
      wlr_scene_rect_create(overview->tree, full.width, full.height,
                            (float[4]){0.0f, 0.0f, 0.0f, LEME_OVERVIEW_DIM});
  if (overview->dim == NULL) {
    return false;
  }
  wlr_scene_node_set_position(&overview->dim->node, full.x, full.y);
  overview->dim_alpha = 1.0f;
  overview->dim_to = 1.0f;
  overview->selected = 0;
  overview->lifted = SIZE_MAX;
  overview->dragging = false;
  const size_t count = leme_tags_navigable(tags, ids, LEME_ARRAY_LENGTH(ids));
  if (count == 0) {
    return false;
  }
  for (size_t index = 0; index < count; index++) {
    overview->slots[index].id = ids[index];
    overview->slots[index].frame = NULL;
    if (ids[index] == chosen) {
      overview->selected = index;
    }
  }
  overview->count = count;
  leme_overview_layout(overview);
  for (size_t index = 0; index < count; index++) {
    static const float card[4] = {LEME_OVERVIEW_CARD, LEME_OVERVIEW_CARD,
                                  LEME_OVERVIEW_CARD, LEME_OVERVIEW_CARD};
    struct leme_overview_slot *slot = &overview->slots[index];
    const struct leme_tag *tag = tags->table[slot->id];

    slot->frame = wlr_scene_tree_create(overview->tree);
    if (slot->frame == NULL ||
        !leme_desk_pixels_rect(
            slot->frame,
            (struct leme_box){0, 0, slot->box.width, slot->box.height}, card, 8,
            false)) {
      return false;
    }
    struct wlr_scene_node *first =
        wl_container_of(slot->frame->children.next, first, link);
    slot->card = wlr_scene_rect_from_node(first);
    struct wlr_scene_tree *copy = wlr_scene_tree_create(slot->frame);
    if (copy == NULL) {
      return false;
    }
    if (!leme_render_workspace_collect_tag(
            output, slot->id, copy, tag == NULL ? NULL : tag->focused_view,
            false)) {
      wlr_scene_node_destroy(&copy->node);
    } else if (!leme_render_view_collect_content(&slot->bases, copy, 0, 0)) {
      wl_array_release(&slot->bases);
      wl_array_init(&slot->bases);
      wlr_scene_node_destroy(&copy->node);
    }
    slot->shown = slot->box;
    slot->to = slot->box;
    slot->alpha = 1.0f;
    slot->alpha_to = 1.0f;
    leme_overview_place(overview, slot);
  }
  overview->chrome = wlr_scene_tree_create(overview->tree);
  if (overview->chrome == NULL) {
    return false;
  }
  for (size_t index = 0; index < count; index++) {
    const struct leme_overview_slot *slot = &overview->slots[index];
    char label[8];

    (void)snprintf(label, sizeof(label), "%u", slot->id);
    (void)leme_desk_pixels_place_line(
        overview->chrome, label, "Sans Bold 11", text,
        leme_output_scale(output),
        (struct leme_box){slot->strip.x, slot->strip.y + slot->strip.height,
                          slot->strip.width, LEME_OVERVIEW_LABEL},
        true);
  }
  leme_overview_select(overview, overview->selected);
  return true;
}

void leme_overview_close(struct leme_server *server) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL) {
    return;
  }
  struct leme_output *output = overview->output;
  const bool moved = overview->moved;

  server->overview = NULL;
  leme_desk_owner_release(server, &leme_overview_owner);
  if (overview->settled != NULL) {
    wl_event_source_remove(overview->settled);
  }
  leme_overview_clear(overview);
  leme_render_workspace_refresh_views(output);
  free(overview);
  if (moved) {
    leme_tags_refresh_visibility(&output->tags);
  }
  leme_input_pointer_rebase(server);
}

static void leme_overview_handle_settled(void *data) {
  struct leme_server *server = data;
  struct leme_tags *tags = &server->overview->output->tags;
  const uint16_t id = server->overview->picked;

  struct leme_view *focus = server->overview->focus;

  server->overview->settled = NULL;
  leme_overview_close(server);
  if (id != tags->focused_id) {
    (void)leme_tags_focus_id(tags, id);
    leme_render_workspace_transition_finish(tags->output);
    leme_view_refresh_tag_focus(server);
  }
  if (tags->focused_id == id && !tags->focused_is_candidate &&
      leme_overview_holds(tags->table[id], focus) &&
      leme_ownership_focus_eligible(focus)) {
    leme_view_focus(focus);
  }
}

static void
leme_overview_motion_apply(void *data,
                           const struct leme_animation_frame *frame) {
  leme_overview_step(data, frame->scalar);
}

static void leme_overview_motion_done(void *data) {
  struct leme_overview *overview = data;
  struct leme_server *server = overview->output->server;

  overview->motion = NULL;
  leme_overview_step(overview, overview->target);
  if (!overview->closing) {
    wlr_scene_node_set_enabled(&overview->chrome->node, true);
    leme_overview_mark(overview, overview->window);
  } else if (overview->settled == NULL) {
    overview->settled =
        wl_event_loop_add_idle(wl_display_get_event_loop(server->display),
                               leme_overview_handle_settled, server);
  }
}

static void leme_overview_capture(struct leme_overview *overview) {
  for (size_t index = 0; index < overview->count; index++) {
    overview->slots[index].from = overview->slots[index].shown;
    overview->slots[index].alpha_from = overview->slots[index].alpha;
  }
  overview->dim_from = overview->dim_alpha;
}

static void leme_overview_animate(struct leme_overview *overview) {
  struct leme_server *server = overview->output->server;
  const struct leme_animation_settings *settings =
      &server->config->animation[LEME_ANIMATION_OVERVIEW];
  struct leme_animation_spec spec = leme_animation_move_spec(
      settings, (struct leme_box){0}, (struct leme_box){0}, 0.0, 1.0);

  leme_overview_stop(overview);
  leme_overview_capture(overview);
  overview->target = 1.0;
  if (settings->configured) {
    overview->motion = wlr_scene_tree_create(overview->tree);
  }
  if (overview->motion == NULL) {
    leme_overview_motion_done(overview);
    return;
  }
  spec.to_scalar = 1.0;
  leme_animation_run(&server->animations, overview->motion, &spec,
                     &(struct leme_animation_subject){
                         .data = overview,
                         .owner = overview->output,
                         .apply = leme_overview_motion_apply,
                         .done = leme_overview_motion_done,
                     });
  wlr_output_schedule_frame(overview->output->wlr_output);
}

static size_t leme_overview_moved(size_t index, size_t from, size_t to) {
  if (index == from) {
    return to;
  }
  if (from < index && index <= to) {
    return index - 1;
  }
  if (to <= index && index < from) {
    return index + 1;
  }
  return index;
}

static void leme_overview_arrange(struct leme_overview *overview) {
  const struct wlr_cursor *cursor = overview->output->server->cursor;
  const size_t lifted = overview->lifted;
  const size_t over = overview->over;

  leme_overview_layout(overview);
  leme_overview_mark(overview, NULL);
  for (size_t index = 0; index < overview->count; index++) {
    const size_t place = lifted < overview->count
                             ? leme_overview_moved(index, lifted, over)
                             : index;

    overview->slots[index].to = overview->slots[place].box;
    overview->slots[index].alpha_to = 1.0f;
  }
  overview->dim_to = 1.0f;
  if (lifted >= overview->count) {
    leme_overview_select(overview, overview->selected);
    leme_overview_animate(overview);
    return;
  }
  struct leme_overview_slot *slot = &overview->slots[lifted];

  const int rise = overview->count <= overview->columns
                       ? slot->to.height * 23 / 20
                       : slot->to.height / 6;

  slot->to.x -= slot->to.width / 40;
  slot->to.y -= slot->to.height / 40 + rise;
  slot->to.width += slot->to.width / 20;
  slot->to.height += slot->to.height / 20;
  leme_overview_select(overview, over);
  if (overview->dragging) {
    slot->to.x = slot->box.x - slot->box.width / 40 +
                 (int)(cursor->x - overview->press_x);
    slot->to.y = slot->box.y - slot->box.height / 40 +
                 (int)(cursor->y - overview->press_y);
    slot->shown = slot->to;
    leme_overview_place(overview, slot);
  }
  wlr_scene_node_raise_to_top(&slot->frame->node);
  leme_overview_animate(overview);
}

static bool leme_overview_aim(struct leme_overview *overview, uint16_t id) {
  const struct leme_box full = leme_output_full_box(overview->output);
  size_t chosen = overview->count;

  for (size_t index = 0; index < overview->count; index++) {
    if (overview->slots[index].id == id) {
      chosen = index;
    }
  }
  if (chosen == overview->count) {
    leme_overview_close(overview->output->server);
    return false;
  }
  overview->closing = true;
  overview->picked = id;
  overview->pressed = SIZE_MAX;
  overview->lifted = SIZE_MAX;
  overview->dragging = false;
  wlr_scene_node_set_enabled(&overview->chrome->node, false);
  for (size_t index = 0; index < overview->count; index++) {
    overview->slots[index].to =
        index == chosen ? full : overview->slots[index].box;
    overview->slots[index].alpha_to = index == chosen ? 1.0f : 0.0f;
  }
  overview->dim_to = 0.0f;
  wlr_scene_node_raise_to_top(&overview->slots[chosen].frame->node);
  return true;
}

static void leme_overview_dismiss(struct leme_overview *overview, uint16_t id) {
  if (leme_overview_aim(overview, id)) {
    leme_overview_animate(overview);
  }
}

static void leme_overview_reorder(struct leme_overview *overview, size_t from,
                                  size_t to, bool swap) {
  struct leme_tags *tags = &overview->output->tags;
  const uint16_t source = overview->slots[from].id;
  const uint16_t target = overview->slots[to].id;
  const size_t count = overview->count;
  struct leme_box shown[LEME_TAGS_RING_MAX];

  for (size_t index = 0; index < count; index++) {
    shown[index] = overview->slots[index].shown;
  }
  overview->lifted = SIZE_MAX;
  overview->dragging = false;
  overview->selected = to;
  if (from == to || !(swap ? leme_tags_swap(tags, source, target)
                           : leme_tags_move(tags, source, target))) {
    leme_overview_arrange(overview);
    return;
  }
  overview->building = true;
  const bool built = leme_overview_build(overview);
  overview->building = false;
  if (!built) {
    leme_overview_close(overview->output->server);
    return;
  }
  for (size_t index = 0; index < count && overview->count == count; index++) {
    const size_t place = !swap           ? leme_overview_moved(index, from, to)
                         : index == from ? to
                         : index == to   ? from
                                         : index;

    overview->slots[place].shown = shown[index];
    leme_overview_place(overview, &overview->slots[place]);
  }
  wlr_scene_node_raise_to_top(&overview->slots[overview->selected].frame->node);
  leme_overview_arrange(overview);
}

static void leme_overview_drop(struct leme_overview *overview) {
  leme_overview_reorder(overview, overview->lifted, overview->over, false);
}

static void leme_overview_carry_stop(struct leme_overview *overview) {
  if (overview->carry_ring != NULL) {
    wlr_scene_node_destroy(&overview->carry_ring->node);
  }
  if (overview->drop_ring != NULL) {
    wlr_scene_node_destroy(&overview->drop_ring->node);
  }
  overview->carry_ring = NULL;
  overview->drop_ring = NULL;
  overview->carried = NULL;
  overview->held = NULL;
}

static void leme_overview_carry_end(struct leme_overview *overview, bool drop) {
  struct leme_server *server = overview->output->server;
  struct leme_tags *tags = &overview->output->tags;
  const struct leme_tag *source = leme_overview_big(overview);
  struct leme_view *view = overview->carried;
  const size_t place = overview->drop;

  leme_overview_carry_stop(overview);
  if (!drop || place >= overview->count || !leme_overview_holds(source, view)) {
    return;
  }
  const uint16_t from = source->id;
  const uint16_t to = overview->slots[place].id;
  const struct leme_box usable = leme_output_usable_box(overview->output);
  const int gap = server->config == NULL ? 0 : server->config->gap;
  const bool instant = server->arrange_instant;

  if (!leme_tags_move_view(tags, view, to)) {
    return;
  }
  server->arrange_instant = true;
  leme_view_refresh_begin(server);
  leme_tags_arrange_id(tags, from, usable, gap);
  leme_tags_arrange_id(tags, to, usable, gap);
  leme_tags_refresh_visibility_passive(tags);
  leme_view_refresh_end(server);
  server->arrange_instant = instant;
  overview->moved = true;
  overview->building = true;
  const bool built = leme_overview_build(overview);
  overview->building = false;
  if (!built) {
    leme_overview_close(server);
  }
}

static size_t leme_overview_at(const struct leme_server *server) {
  const struct leme_overview *overview = server->overview;

  for (size_t index = 0; index < overview->count; index++) {
    const struct leme_box box = overview->slots[index].box;

    if (server->cursor->x >= box.x && server->cursor->x < box.x + box.width &&
        server->cursor->y >= box.y && server->cursor->y < box.y + box.height) {
      return index;
    }
  }
  return overview->count;
}

static void leme_overview_motion(struct leme_server *server) {
  struct leme_overview *overview = server->overview;
  const size_t index = leme_overview_at(server);

  wlr_seat_pointer_notify_clear_focus(server->seat);
  if (leme_overview_busy(overview)) {
    return;
  }
  if (overview->carried != NULL) {
    const size_t place = index < overview->count && index != overview->selected
                             ? index
                             : overview->count;

    wlr_scene_node_set_position(&overview->carry_ring->node,
                                (int)(server->cursor->x - overview->press_x),
                                (int)(server->cursor->y - overview->press_y));
    if (place != overview->drop) {
      if (overview->drop_ring != NULL) {
        wlr_scene_node_destroy(&overview->drop_ring->node);
      }
      overview->drop = place;
      overview->drop_ring =
          place < overview->count
              ? leme_overview_frame(overview, overview->slots[place].strip,
                                    2 * LEME_OVERVIEW_RING)
              : NULL;
    }
    return;
  }
  if (overview->lifted < overview->count) {
    struct leme_overview_slot *slot = &overview->slots[overview->lifted];

    if (!overview->dragging) {
      return;
    }
    if (index < overview->count && index != overview->over) {
      overview->over = index;
      leme_overview_arrange(overview);
      return;
    }
    slot->shown.x = slot->box.x - slot->box.width / 40 +
                    (int)(server->cursor->x - overview->press_x);
    slot->shown.y = slot->box.y - slot->box.height / 40 +
                    (int)(server->cursor->y - overview->press_y);
    slot->from = slot->shown;
    slot->to = slot->shown;
    leme_overview_place(overview, slot);
    return;
  }
  const bool strip = overview->layout == LEME_OVERVIEW_LAYOUT_STRIP;
  const bool moved =
      fabs(server->cursor->x - overview->press_x) >= LEME_OVERVIEW_DRAG ||
      fabs(server->cursor->y - overview->press_y) >= LEME_OVERVIEW_DRAG;

  if (strip && moved && overview->pressed == overview->selected &&
      overview->motion == NULL &&
      leme_overview_holds(leme_overview_big(overview), overview->held)) {
    leme_overview_mark(overview, NULL);
    overview->carried = overview->held;
    overview->drop = overview->count;
    overview->carry_ring = leme_overview_frame(
        overview, leme_overview_window_box(overview, overview->carried), 0);
    if (overview->carry_ring == NULL) {
      leme_overview_carry_stop(overview);
    }
    return;
  }
  if (overview->pressed < overview->count &&
      !(strip && overview->pressed == overview->selected) &&
      (fabs(server->cursor->x - overview->press_x) >= LEME_OVERVIEW_DRAG ||
       fabs(server->cursor->y - overview->press_y) >= LEME_OVERVIEW_DRAG)) {
    overview->lifted = overview->pressed;
    overview->over = overview->pressed;
    overview->dragging = true;
    leme_overview_arrange(overview);
    return;
  }
  if (!strip && index < overview->count && index != overview->selected) {
    leme_overview_select(overview, index);
  }
  if (strip) {
    struct leme_view *under =
        index == overview->selected
            ? leme_overview_window_at(overview, server->cursor->x,
                                      server->cursor->y)
            : NULL;

    if (under != overview->window) {
      leme_overview_mark(overview, under);
    }
  }
}

static void leme_overview_choose(struct leme_overview *overview, size_t index) {
  if (index == overview->selected) {
    return;
  }
  if (overview->layout != LEME_OVERVIEW_LAYOUT_STRIP) {
    leme_overview_select(overview, index);
    return;
  }
  overview->selected = index;
  leme_overview_arrange(overview);
  wlr_scene_node_raise_to_top(&overview->slots[index].frame->node);
}

static bool leme_overview_button(struct leme_server *server,
                                 const struct wlr_pointer_button_event *event) {
  struct leme_overview *overview = server->overview;
  const size_t index = leme_overview_at(server);

  if (event->button != BTN_LEFT || leme_overview_busy(overview)) {
    return true;
  }
  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    if (overview->lifted >= overview->count) {
      overview->pressed = index;
      overview->press_x = server->cursor->x;
      overview->press_y = server->cursor->y;
      overview->held = index < overview->count && index == overview->selected
                           ? leme_overview_window_at(
                                 overview, server->cursor->x, server->cursor->y)
                           : NULL;
    }
    return true;
  }
  const size_t pressed = overview->pressed;

  overview->pressed = SIZE_MAX;
  if (overview->carried != NULL) {
    leme_overview_carry_end(overview, true);
    return true;
  }
  if (overview->dragging) {
    leme_overview_drop(overview);
    return true;
  }
  if (pressed != index || overview->lifted < overview->count) {
    return true;
  }
  if (overview->layout == LEME_OVERVIEW_LAYOUT_STRIP &&
      index < overview->count && index != overview->selected) {
    leme_overview_choose(overview, index);
    return true;
  }
  overview->focus = index < overview->count
                        ? leme_overview_window_at(overview, server->cursor->x,
                                                  server->cursor->y)
                        : NULL;
  leme_overview_dismiss(overview, index < overview->count
                                      ? overview->slots[index].id
                                      : overview->output->tags.focused_id);
  return true;
}

bool leme_overview_go(struct leme_server *server, uint16_t id) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL || leme_overview_busy(overview) ||
      overview->output != leme_output_focused(server)) {
    return false;
  }
  for (size_t index = 0; index < overview->count; index++) {
    if (overview->slots[index].id == id) {
      leme_overview_dismiss(overview, id);
      return true;
    }
  }
  return false;
}

void leme_overview_pick(struct leme_server *server, uint16_t id, bool swap) {
  struct leme_overview *overview = server->overview;
  size_t index = 0;

  if (overview == NULL || leme_overview_busy(overview)) {
    return;
  }
  while (index < overview->count && overview->slots[index].id != id) {
    index++;
  }
  if (index == overview->count) {
    return;
  }
  const bool lifted = overview->lifted < overview->count;

  if (swap) {
    leme_overview_reorder(
        overview, lifted ? overview->lifted : overview->selected, index, true);
  } else if (lifted) {
    overview->over = index;
    leme_overview_arrange(overview);
  } else {
    leme_overview_choose(overview, index);
  }
}

void leme_overview_act(struct leme_server *server,
                       enum leme_overview_action action) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL) {
    return;
  }
  if (leme_overview_busy(overview)) {
    if (action == LEME_OVERVIEW_CANCEL) {
      leme_overview_close(server);
    }
    return;
  }
  const bool lifted = overview->lifted < overview->count;
  size_t target = lifted ? overview->over : overview->selected;

  if (overview->carried != NULL) {
    if (action == LEME_OVERVIEW_CANCEL) {
      leme_overview_carry_end(overview, false);
      overview->pressed = SIZE_MAX;
    }
    return;
  }
  if (!lifted && overview->layout == LEME_OVERVIEW_LAYOUT_STRIP &&
      (action == LEME_OVERVIEW_UP || action == LEME_OVERVIEW_DOWN)) {
    leme_overview_step_window(overview, action == LEME_OVERVIEW_DOWN);
    return;
  }
  switch (action) {
  case LEME_OVERVIEW_LEFT:
    target = target > 0 ? target - 1 : target;
    break;
  case LEME_OVERVIEW_RIGHT:
    target = target + 1 < overview->count ? target + 1 : target;
    break;
  case LEME_OVERVIEW_UP:
    target = target >= overview->columns ? target - overview->columns : target;
    break;
  case LEME_OVERVIEW_DOWN:
    if (target / overview->columns <
        (overview->count - 1) / overview->columns) {
      target = target + overview->columns < overview->count
                   ? target + overview->columns
                   : overview->count - 1;
    }
    break;
  case LEME_OVERVIEW_LIFT:
    if (lifted) {
      leme_overview_drop(overview);
    } else {
      overview->lifted = target;
      overview->over = target;
      overview->pressed = SIZE_MAX;
      leme_overview_arrange(overview);
    }
    return;
  case LEME_OVERVIEW_ACCEPT:
    if (lifted) {
      leme_overview_drop(overview);
    } else {
      overview->focus = overview->window;
      leme_overview_dismiss(overview, overview->slots[target].id);
    }
    return;
  case LEME_OVERVIEW_CANCEL:
    if (lifted) {
      overview->lifted = SIZE_MAX;
      overview->dragging = false;
      overview->pressed = SIZE_MAX;
      leme_overview_arrange(overview);
    } else {
      leme_overview_dismiss(overview, overview->output->tags.focused_id);
    }
    return;
  }
  if (lifted) {
    overview->over = target;
    leme_overview_arrange(overview);
  } else {
    leme_overview_choose(overview, target);
  }
}

static void leme_overview_abandon(struct leme_server *server) {
  struct leme_overview *overview = server->overview;

  overview->pressed = SIZE_MAX;
  overview->held = NULL;
  if (overview->carried != NULL) {
    leme_overview_carry_end(overview, false);
  }
  if (overview->dragging) {
    overview->over = overview->lifted;
  }
}

static const struct leme_desk_owner leme_overview_owner = {
    .modal = true,
    .motion = leme_overview_motion,
    .button = leme_overview_button,
    .cancel = leme_overview_close,
    .abandon = leme_overview_abandon,
};

static struct leme_overview *
leme_overview_open(struct leme_server *server,
                   enum leme_overview_layout layout) {
  struct leme_output *output = leme_output_focused(server);

  if (output == NULL || leme_output_full_box(output).width <= 0 ||
      leme_output_full_box(output).height <= 0) {
    return NULL;
  }
  if (leme_tags_drawn_special(&output->tags) != 0) {
    leme_special_dismiss(output);
    leme_view_refresh_tag_focus(server);
  }
  leme_render_workspace_transition_finish(output);
  leme_input_workspace_gesture_cancel(server);
  leme_desk_owner_cancel(server);
  struct leme_overview *overview = calloc(1, sizeof(*overview));
  if (overview == NULL) {
    return NULL;
  }
  overview->output = output;
  overview->layout = layout;
  overview->pressed = SIZE_MAX;
  if (!leme_overview_build(overview)) {
    leme_overview_clear(overview);
    free(overview);
    return NULL;
  }
  server->overview = overview;
  leme_zoom_reset(output);
  leme_desk_owner_claim(server, &leme_overview_owner, 0);
  leme_render_workspace_refresh_views(output);
  wlr_seat_pointer_notify_clear_focus(server->seat);
  leme_input_protocols_update_pointer_focus(server);
  leme_desktop_cursor_default(server);
  for (size_t index = 0; index < overview->count; index++) {
    struct leme_overview_slot *slot = &overview->slots[index];

    if (index == overview->selected) {
      slot->shown = leme_output_full_box(output);
    } else {
      slot->alpha = 0.0f;
    }
    leme_overview_place(overview, slot);
  }
  overview->dim_alpha = 0.0f;
  wlr_scene_node_set_enabled(&overview->chrome->node, false);
  wlr_scene_node_raise_to_top(&overview->slots[overview->selected].frame->node);
  return overview;
}

enum leme_overview_layout
leme_overview_open_layout(const struct leme_server *server) {
  return server->overview != NULL ? server->overview->layout
         : server->config != NULL ? server->config->overview.layout
                                  : LEME_OVERVIEW_LAYOUT_GRID;
}

void leme_overview_toggle(struct leme_server *server,
                          enum leme_overview_layout layout) {
  struct leme_overview *overview = server->overview;

  if (overview != NULL) {
    if (leme_overview_busy(overview)) {
      return;
    }
    if (overview->layout == layout) {
      leme_overview_dismiss(overview, overview->output->tags.focused_id);
      return;
    }
    overview->layout = layout;
    overview->building = true;
    const bool built = leme_overview_build(overview);
    overview->building = false;
    if (!built) {
      leme_overview_close(server);
    }
    return;
  }
  overview = leme_overview_open(server, layout);
  if (overview != NULL) {
    leme_overview_animate(overview);
  }
}

static void leme_overview_settle(struct leme_overview *overview, double target,
                                 double velocity) {
  struct leme_server *server = overview->output->server;
  const struct leme_animation_settings *settings =
      &server->config->animation[LEME_ANIMATION_OVERVIEW];
  const struct leme_animation_spec spec = {
      .kind = LEME_ANIMATION_KIND_SPRING,
      .spring = leme_animation_release_spring(settings->kind, settings->spring),
      .scalar_spring = true,
      .from_scalar = overview->progress,
      .to_scalar = target,
      .scalar_initial_velocity = velocity,
  };

  overview->target = target;
  overview->motion = wlr_scene_tree_create(overview->tree);
  if (overview->motion == NULL) {
    leme_overview_motion_done(overview);
    return;
  }
  leme_animation_run(&server->animations, overview->motion, &spec,
                     &(struct leme_animation_subject){
                         .data = overview,
                         .owner = overview->output,
                         .apply = leme_overview_motion_apply,
                         .done = leme_overview_motion_done,
                     });
  wlr_output_schedule_frame(overview->output->wlr_output);
}

bool leme_overview_scrub_begin(struct leme_server *server,
                               enum leme_overview_layout layout) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL) {
    overview = leme_focused_tags(server) == NULL
                   ? NULL
                   : leme_overview_open(server, layout);
    if (overview == NULL) {
      return false;
    }
    overview->picked = overview->output->tags.focused_id;
  } else {
    if (leme_overview_busy(overview) || overview->lifted < overview->count ||
        overview->layout != layout) {
      return false;
    }
    if (overview->motion != NULL) {
      leme_overview_stop(overview);
      leme_overview_motion_done(overview);
    }
    if (!leme_overview_aim(overview, overview->slots[overview->selected].id)) {
      return false;
    }
  }
  leme_overview_capture(overview);
  overview->scrubbing = true;
  overview->progress = 0.0;
  return true;
}

void leme_overview_scrub_update(struct leme_server *server, double progress) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL || !overview->scrubbing) {
    return;
  }
  overview->progress = !(progress > 0.0) ? 0.0
                       : progress > 1.0  ? 1.0
                                         : progress;
  leme_overview_step(overview, overview->progress);
}

void leme_overview_scrub_end(struct leme_server *server, bool commit,
                             double velocity) {
  struct leme_overview *overview = server->overview;

  if (overview == NULL || !overview->scrubbing) {
    return;
  }
  overview->scrubbing = false;
  overview->closing = overview->closing == commit;
  leme_overview_settle(overview, commit ? 1.0 : 0.0, velocity);
}

bool leme_overview_hides(const struct leme_output *output) {
  return output != NULL && output->server != NULL &&
         output->server->overview != NULL &&
         output->server->overview->output == output;
}

void leme_overview_refresh(struct leme_output *output) {
  struct leme_overview *overview;

  if (!leme_overview_hides(output) || output->server->overview->building ||
      leme_overview_busy(output->server->overview)) {
    return;
  }
  overview = output->server->overview;
  overview->building = true;
  const bool built = leme_overview_build(overview);
  overview->building = false;
  if (!built) {
    leme_overview_close(output->server);
  }
}
