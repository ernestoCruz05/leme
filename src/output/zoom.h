#ifndef LEME_ZOOM_H
#define LEME_ZOOM_H

#include "output/zoom_view.h"

#include <stdbool.h>

struct leme_output;
struct leme_server;
struct leme_view;
struct wlr_scene_tree;

struct leme_zoom {
  struct leme_zoom_view view;
  double target;
  struct wlr_scene_tree *motion;
};

bool leme_zoom_set(struct leme_output *output, double amount, bool relative);
void leme_zoom_reset(struct leme_output *output);
void leme_zoom_track(struct leme_output *output, double factor);
void leme_zoom_hold(struct leme_output *output, double content_x,
                    double content_y, double glass_x, double glass_y);
void leme_zoom_track_end(struct leme_output *output);
void leme_zoom_refresh(struct leme_output *output);
void leme_zoom_follow(struct leme_server *server, double lx, double ly);
void leme_zoom_focus_view(struct leme_server *server,
                          const struct leme_view *view);
void leme_zoom_to_layout(const struct leme_server *server, double *lx,
                         double *ly);

#endif
