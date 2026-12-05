#ifndef LEME_INPUT_TOUCH_GESTURE_H
#define LEME_INPUT_TOUCH_GESTURE_H

#include "core/leme.h"
#include "input/edge_tracker.h"

#include <stdbool.h>
#include <stdint.h>

#define LEME_TOUCH_GESTURE_FINGERS 10

enum leme_touch_gesture_kind {
  LEME_TOUCH_GESTURE_NONE,
  LEME_TOUCH_GESTURE_HOLD,
  LEME_TOUCH_GESTURE_SWIPE,
  LEME_TOUCH_GESTURE_PINCH,
  LEME_TOUCH_GESTURE_SCREEN,
};

enum leme_touch_gesture_phase {
  LEME_TOUCH_PHASE_NONE,
  LEME_TOUCH_PHASE_CLAIM,
  LEME_TOUCH_PHASE_BEGIN,
  LEME_TOUCH_PHASE_UPDATE,
  LEME_TOUCH_PHASE_END,
  LEME_TOUCH_PHASE_CANCEL,
};

struct leme_touch_gesture_config {
  double edge;
  double start;
  uint32_t wait_ms;
  uint32_t fingers;
  uint32_t edges;
};

struct leme_touch_sample {
  int32_t id;
  double x;
  double y;
  uint32_t msec;
  struct leme_box output;
};

struct leme_touch_gesture_step {
  enum leme_touch_gesture_phase phase;
  enum leme_touch_gesture_kind kind;
  uint32_t fingers;
  enum leme_edge_side edge;
  enum leme_edge_half half;
  double dx;
  double dy;
  double scale;
  double x;
  double y;
};

struct leme_touch_gesture_finger {
  int32_t id;
  bool extra;
  double x;
  double y;
};

struct leme_touch_gesture {
  struct leme_touch_gesture_finger fingers[LEME_TOUCH_GESTURE_FINGERS];
  uint32_t count;
  uint32_t taken;
  bool claimed;
  bool done;
  enum leme_touch_gesture_kind kind;
  uint32_t down_msec;
  double origin_x;
  double origin_y;
  double spread;
  double last_x;
  double last_y;
  double scale;
  uint32_t sides;
  enum leme_edge_side edge;
  enum leme_edge_half half;
  struct leme_box output;
};

uint32_t leme_touch_gesture_edge_bit(enum leme_edge_side side,
                                     enum leme_edge_half half);
void leme_touch_gesture_init(struct leme_touch_gesture *gesture);
bool leme_touch_gesture_claimed(const struct leme_touch_gesture *gesture);
struct leme_touch_gesture_step
leme_touch_gesture_down(struct leme_touch_gesture *gesture,
                        const struct leme_touch_gesture_config *config,
                        const struct leme_touch_sample *sample);
void leme_touch_gesture_motion(struct leme_touch_gesture *gesture,
                               const struct leme_touch_sample *sample);
struct leme_touch_gesture_step
leme_touch_gesture_up(struct leme_touch_gesture *gesture, int32_t id);
struct leme_touch_gesture_step
leme_touch_gesture_frame(struct leme_touch_gesture *gesture,
                         const struct leme_touch_gesture_config *config,
                         uint32_t msec);
struct leme_touch_gesture_step
leme_touch_gesture_tick(struct leme_touch_gesture *gesture,
                        const struct leme_touch_gesture_config *config,
                        uint32_t msec);
void leme_touch_gesture_cancel(struct leme_touch_gesture *gesture);

#endif
