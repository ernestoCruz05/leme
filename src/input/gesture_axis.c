#include "input/gesture_axis.h"

enum leme_gesture_axis_action
leme_gesture_axis_decide(enum leme_gesture_axis along, bool along_on,
                         enum leme_gesture_axis against, bool against_on,
                         enum leme_gesture_axis *axis) {
  if (against != LEME_GESTURE_AXIS_NONE && against_on) {
    *axis = against;
    return LEME_GESTURE_AXIS_CLOSE;
  }
  *axis = along;
  if (along == LEME_GESTURE_AXIS_NONE) {
    return LEME_GESTURE_AXIS_PASS;
  }
  return along_on ? LEME_GESTURE_AXIS_SWALLOW : LEME_GESTURE_AXIS_OPEN;
}
