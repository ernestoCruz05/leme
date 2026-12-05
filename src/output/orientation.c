#include "output/orientation.h"

#include <math.h>

#define LEME_ORIENTATION_UPRIGHT 0.4
#define LEME_ORIENTATION_SLOPE 0.5773502691896257

static bool leme_orientation_quarter(double x, double y, double z,
                                     uint32_t *quarter) {
  const double plane = hypot(x, y);
  const double total = hypot(plane, z);

  if (!(total > 0.0) || plane < total * LEME_ORIENTATION_UPRIGHT) {
    return false;
  }
  if (fabs(x) * LEME_ORIENTATION_SLOPE >= fabs(y)) {
    *quarter = x > 0.0 ? 1u : 3u;
    return true;
  }
  if (fabs(y) * LEME_ORIENTATION_SLOPE >= fabs(x)) {
    *quarter = y > 0.0 ? 2u : 0u;
    return true;
  }
  return false;
}

bool leme_orientation_decide(const struct leme_orientation_config *config,
                             double x, double y, double z,
                             enum leme_output_transform current,
                             enum leme_output_transform *next) {
  uint32_t quarter = 0;

  if (!leme_orientation_quarter(x, y, z, &quarter)) {
    return false;
  }
  if (config->mount >= LEME_ROTATE_MOUNT_FLIPPED) {
    quarter = (4u - quarter) % 4u;
  }
  quarter = (quarter + (uint32_t)config->mount) % 4u;
  if ((config->allow & (1u << quarter)) == 0 || quarter == (uint32_t)current) {
    return false;
  }
  *next = (enum leme_output_transform)quarter;
  return true;
}
