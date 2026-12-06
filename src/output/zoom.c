#include "output/zoom.h"

#include "config/config.h"
#include "core/server.h"
#include "input/input.h"
#include "output/output.h"
#include "public/server.h"
#include "render/animation.h"
#include "render/render.h"
#include "shell/view.h"

#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

static struct leme_box leme_zoom_zone(const struct leme_output *output) {
  const struct leme_config *config = output->server->config;
  const bool covers = config == NULL ||
                      config->fullscreen_covers != LEME_FULLSCREEN_COVERS_NONE;

  return covers && leme_output_has_fullscreen(output)
             ? leme_output_full_box(output)
             : leme_output_usable_box(output);
}

void leme_zoom_refresh(struct leme_output *output) {
  struct leme_zoom_view *view = &output->zoom.view;
  struct leme_box zone = {0};

  if (output->scene_output == NULL) {
    return;
  }
  if (view->factor > LEME_ZOOM_MIN) {
    zone = leme_zoom_zone(output);
    leme_zoom_view_focus(&zone, view->focus_x, view->focus_y, &view->focus_x,
                         &view->focus_y);
  }
#ifdef LEME_HAVE_EFFECTS
  double anchor_x = 0.0;
  double anchor_y = 0.0;
  leme_zoom_view_anchor(view, &zone, &anchor_x, &anchor_y);
  wlr_scene_output_set_zoom(output->scene_output, (float)view->factor, anchor_x,
                            anchor_y,
                            &(const struct wlr_box){
                                .x = zone.x,
                                .y = zone.y,
                                .width = zone.width,
                                .height = zone.height,
                            });
#endif
}

static void leme_zoom_settle(struct leme_output *output) {
  output->zoom.motion = NULL;
  output->zoom.view.factor = output->zoom.target;
  leme_zoom_refresh(output);
}

static void leme_zoom_motion_apply(void *data,
                                   const struct leme_animation_frame *frame) {
  struct leme_zoom *zoom = data;
  struct leme_output *output = wl_container_of(zoom, output, zoom);

  zoom->view.factor =
      leme_zoom_view_apply(zoom->view.factor, frame->scalar, false);
  leme_zoom_refresh(output);
}

static void leme_zoom_motion_done(void *data) {
  struct leme_zoom *zoom = data;
  struct leme_output *output = wl_container_of(zoom, output, zoom);

  leme_zoom_settle(output);
}

static void leme_zoom_stop(struct leme_output *output) {
  struct leme_zoom *zoom = &output->zoom;

  if (zoom->motion == NULL) {
    return;
  }
  leme_animation_manager_cancel_data(&output->server->animations, zoom);
  wlr_scene_node_destroy(&zoom->motion->node);
  zoom->motion = NULL;
}

static void leme_zoom_retarget(struct leme_output *output, double target) {
  if (output->zoom.target == target) {
    return;
  }
  output->zoom.target = target;
  leme_public_server_invalidate(output->server);
}

bool leme_zoom_set(struct leme_output *output, double amount, bool relative) {
#ifndef LEME_HAVE_EFFECTS
  static bool warned = false;

  if (!warned) {
    warned = true;
    wlr_log(WLR_ERROR, "%s", "leme: zoom needs a build with effects");
  }
  return false;
#endif
  struct leme_server *server = output->server;
  struct leme_zoom *zoom = &output->zoom;
  const struct leme_animation_settings *settings =
      &server->config->animation[LEME_ANIMATION_ZOOM];

  leme_zoom_stop(output);
  leme_zoom_retarget(output,
                     leme_zoom_view_apply(zoom->target, amount, relative));
  zoom->view.focus_x = server->cursor->x;
  zoom->view.focus_y = server->cursor->y;
  if (settings->configured && zoom->target != zoom->view.factor) {
    zoom->motion = wlr_scene_tree_create(&server->scene->tree);
  }
  if (zoom->motion == NULL) {
    leme_zoom_settle(output);
    return true;
  }
  struct leme_animation_spec spec = leme_animation_move_spec(
      settings, (struct leme_box){0}, (struct leme_box){0}, 1.0, 1.0);
  spec.from_scalar = zoom->view.factor;
  spec.to_scalar = zoom->target;
  leme_animation_run(&server->animations, zoom->motion, &spec,
                     &(struct leme_animation_subject){
                         .data = zoom,
                         .owner = output,
                         .apply = leme_zoom_motion_apply,
                         .done = leme_zoom_motion_done,
                     });
  wlr_output_schedule_frame(output->wlr_output);
  return true;
}

void leme_zoom_reset(struct leme_output *output) {
  leme_zoom_stop(output);
  leme_zoom_retarget(output, LEME_ZOOM_MIN);
  leme_zoom_settle(output);
}

void leme_zoom_track(struct leme_output *output, double factor) {
#ifndef LEME_HAVE_EFFECTS
  return;
#endif
  leme_zoom_stop(output);
  output->zoom.view.factor =
      leme_zoom_view_apply(output->zoom.view.factor, factor, false);
  leme_zoom_refresh(output);
}

void leme_zoom_hold(struct leme_output *output, double content_x,
                    double content_y, double glass_x, double glass_y) {
#ifndef LEME_HAVE_EFFECTS
  return;
#endif
  struct leme_zoom_view *view = &output->zoom.view;

  if (!(view->factor > LEME_ZOOM_MIN)) {
    return;
  }
  const struct leme_box zone = leme_zoom_zone(output);
  leme_zoom_view_hold(&zone, view->factor, content_x, content_y, glass_x,
                      glass_y, &view->focus_x, &view->focus_y);
  leme_zoom_refresh(output);
  wlr_cursor_warp_closest(output->server->cursor, NULL, view->focus_x,
                          view->focus_y);
  leme_input_pointer_rebase(output->server);
}

void leme_zoom_track_end(struct leme_output *output) {
#ifndef LEME_HAVE_EFFECTS
  return;
#endif
  if (output->zoom.motion == NULL) {
    leme_zoom_retarget(output, output->zoom.view.factor);
  }
}

void leme_zoom_follow(struct leme_server *server, double lx, double ly) {
  struct leme_output *output = leme_output_at(server, lx, ly);

  if (output == NULL || !(output->zoom.view.factor > LEME_ZOOM_MIN)) {
    return;
  }
  output->zoom.view.focus_x = lx;
  output->zoom.view.focus_y = ly;
  leme_zoom_refresh(output);
}

void leme_zoom_focus_view(struct leme_server *server,
                          const struct leme_view *view) {
  const struct leme_output *output = leme_view_output(view);
  struct wlr_cursor *cursor = server->cursor;
  struct leme_render_hit hit = {0};

  if (output == NULL || !(output->zoom.view.factor > LEME_ZOOM_MIN) ||
      leme_box_contains(view->box, cursor->x, cursor->y)) {
    return;
  }
  (void)leme_render_at(server, cursor->x, cursor->y, &hit);
  if (hit.view == view ||
      (hit.container != NULL && hit.container == view->container)) {
    return;
  }
  (void)wlr_cursor_warp(cursor, NULL, view->box.x + view->box.width / 2.0,
                        view->box.y + view->box.height / 2.0);
  leme_zoom_follow(server, cursor->x, cursor->y);
  leme_input_pointer_rebase(server);
}

void leme_zoom_to_layout(const struct leme_server *server, double *lx,
                         double *ly) {
  const struct wlr_output *under =
      wlr_output_layout_output_at(server->output_layout, *lx, *ly);
  const struct leme_output *output = NULL;

  wl_list_for_each(output, &server->outputs, link) {
    if (output->wlr_output == under &&
        output->zoom.view.factor > LEME_ZOOM_MIN) {
      const struct leme_box zone = leme_zoom_zone(output);

      leme_zoom_view_to_layout(&output->zoom.view, &zone, lx, ly);
      return;
    }
  }
}
