#ifndef LEME_ZOOM_VIEW_H
#define LEME_ZOOM_VIEW_H

#include <stdbool.h>

#include "core/leme.h"

#define LEME_ZOOM_MIN 1.0
#define LEME_ZOOM_MAX 20.0

struct leme_zoom_view {
  double factor;
  double focus_x;
  double focus_y;
};

double leme_zoom_view_apply(double factor, double amount, bool relative);
void leme_zoom_view_focus(const struct leme_box *zone, double lx, double ly,
                          double *focus_x, double *focus_y);
void leme_zoom_view_anchor(const struct leme_zoom_view *view,
                           const struct leme_box *zone, double *anchor_x,
                           double *anchor_y);
void leme_zoom_view_to_layout(const struct leme_zoom_view *view,
                              const struct leme_box *zone, double *lx,
                              double *ly);
void leme_zoom_view_hold(const struct leme_box *zone, double factor,
                         double content_x, double content_y, double glass_x,
                         double glass_y, double *focus_x, double *focus_y);

#endif
