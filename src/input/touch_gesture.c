#include "input/touch_gesture.h"

#include <math.h>

#define LEME_TOUCH_SPREAD_DECIDE 0.1

static const struct leme_touch_gesture_step leme_touch_gesture_none = {.scale =
                                                                           1.0};

uint32_t leme_touch_gesture_edge_bit(enum leme_edge_side side,
                                     enum leme_edge_half half) {
  return side == LEME_EDGE_NONE
             ? 0
             : 1u << (((uint32_t)side - 1) * 3 + (uint32_t)half);
}

void leme_touch_gesture_init(struct leme_touch_gesture *gesture) {
  *gesture = (struct leme_touch_gesture){.scale = 1.0};
}

void leme_touch_gesture_cancel(struct leme_touch_gesture *gesture) {
  leme_touch_gesture_init(gesture);
}

bool leme_touch_gesture_claimed(const struct leme_touch_gesture *gesture) {
  return gesture->claimed;
}

static struct leme_touch_gesture_finger *
leme_touch_gesture_find(struct leme_touch_gesture *gesture, int32_t id) {
  for (size_t index = 0; index < gesture->count; index++) {
    if (gesture->fingers[index].id == id) {
      return &gesture->fingers[index];
    }
  }
  return NULL;
}

static void leme_touch_gesture_centre(const struct leme_touch_gesture *gesture,
                                      double *x, double *y, double *spread) {
  double sum_x = 0.0;
  double sum_y = 0.0;
  double reach = 0.0;
  uint32_t used = 0;

  for (size_t index = 0; index < gesture->count; index++) {
    if (!gesture->fingers[index].extra) {
      sum_x += gesture->fingers[index].x;
      sum_y += gesture->fingers[index].y;
      used++;
    }
  }
  *x = used == 0 ? 0.0 : sum_x / used;
  *y = used == 0 ? 0.0 : sum_y / used;
  for (size_t index = 0; index < gesture->count; index++) {
    if (!gesture->fingers[index].extra) {
      reach +=
          hypot(gesture->fingers[index].x - *x, gesture->fingers[index].y - *y);
    }
  }
  *spread = used == 0 ? 0.0 : reach / used;
}

static struct leme_touch_gesture_step
leme_touch_gesture_report(const struct leme_touch_gesture *gesture,
                          enum leme_touch_gesture_phase phase) {
  struct leme_touch_gesture_step step = {
      .phase = phase,
      .kind = gesture->kind,
      .fingers = gesture->taken,
      .edge = gesture->edge,
      .half = gesture->half,
      .scale = gesture->scale,
  };
  double spread = 0.0;

  leme_touch_gesture_centre(gesture, &step.x, &step.y, &spread);
  return step;
}

static enum leme_edge_half leme_touch_gesture_half(enum leme_edge_side side,
                                                   double x, double y,
                                                   struct leme_box output) {
  const bool flat = side == LEME_EDGE_TOP || side == LEME_EDGE_BOTTOM;
  const bool first = flat ? x < output.x + output.width / 2.0
                          : y < output.y + output.height / 2.0;

  return first ? LEME_EDGE_FIRST : LEME_EDGE_SECOND;
}

static uint32_t
leme_touch_gesture_sides(const struct leme_touch_gesture_config *config,
                         const struct leme_touch_sample *sample) {
  const struct leme_box output = sample->output;
  const double depth[] = {
      [LEME_EDGE_LEFT] = sample->x - output.x,
      [LEME_EDGE_RIGHT] = output.x + output.width - sample->x,
      [LEME_EDGE_TOP] = sample->y - output.y,
      [LEME_EDGE_BOTTOM] = output.y + output.height - sample->y,
  };
  uint32_t sides = 0;

  for (uint32_t side = LEME_EDGE_LEFT; side <= LEME_EDGE_BOTTOM; side++) {
    const enum leme_edge_side edge = (enum leme_edge_side)side;
    const uint32_t wanted =
        leme_touch_gesture_edge_bit(edge, LEME_EDGE_WHOLE) |
        leme_touch_gesture_edge_bit(
            edge, leme_touch_gesture_half(edge, sample->x, sample->y, output));

    if (depth[side] <= config->edge && (config->edges & wanted) != 0) {
      sides |= 1u << side;
    }
  }
  return sides;
}

struct leme_touch_gesture_step
leme_touch_gesture_down(struct leme_touch_gesture *gesture,
                        const struct leme_touch_gesture_config *config,
                        const struct leme_touch_sample *sample) {
  struct leme_touch_gesture_finger *finger;

  if (gesture->count == LEME_TOUCH_GESTURE_FINGERS ||
      leme_touch_gesture_find(gesture, sample->id) != NULL) {
    return leme_touch_gesture_none;
  }
  finger = &gesture->fingers[gesture->count++];
  *finger = (struct leme_touch_gesture_finger){
      .id = sample->id,
      .extra = gesture->done || gesture->kind != LEME_TOUCH_GESTURE_NONE,
      .x = sample->x,
      .y = sample->y,
  };
  if (finger->extra) {
    return leme_touch_gesture_none;
  }
  gesture->sides = 0;
  gesture->down_msec = sample->msec;
  if (gesture->claimed) {
    gesture->taken++;
    leme_touch_gesture_centre(gesture, &gesture->origin_x, &gesture->origin_y,
                              &gesture->spread);
    return leme_touch_gesture_none;
  }
  if (gesture->count == 1) {
    gesture->output = sample->output;
    gesture->origin_x = sample->x;
    gesture->origin_y = sample->y;
    gesture->sides = leme_touch_gesture_sides(config, sample);
    return leme_touch_gesture_none;
  }
  if (gesture->count < 3 || (config->fingers & (1u << gesture->count)) == 0) {
    return leme_touch_gesture_none;
  }
  gesture->claimed = true;
  gesture->taken = gesture->count;
  leme_touch_gesture_centre(gesture, &gesture->origin_x, &gesture->origin_y,
                            &gesture->spread);
  return leme_touch_gesture_report(gesture, LEME_TOUCH_PHASE_CLAIM);
}

void leme_touch_gesture_motion(struct leme_touch_gesture *gesture,
                               const struct leme_touch_sample *sample) {
  struct leme_touch_gesture_finger *finger =
      leme_touch_gesture_find(gesture, sample->id);

  if (finger != NULL) {
    finger->x = sample->x;
    finger->y = sample->y;
  }
}

struct leme_touch_gesture_step
leme_touch_gesture_up(struct leme_touch_gesture *gesture, int32_t id) {
  struct leme_touch_gesture_finger *finger =
      leme_touch_gesture_find(gesture, id);
  struct leme_touch_gesture_step step = leme_touch_gesture_none;

  if (finger == NULL) {
    return step;
  }
  if (gesture->claimed && !gesture->done && !finger->extra) {
    step = leme_touch_gesture_report(gesture,
                                     gesture->kind == LEME_TOUCH_GESTURE_NONE
                                         ? LEME_TOUCH_PHASE_CANCEL
                                         : LEME_TOUCH_PHASE_END);
    gesture->done = true;
  }
  *finger = gesture->fingers[--gesture->count];
  if (gesture->count == 0) {
    leme_touch_gesture_init(gesture);
  }
  return step;
}

static struct leme_touch_gesture_step
leme_touch_gesture_screen(struct leme_touch_gesture *gesture,
                          const struct leme_touch_gesture_config *config) {
  const struct leme_touch_gesture_finger *finger = &gesture->fingers[0];
  const double dx = finger->x - gesture->origin_x;
  const double dy = finger->y - gesture->origin_y;
  const double inward[] = {
      [LEME_EDGE_LEFT] = dx,
      [LEME_EDGE_RIGHT] = -dx,
      [LEME_EDGE_TOP] = dy,
      [LEME_EDGE_BOTTOM] = -dy,
  };

  for (uint32_t side = LEME_EDGE_LEFT;
       gesture->count == 1 && side <= LEME_EDGE_BOTTOM; side++) {
    const double across =
        side == LEME_EDGE_LEFT || side == LEME_EDGE_RIGHT ? fabs(dy) : fabs(dx);

    if ((gesture->sides & (1u << side)) == 0) {
      continue;
    }
    if (inward[side] >= config->start && inward[side] > across) {
      struct leme_touch_gesture_step step;

      gesture->claimed = true;
      gesture->taken = 1;
      gesture->kind = LEME_TOUCH_GESTURE_SCREEN;
      gesture->edge = (enum leme_edge_side)side;
      gesture->half = leme_touch_gesture_half(
          gesture->edge, gesture->origin_x, gesture->origin_y, gesture->output);
      gesture->last_x = finger->x;
      gesture->last_y = finger->y;
      step = leme_touch_gesture_report(gesture, LEME_TOUCH_PHASE_BEGIN);
      step.dx = dx;
      step.dy = dy;
      return step;
    }
    if (across >= config->start) {
      gesture->sides &= ~(1u << side);
    }
  }
  return leme_touch_gesture_none;
}

static struct leme_touch_gesture_step
leme_touch_gesture_update(struct leme_touch_gesture *gesture) {
  struct leme_touch_gesture_step step;
  double x = 0.0;
  double y = 0.0;
  double spread = 0.0;

  leme_touch_gesture_centre(gesture, &x, &y, &spread);
  const double scale = gesture->kind == LEME_TOUCH_GESTURE_PINCH
                           ? spread / gesture->spread
                           : 1.0;
  if (x == gesture->last_x && y == gesture->last_y && scale == gesture->scale) {
    return leme_touch_gesture_none;
  }
  gesture->scale = scale;
  step = leme_touch_gesture_report(gesture, LEME_TOUCH_PHASE_UPDATE);
  step.dx = x - gesture->last_x;
  step.dy = y - gesture->last_y;
  gesture->last_x = x;
  gesture->last_y = y;
  return step;
}

static struct leme_touch_gesture_step
leme_touch_gesture_begin(struct leme_touch_gesture *gesture,
                         const struct leme_touch_gesture_config *config,
                         uint32_t msec, bool hold) {
  const bool waited = (uint32_t)(msec - gesture->down_msec) >= config->wait_ms;
  struct leme_touch_gesture_step step;
  double x = 0.0;
  double y = 0.0;
  double spread = 0.0;

  if (!waited && (config->fingers >> (gesture->taken + 1)) != 0) {
    return leme_touch_gesture_none;
  }
  leme_touch_gesture_centre(gesture, &x, &y, &spread);
  if (hypot(x - gesture->origin_x, y - gesture->origin_y) >= config->start) {
    gesture->kind = LEME_TOUCH_GESTURE_SWIPE;
  } else if (gesture->spread > 0.0 &&
             fabs(spread / gesture->spread - 1.0) >= LEME_TOUCH_SPREAD_DECIDE) {
    gesture->kind = LEME_TOUCH_GESTURE_PINCH;
    gesture->scale = spread / gesture->spread;
  } else if (hold && waited && gesture->kind == LEME_TOUCH_GESTURE_NONE) {
    gesture->kind = LEME_TOUCH_GESTURE_HOLD;
    return leme_touch_gesture_report(gesture, LEME_TOUCH_PHASE_BEGIN);
  } else {
    return leme_touch_gesture_none;
  }
  gesture->last_x = x;
  gesture->last_y = y;
  step = leme_touch_gesture_report(gesture, LEME_TOUCH_PHASE_BEGIN);
  step.dx = x - gesture->origin_x;
  step.dy = y - gesture->origin_y;
  return step;
}

struct leme_touch_gesture_step
leme_touch_gesture_frame(struct leme_touch_gesture *gesture,
                         const struct leme_touch_gesture_config *config,
                         uint32_t msec) {
  if (gesture->done || gesture->count == 0) {
    return leme_touch_gesture_none;
  }
  if (!gesture->claimed) {
    return leme_touch_gesture_screen(gesture, config);
  }
  if (gesture->kind == LEME_TOUCH_GESTURE_NONE ||
      gesture->kind == LEME_TOUCH_GESTURE_HOLD) {
    return leme_touch_gesture_begin(gesture, config, msec, false);
  }
  return leme_touch_gesture_update(gesture);
}

struct leme_touch_gesture_step
leme_touch_gesture_tick(struct leme_touch_gesture *gesture,
                        const struct leme_touch_gesture_config *config,
                        uint32_t msec) {
  if (!gesture->claimed || gesture->done ||
      gesture->kind != LEME_TOUCH_GESTURE_NONE) {
    return leme_touch_gesture_none;
  }
  return leme_touch_gesture_begin(gesture, config, msec, true);
}
