#ifndef LEME_GESTURE_AXIS_H
#define LEME_GESTURE_AXIS_H

#include <stdbool.h>

enum leme_gesture_axis {
  LEME_GESTURE_AXIS_NONE,
  LEME_GESTURE_AXIS_OVERVIEW,
  LEME_GESTURE_AXIS_SPECIAL,
  LEME_GESTURE_AXIS_FULLSCREEN,
};

enum leme_gesture_axis_action {
  LEME_GESTURE_AXIS_PASS,
  LEME_GESTURE_AXIS_OPEN,
  LEME_GESTURE_AXIS_CLOSE,
  LEME_GESTURE_AXIS_SWALLOW,
};

enum leme_gesture_axis_action
leme_gesture_axis_decide(enum leme_gesture_axis along, bool along_on,
                         enum leme_gesture_axis against, bool against_on,
                         enum leme_gesture_axis *axis);

#endif
