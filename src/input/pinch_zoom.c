#include "input/pinch_zoom.h"

#include "output/zoom_view.h"

#include <math.h>

#define LEME_PINCH_ZOOM_OPEN 0.5

struct leme_pinch_zoom_level leme_pinch_zoom_level(double start_factor,
                                                   double scale) {
  const double level = start_factor * scale;

  if (level >= LEME_ZOOM_MIN) {
    return (struct leme_pinch_zoom_level){.factor = fmin(level, LEME_ZOOM_MAX)};
  }
  return (struct leme_pinch_zoom_level){
      .overview = true,
      .factor = LEME_ZOOM_MIN,
      .progress = fmin(fmax(2.0 * (LEME_ZOOM_MIN - level), 0.0), 1.0),
  };
}

double leme_pinch_zoom_rebase(double start_factor, double scale) {
  if (!(scale > 0.0)) {
    return start_factor;
  }
  return fmin(fmax(start_factor * scale, LEME_PINCH_ZOOM_OPEN), LEME_ZOOM_MAX) /
         scale;
}
