#include "output/zoom_view.h"

#include <math.h>

double leme_zoom_view_apply(double factor, double amount, bool relative) {
  const double target = relative ? factor + amount : amount;

  return fmin(fmax(target, LEME_ZOOM_MIN), LEME_ZOOM_MAX);
}

void leme_zoom_view_focus(const struct leme_box *zone, double lx, double ly,
                          double *focus_x, double *focus_y) {
  *focus_x = fmin(fmax(lx, zone->x), (double)zone->x + zone->width);
  *focus_y = fmin(fmax(ly, zone->y), (double)zone->y + zone->height);
}

static double leme_zoom_view_anchor_axis(double focus, double factor,
                                         double start, double length) {
  const double anchor =
      (focus * factor - (start + length / 2.0)) / (factor - 1.0);

  return fmin(fmax(anchor, start), start + length);
}

void leme_zoom_view_anchor(const struct leme_zoom_view *view,
                           const struct leme_box *zone, double *anchor_x,
                           double *anchor_y) {
  if (!(view->factor > LEME_ZOOM_MIN)) {
    *anchor_x = view->focus_x;
    *anchor_y = view->focus_y;
    return;
  }
  *anchor_x = leme_zoom_view_anchor_axis(view->focus_x, view->factor, zone->x,
                                         zone->width);
  *anchor_y = leme_zoom_view_anchor_axis(view->focus_y, view->factor, zone->y,
                                         zone->height);
}

void leme_zoom_view_to_layout(const struct leme_zoom_view *view,
                              const struct leme_box *zone, double *lx,
                              double *ly) {
  if (!(view->factor > LEME_ZOOM_MIN) || !leme_box_contains(*zone, *lx, *ly)) {
    return;
  }
  double anchor_x = 0.0;
  double anchor_y = 0.0;
  leme_zoom_view_anchor(view, zone, &anchor_x, &anchor_y);
  *lx = anchor_x + (*lx - anchor_x) / view->factor;
  *ly = anchor_y + (*ly - anchor_y) / view->factor;
}

void leme_zoom_view_hold(const struct leme_box *zone, double factor,
                         double content_x, double content_y, double glass_x,
                         double glass_y, double *focus_x, double *focus_y) {
  *focus_x = content_x + (zone->x + zone->width / 2.0 - glass_x) / factor;
  *focus_y = content_y + (zone->y + zone->height / 2.0 - glass_y) / factor;
}
