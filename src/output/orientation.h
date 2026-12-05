#ifndef LEME_ORIENTATION_H
#define LEME_ORIENTATION_H

#include <stdbool.h>
#include <stdint.h>

enum leme_output_transform {
  LEME_OUTPUT_TRANSFORM_NORMAL,
  LEME_OUTPUT_TRANSFORM_90,
  LEME_OUTPUT_TRANSFORM_180,
  LEME_OUTPUT_TRANSFORM_270,
};

enum leme_rotate_mount {
  LEME_ROTATE_MOUNT_NORMAL,
  LEME_ROTATE_MOUNT_90,
  LEME_ROTATE_MOUNT_180,
  LEME_ROTATE_MOUNT_270,
  LEME_ROTATE_MOUNT_FLIPPED,
  LEME_ROTATE_MOUNT_FLIPPED_90,
  LEME_ROTATE_MOUNT_FLIPPED_180,
  LEME_ROTATE_MOUNT_FLIPPED_270,
};

struct leme_orientation_config {
  enum leme_rotate_mount mount;
  uint32_t allow;
};

bool leme_orientation_decide(const struct leme_orientation_config *config,
                             double x, double y, double z,
                             enum leme_output_transform current,
                             enum leme_output_transform *next);

#endif
