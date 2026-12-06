#ifndef LEME_PINCH_ZOOM_H
#define LEME_PINCH_ZOOM_H

#include <stdbool.h>

struct leme_pinch_zoom_level {
  bool overview;
  double factor;
  double progress;
};

struct leme_pinch_zoom_level leme_pinch_zoom_level(double start_factor,
                                                   double scale);
double leme_pinch_zoom_rebase(double start_factor, double scale);

#endif
