#include "shell/special.h"

#include "config/config.h"
#include "core/server.h"
#include "input/input.h"
#include "output/home.h"
#include "output/output.h"
#include "render/animation.h"
#include "render/render.h"
#include "render/workspace_effect.h"
#include "render/workspace_transition.h"
#include "shell/ownership.h"
#include "shell/policy.h"
#include "shell/view.h"
#include "workspace/tag.h"

#include <math.h>
#include <stdlib.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_scene.h>

struct leme_special {
  struct leme_output *output;
  struct wlr_scene_tree *root;
  struct wlr_scene_rect *dim;
  struct wlr_scene_tree *tiled;
  struct wlr_scene_tree *floating;
  struct wlr_scene_tree *slide;
  struct wlr_scene_tree *motion;
  struct leme_workspace_effect *effect;
  double progress;
  double target;
  uint16_t id;
  bool hold;
  bool scrubbing;
  bool closing;
};

static struct leme_tag *leme_special_tag(const struct leme_special *special) {
  const struct leme_tags *tags = &special->output->tags;

  return tags->table == NULL || special->id == 0 ? NULL
                                                 : tags->table[special->id];
}

uint16_t leme_special_shown_id(const struct leme_output *output) {
  return output != NULL && leme_tag_id_special(output->tags.focused_id)
             ? output->tags.focused_id
             : 0;
}

bool leme_special_shown(const struct leme_output *output) {
  return leme_special_shown_id(output) != 0;
}

struct leme_special *leme_special_create(struct leme_output *output) {
  struct leme_server *server = output == NULL ? NULL : output->server;

  if (server == NULL || server->scene_durable == NULL) {
    return NULL;
  }
  struct leme_special *special = calloc(1, sizeof(*special));

  if (special == NULL) {
    return NULL;
  }
  special->output = output;
  special->root = wlr_scene_tree_create(server->scene_durable);
  if (special->root != NULL) {
    special->dim =
        wlr_scene_rect_create(special->root, 0, 0, (float[4]){0, 0, 0, 0});
    special->tiled = wlr_scene_tree_create(special->root);
    special->floating = wlr_scene_tree_create(special->root);
  }
  if (special->root == NULL || special->dim == NULL || special->tiled == NULL ||
      special->floating == NULL) {
    leme_special_destroy(special);
    return NULL;
  }
  wlr_scene_node_set_enabled(&special->dim->node, false);
  return special;
}

static void leme_special_stop(struct leme_special *special) {
  if (special->motion == NULL) {
    return;
  }
  leme_animation_manager_cancel_data(&special->output->server->animations,
                                     special);
  wlr_scene_node_destroy(&special->motion->node);
  special->motion = NULL;
}

static void leme_special_release(struct wlr_scene_tree *tree,
                                 struct wlr_scene_tree *fallback) {
  struct wlr_scene_node *node = NULL;
  struct wlr_scene_node *next = NULL;

  if (tree == NULL || fallback == NULL) {
    return;
  }
  wl_list_for_each_safe(node, next, &tree->children, link) {
    wlr_scene_node_reparent(node, fallback);
  }
}

void leme_special_destroy(struct leme_special *special) {
  if (special == NULL) {
    return;
  }
  struct leme_server *server = special->output->server;

  leme_special_stop(special);
  leme_workspace_effect_destroy(special->effect);
  leme_special_release(special->tiled, server->scene_tiled);
  leme_special_release(special->floating, server->scene_floating);
  if (special->root != NULL) {
    wlr_scene_node_destroy(&special->root->node);
  }
  free(special);
}

struct wlr_scene_tree *leme_special_parent(const struct leme_view *view,
                                           bool floating) {
  const struct leme_tag *tag = leme_ownership_tag(view);

  if (tag == NULL || !leme_tag_id_special(tag->id) || tag->owner == NULL ||
      tag->owner->output == NULL || tag->owner->output->special == NULL) {
    return NULL;
  }
  const struct leme_special *special = tag->owner->output->special;

  return floating ? special->floating : special->tiled;
}

bool leme_special_sources(const struct leme_output *output,
                          struct wlr_scene_tree **tiled,
                          struct wlr_scene_tree **floating) {
  if (output == NULL || output->special == NULL) {
    return false;
  }
  *tiled = output->special->tiled;
  *floating = output->special->floating;
  return true;
}

bool leme_special_contains(const struct leme_output *output, double x,
                           double y) {
  const uint16_t shown = leme_special_shown_id(output);
  const struct leme_view *view = NULL;

  if (shown == 0) {
    return false;
  }
  const struct leme_tag *tag = output->tags.table[shown];

  wl_list_for_each(view, &tag->views, tag_link) {
    if (view->mapped && x >= view->box.x && y >= view->box.y &&
        x < view->box.x + view->box.width &&
        y < view->box.y + view->box.height) {
      return true;
    }
  }
  return false;
}

bool leme_special_hides(const struct leme_view *view) {
  const struct leme_tag *tag = leme_ownership_tag(view);

  return tag != NULL && leme_tag_id_special(tag->id) && tag->owner != NULL &&
         tag->owner->output != NULL && tag->owner->output->special != NULL &&
         tag->owner->output->special->slide != NULL &&
         tag->owner->output->special->id == tag->id;
}

static void leme_special_sync_views(const struct leme_special *special) {
  const struct leme_tag *tag = leme_special_tag(special);
  struct leme_view *view = NULL;

  if (tag == NULL) {
    return;
  }
  wl_list_for_each(view, &tag->views, tag_link) {
    leme_render_view_sync_presentation(view);
  }
}

static void leme_special_step(struct leme_special *special, double progress) {
  const struct leme_output *output = special->output;
  const struct leme_box full = leme_output_full_box(output);
  const double shown = fmin(1.0, fmax(0.0, progress));
  struct leme_tag_settings settings = {0};

  const double dimmed = special->hold ? 1.0 : shown;

  special->progress = shown;
  if (output->server->config != NULL && special->id != 0) {
    leme_config_tag_settings(output->server->config, special->id, &settings);
  }
  wlr_scene_rect_set_size(special->dim, full.width, full.height);
  wlr_scene_node_set_position(&special->dim->node, full.x, full.y);
  wlr_scene_rect_set_color(special->dim,
                           (float[4]){0, 0, 0, (float)(settings.dim * dimmed)});
  wlr_scene_node_set_enabled(&special->dim->node, dimmed > 0.0);
  if (special->effect != NULL) {
    const struct leme_box area = leme_tags_tag_area(
        leme_special_tag(special), leme_output_usable_box(output));
    const double travel = (double)(area.y + area.height - full.y);

    leme_workspace_effect_place(special->effect, full.x,
                                full.y - (int)lround((1.0 - shown) * travel));
  }
}

void leme_special_sync(struct leme_output *output) {
  if (output != NULL && output->special != NULL) {
    leme_special_step(output->special, output->special->progress);
  }
}

static void leme_special_drop_slide(struct leme_special *special) {
  leme_workspace_effect_destroy(special->effect);
  special->effect = NULL;
  if (special->slide != NULL) {
    wlr_scene_node_destroy(&special->slide->node);
    special->slide = NULL;
  }
  leme_special_sync_views(special);
}

static bool leme_special_capture(struct leme_special *special) {
  struct leme_output *output = special->output;
  const struct leme_tag *tag = leme_special_tag(special);

  if (special->slide != NULL) {
    return true;
  }
  if (tag == NULL || leme_tag_fullscreen_view(tag) != NULL) {
    return false;
  }
  struct wlr_scene_tree *slide = wlr_scene_tree_create(special->root);

  if (slide == NULL) {
    return false;
  }
  if (leme_render_workspace_collect_tag(output, special->id, slide,
                                        tag->focused_view, true)) {
    special->effect = leme_workspace_effect_create_single(
        slide, leme_output_full_box(output));
  }
  if (special->effect == NULL) {
    wlr_scene_node_destroy(&slide->node);
    return false;
  }
  special->slide = slide;
  leme_special_sync_views(special);
  return true;
}

static void leme_special_finish(struct leme_special *special) {
  struct leme_tags *tags = &special->output->tags;

  special->hold = false;
  leme_special_step(special, special->target);
  if (special->target <= 0.0 && tags->special_drawn != 0) {
    const struct leme_tag *tag = tags->table[tags->special_drawn];
    struct leme_view *view = NULL;

    tags->special_drawn = 0;
    wl_list_for_each(view, &tag->views, tag_link) {
      leme_render_set_view_visible(view, false);
    }
  }
  leme_special_drop_slide(special);
  if (special->target <= 0.0) {
    special->id = 0;
  }
  leme_input_pointer_rebase(special->output->server);
}

static void
leme_special_motion_apply(void *data,
                          const struct leme_animation_frame *frame) {
  leme_special_step(data, frame->scalar);
}

static void leme_special_motion_done(void *data) {
  struct leme_special *special = data;

  special->motion = NULL;
  leme_special_finish(special);
}

static void leme_special_settle(struct leme_special *special, double target,
                                double velocity, bool release) {
  struct leme_server *server = special->output->server;
  const struct leme_workspace_animation_settings *settings =
      &server->config->workspace_animation;
  struct leme_animation_spec spec = {
      .from_scalar = special->progress,
      .to_scalar = target,
      .duration_ms = settings->duration_ms,
      .curve = settings->curve,
      .opacity_curve = settings->opacity_curve,
      .kind = settings->kind,
      .spring = settings->spring,
  };

  leme_special_stop(special);
  special->target = target;
  if (special->slide != NULL && (release || settings->configured)) {
    special->motion = wlr_scene_tree_create(special->root);
  }
  if (special->motion == NULL) {
    leme_special_finish(special);
    return;
  }
  if (release || settings->kind == LEME_ANIMATION_KIND_SPRING) {
    spec.kind = LEME_ANIMATION_KIND_SPRING;
    spec.spring =
        leme_animation_release_spring(settings->kind, settings->spring);
    spec.scalar_spring = true;
    spec.scalar_initial_velocity = velocity;
  }
  leme_animation_run(&server->animations, special->motion, &spec,
                     &(struct leme_animation_subject){
                         .data = special,
                         .owner = special->output,
                         .apply = leme_special_motion_apply,
                         .done = leme_special_motion_done,
                     });
  wlr_output_schedule_frame(special->output->wlr_output);
}

struct leme_output *leme_special_home(const struct leme_server *server,
                                      uint16_t id) {
  struct leme_output *output = NULL;

  if (server == NULL || server->outputs.next == NULL ||
      !leme_tag_id_special(id)) {
    return NULL;
  }
  wl_list_for_each(output, &server->outputs, link) {
    const struct leme_tags *tags = &output->tags;

    if (tags->table != NULL && (leme_tags_drawn_special(tags) == id ||
                                !wl_list_empty(&tags->table[id]->views))) {
      return output;
    }
  }
  return NULL;
}

static void leme_special_bring(struct leme_output *output, uint16_t id) {
  struct leme_output *home = leme_special_home(output->server, id);

  if (home == NULL || home == output) {
    return;
  }
  if (leme_tags_drawn_special(&home->tags) == id) {
    leme_special_dismiss(home);
  }
  if (leme_output_home_move_special(home, output, id)) {
    leme_view_refresh_fullscreen(output->server);
    leme_tags_refresh_visibility_passive(&home->tags);
  }
}

bool leme_special_send(struct leme_view *view, uint16_t id) {
  struct leme_output *from = view == NULL ? NULL : leme_view_output(view);

  if (from == NULL || !leme_tag_id_special(id)) {
    return false;
  }
  struct leme_output *home = leme_special_home(view->server, id);

  if (home == NULL || home == from) {
    return leme_tags_move_view(&from->tags, view, id);
  }
  if (!leme_tags_adopt_view(&home->tags, view, id)) {
    return false;
  }
  if (view->floating) {
    struct leme_box *box = view->fullscreen ? &view->saved_box : &view->box;

    *box = leme_view_policy_reanchor_box(*box, leme_output_usable_box(from),
                                         leme_output_usable_box(home));
    if (!view->fullscreen) {
      leme_render_view_set_box(view, *box);
    }
  }
  leme_view_refresh_fullscreen(view->server);
  leme_tags_refresh_visibility_passive(&home->tags);
  return true;
}

void leme_special_reconcile_config(struct leme_server *server,
                                   const struct leme_config *previous,
                                   const struct leme_config *next) {
  if (server == NULL || previous == NULL || next == NULL) {
    return;
  }
  for (uint16_t id = LEME_TAG_SPECIAL + 1; id <= LEME_TAG_SPECIAL_LAST; id++) {
    const char *name = leme_config_special_name(previous, id);
    struct leme_output *home =
        name == NULL || leme_config_special_id(next, name) != 0
            ? NULL
            : leme_special_home(server, id);

    if (home == NULL) {
      continue;
    }
    struct leme_tag *tag = home->tags.table[id];

    if (leme_tags_drawn_special(&home->tags) == id) {
      leme_special_dismiss(home);
    }
    while (!wl_list_empty(&tag->views)) {
      struct leme_view *view = wl_container_of(tag->views.next, view, tag_link);

      if (!leme_special_send(view, LEME_TAG_SPECIAL)) {
        break;
      }
    }
    leme_tags_refresh_visibility(&home->tags);
  }
}

void leme_special_dismiss(struct leme_output *output) {
  if (output == NULL) {
    return;
  }
  struct leme_special *special = output->special;

  output->tags.special_drawn = 0;
  leme_tags_set_special(&output->tags, 0);
  if (special == NULL) {
    return;
  }
  leme_special_stop(special);
  special->scrubbing = false;
  special->closing = false;
  special->hold = false;
  special->target = 0.0;
  leme_special_step(special, 0.0);
  leme_special_drop_slide(special);
  special->id = 0;
}

void leme_special_set(struct leme_output *output, uint16_t id) {
  const uint16_t shown = leme_special_shown_id(output);

  if (output == NULL || shown == id) {
    return;
  }
  struct leme_special *special = output->special;
  struct leme_server *server = output->server;

  if (special == NULL || server == NULL || server->config == NULL) {
    leme_tags_set_special(&output->tags, id);
    return;
  }
  special->scrubbing = false;
  special->closing = false;
  if (id != 0) {
    leme_special_bring(output, id);
  }
  if (id == 0) {
    special->id = shown;
    (void)leme_special_capture(special);
    output->tags.special_drawn = 0;
    leme_tags_set_special(&output->tags, 0);
    leme_view_refresh_tag_focus(server);
    leme_special_settle(special, 0.0, 0.0, false);
    return;
  }
  if (special->id != id) {
    leme_special_stop(special);
    leme_special_drop_slide(special);
    special->hold = shown != 0;
    special->progress = 0.0;
    special->id = id;
  }
  leme_tags_set_special(&output->tags, id);
  output->tags.special_drawn = 0;
  leme_view_arrange_instant(server);
  wlr_scene_node_raise_to_top(&special->root->node);
  (void)leme_special_capture(special);
  leme_special_step(special, special->progress);
  leme_view_refresh_tag_focus(server);
  leme_special_settle(special, 1.0, 0.0, false);
}

bool leme_special_toggle(struct leme_output *output, uint16_t id) {
  if (output == NULL || output->server == NULL ||
      output->server->overview != NULL || !leme_tag_id_special(id)) {
    return false;
  }
  leme_special_set(output, leme_special_shown_id(output) == id ? 0 : id);
  return true;
}

bool leme_special_scrub_begin(struct leme_output *output, uint16_t id) {
  if (output == NULL || output->special == NULL || output->server == NULL ||
      output->server->overview != NULL) {
    return false;
  }
  struct leme_special *special = output->special;
  const uint16_t shown = leme_special_shown_id(output);

  if (shown != 0 ? id != 0 && id != shown : !leme_tag_id_special(id)) {
    return false;
  }
  if (special->motion != NULL) {
    leme_special_stop(special);
    leme_special_finish(special);
  }
  if (special->id != (shown != 0 ? shown : id)) {
    leme_special_drop_slide(special);
  }
  special->hold = false;
  special->id = shown != 0 ? shown : id;
  if (shown == 0) {
    leme_special_bring(output, id);
    output->tags.special_drawn = id;
    leme_view_arrange_instant(output->server);
    wlr_scene_node_raise_to_top(&special->root->node);
  }
  if (!leme_special_capture(special)) {
    output->tags.special_drawn = 0;
    return false;
  }
  special->scrubbing = true;
  special->closing = shown != 0;
  leme_special_step(special, shown != 0 ? 1.0 : 0.0);
  return true;
}

void leme_special_scrub_update(struct leme_output *output, double progress) {
  struct leme_special *special = output == NULL ? NULL : output->special;

  if (special == NULL || !special->scrubbing) {
    return;
  }
  leme_special_step(special, special->closing ? 1.0 - progress : progress);
  wlr_output_schedule_frame(output->wlr_output);
}

void leme_special_scrub_end(struct leme_output *output, bool commit,
                            double velocity) {
  struct leme_special *special = output == NULL ? NULL : output->special;

  if (special == NULL || !special->scrubbing) {
    return;
  }
  const bool closing = special->closing;
  const bool show = closing != commit;

  special->scrubbing = false;
  special->closing = false;
  if (show != leme_special_shown(output)) {
    if (show) {
      output->tags.special_drawn = 0;
    }
    leme_tags_set_special(&output->tags, show ? special->id : 0);
    leme_view_refresh_tag_focus(output->server);
  }
  leme_special_settle(special, show ? 1.0 : 0.0, closing ? -velocity : velocity,
                      true);
}
