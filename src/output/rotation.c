#include "output/rotation.h"

#include "config/config.h"
#include "core/server.h"
#include "output/iio_scan.h"
#include "output/output.h"
#include "public/server.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libudev.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wlr/backend/session.h>
#include <wlr/util/log.h>

#define LEME_ROTATION_AXES 3
#define LEME_ROTATION_POLL_MS 500
#define LEME_ROTATION_LENGTH "16"
#define LEME_ROTATION_HYSTERESIS "0.5"

struct leme_rotation_reading {
  double axis[LEME_ROTATION_AXES];
};

struct leme_rotation {
  struct leme_server *server;
  struct wl_event_source *delay;
  struct wl_event_source *poll;
  struct wl_event_source *source;
  struct leme_iio_channel channels[LEME_ROTATION_AXES];
  size_t record;
  char *node;
  int directory;
  int buffer;
  double offset;
  bool searched;
  bool running;
  bool locked;
  bool refused;
  bool polled;
};

static const char *const leme_rotation_axes[LEME_ROTATION_AXES] = {"x", "y",
                                                                   "z"};

static uint32_t leme_rotation_now(void) {
  struct timespec now = {0};

  (void)clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint32_t)((uint64_t)now.tv_sec * 1000 +
                    (uint64_t)now.tv_nsec / 1000000);
}

static bool leme_rotation_get(const struct leme_rotation *rotation,
                              const char *name, char *text, size_t size) {
  const int fd = openat(rotation->directory, name, O_RDONLY | O_CLOEXEC);
  ssize_t length;

  if (fd < 0 || size == 0) {
    if (fd >= 0) {
      (void)close(fd);
    }
    return false;
  }
  length = read(fd, text, size - 1);
  (void)close(fd);
  if (length <= 0) {
    return false;
  }
  text[(size_t)length] = '\0';
  return true;
}

static bool leme_rotation_put(const struct leme_rotation *rotation,
                              const char *name, const char *text) {
  const int fd = openat(rotation->directory, name, O_WRONLY | O_CLOEXEC);
  const size_t length = strlen(text);
  ssize_t written;
  int error;

  if (fd < 0) {
    return false;
  }
  written = write(fd, text, length);
  error = errno;
  (void)close(fd);
  errno = error;
  return written >= 0 && (size_t)written == length;
}

static bool leme_rotation_number(const struct leme_rotation *rotation,
                                 const char *name, double *value) {
  char text[64];
  char *end = NULL;
  double parsed;

  if (!leme_rotation_get(rotation, name, text, sizeof(text))) {
    return false;
  }
  errno = 0;
  parsed = strtod(text, &end);
  if (errno != 0 || end == text || !isfinite(parsed)) {
    return false;
  }
  *value = parsed;
  return true;
}

static bool leme_rotation_sample(const struct leme_rotation *rotation,
                                 struct leme_rotation_reading *reading) {
  for (size_t index = 0; index < LEME_ROTATION_AXES; index++) {
    char name[32];
    double raw = 0.0;

    (void)snprintf(name, sizeof(name), "in_accel_%s_raw",
                   leme_rotation_axes[index]);
    if (!leme_rotation_number(rotation, name, &raw)) {
      return false;
    }
    reading->axis[index] = raw + rotation->offset;
  }
  return true;
}

static const struct leme_output_config *
leme_rotation_entry(const struct leme_output *output) {
  const struct leme_config *config = output->server->config;
  const struct leme_output_config *entry =
      config != NULL ? leme_output_config_for(config, output->wlr_output->name)
                     : NULL;

  return entry != NULL && entry->auto_rotate ? entry : NULL;
}

static enum leme_output_transform
leme_rotation_current(const struct leme_output *output) {
  return (enum leme_output_transform)((uint32_t)output->wlr_output->transform &
                                      3u);
}

static void leme_rotation_arm(struct leme_rotation *rotation, uint32_t now) {
  struct leme_output *output;
  uint32_t wait = 0;

  wl_list_for_each(output, &rotation->server->outputs, link) {
    const struct leme_output_config *entry = leme_rotation_entry(output);

    if (entry == NULL || !output->rotation.pending) {
      continue;
    }
    const uint32_t elapsed = now - output->rotation.since;
    const uint32_t left =
        elapsed < entry->rotate_delay ? entry->rotate_delay - elapsed : 1;

    if (wait == 0 || left < wait) {
      wait = left;
    }
  }
  (void)wl_event_source_timer_update(rotation->delay, (int)wait);
}

static void leme_rotation_apply(struct leme_rotation *rotation) {
  struct leme_server *server = rotation->server;
  struct leme_output *output;

  if (!leme_output_apply_config(server, server->config, false) &&
      !rotation->refused) {
    rotation->refused = true;
    wlr_log(WLR_ERROR, "%s",
            "leme: the outputs refused to turn, keeping the old orientation");
  }
  wl_list_for_each(output, &server->outputs, link) {
    if (output->rotation.set) {
      output->rotation.chosen = leme_rotation_current(output);
    }
  }
}

static void leme_rotation_read(struct leme_rotation *rotation,
                               const struct leme_rotation_reading *reading,
                               bool immediate) {
  const uint32_t now = leme_rotation_now();
  struct leme_output *output;
  bool turned = false;

  wlr_log(WLR_DEBUG, "leme: accelerometer %.0f %.0f %.0f", reading->axis[0],
          reading->axis[1], reading->axis[2]);
  wl_list_for_each(output, &rotation->server->outputs, link) {
    const struct leme_output_config *entry = leme_rotation_entry(output);
    struct leme_rotation_output *state = &output->rotation;
    enum leme_output_transform next = LEME_OUTPUT_TRANSFORM_NORMAL;

    if (entry == NULL || !output->wlr_output->enabled) {
      continue;
    }
    const struct leme_orientation_config config = {
        .mount = entry->rotate_mount,
        .allow = entry->rotate_allow,
    };

    if (!leme_orientation_decide(&config, reading->axis[0], reading->axis[1],
                                 reading->axis[2],
                                 leme_rotation_current(output), &next)) {
      state->pending = false;
    } else if (immediate || entry->rotate_delay == 0) {
      state->chosen = next;
      state->set = true;
      state->pending = false;
      turned = true;
    } else if (!state->pending || state->wanted != next) {
      state->wanted = next;
      state->since = now;
      state->pending = true;
    }
  }
  if (turned) {
    leme_rotation_apply(rotation);
  }
  leme_rotation_arm(rotation, now);
}

static int leme_rotation_handle_delay(void *data) {
  struct leme_rotation *rotation = data;
  const uint32_t now = leme_rotation_now();
  struct leme_output *output;
  bool turned = false;

  wl_list_for_each(output, &rotation->server->outputs, link) {
    const struct leme_output_config *entry = leme_rotation_entry(output);
    struct leme_rotation_output *state = &output->rotation;

    if (entry == NULL || !state->pending ||
        now - state->since < entry->rotate_delay) {
      continue;
    }
    state->chosen = state->wanted;
    state->set = true;
    state->pending = false;
    turned = true;
  }
  if (turned) {
    leme_rotation_apply(rotation);
  }
  leme_rotation_arm(rotation, now);
  return 0;
}

static int leme_rotation_handle_poll(void *data) {
  struct leme_rotation *rotation = data;
  struct leme_rotation_reading reading = {0};

  if (!rotation->running) {
    return 0;
  }
  if (leme_rotation_sample(rotation, &reading)) {
    leme_rotation_read(rotation, &reading, false);
  }
  if (rotation->running) {
    (void)wl_event_source_timer_update(rotation->poll, LEME_ROTATION_POLL_MS);
  }
  return 0;
}

static void leme_rotation_close(struct leme_rotation *rotation) {
  if (rotation->source != NULL) {
    wl_event_source_remove(rotation->source);
    rotation->source = NULL;
  }
  if (rotation->buffer >= 0) {
    (void)close(rotation->buffer);
    rotation->buffer = -1;
    (void)leme_rotation_put(rotation, "buffer/enable", "0");
  }
}

static void leme_rotation_fall_back(struct leme_rotation *rotation,
                                    const char *step, int error) {
  if (!rotation->polled) {
    rotation->polled = true;
    wlr_log(WLR_INFO,
            "leme: accelerometer buffer unavailable (%s: %s), polling", step,
            strerror(error));
  }
  (void)wl_event_source_timer_update(rotation->poll, LEME_ROTATION_POLL_MS);
}

static int leme_rotation_handle_buffer(int fd, uint32_t mask, void *data) {
  struct leme_rotation *rotation = data;
  struct leme_rotation_reading reading = {0};
  uint8_t bytes[384];
  const size_t chunk = sizeof(bytes) / rotation->record * rotation->record;
  bool broken = (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) != 0;
  bool decoded = false;
  int error = EIO;

  while (!broken) {
    const ssize_t length = read(fd, bytes, chunk);

    if (length < 0 && errno == EINTR) {
      continue;
    }
    if (length < 0) {
      error = errno;
      broken = error != EAGAIN;
      break;
    }
    if ((size_t)length < rotation->record) {
      break;
    }
    const uint8_t *last =
        bytes + ((size_t)length / rotation->record - 1) * rotation->record;

    decoded = true;
    for (size_t index = 0; index < LEME_ROTATION_AXES; index++) {
      int64_t raw = 0;

      decoded = decoded && leme_iio_scan_value(&rotation->channels[index], last,
                                               rotation->record, &raw);
      reading.axis[index] = (double)raw + rotation->offset;
    }
  }
  if (broken) {
    leme_rotation_close(rotation);
    leme_rotation_fall_back(rotation, "read", error);
    return 0;
  }
  if (decoded) {
    leme_rotation_read(rotation, &reading, false);
  }
  return 0;
}

static bool leme_rotation_elements(const struct leme_rotation *rotation) {
  const int fd = openat(rotation->directory, "scan_elements",
                        O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR *elements = fd >= 0 ? fdopendir(fd) : NULL;
  const struct dirent *entry;
  bool done = elements != NULL;

  if (elements == NULL) {
    if (fd >= 0) {
      (void)close(fd);
    }
    return false;
  }
  while (done && (entry = readdir(elements)) != NULL) {
    const size_t length = strlen(entry->d_name);
    char name[sizeof("scan_elements/") + sizeof(entry->d_name)];
    bool ours = false;

    if (length < 3 || strcmp(entry->d_name + length - 3, "_en") != 0) {
      continue;
    }
    for (size_t index = 0; index < LEME_ROTATION_AXES; index++) {
      char wanted[32];

      (void)snprintf(wanted, sizeof(wanted), "in_accel_%s_en",
                     leme_rotation_axes[index]);
      ours = ours || strcmp(entry->d_name, wanted) == 0;
    }
    (void)snprintf(name, sizeof(name), "scan_elements/%s", entry->d_name);
    done = leme_rotation_put(rotation, name, ours ? "1" : "0");
  }
  const int error = errno;

  (void)closedir(elements);
  errno = error;
  return done;
}

static bool leme_rotation_layout(struct leme_rotation *rotation) {
  for (size_t index = 0; index < LEME_ROTATION_AXES; index++) {
    char name[48];
    char text[32];
    double position = 0.0;

    (void)snprintf(name, sizeof(name), "scan_elements/in_accel_%s_type",
                   leme_rotation_axes[index]);
    if (!leme_rotation_get(rotation, name, text, sizeof(text)) ||
        !leme_iio_channel_parse(text, &rotation->channels[index])) {
      return false;
    }
    (void)snprintf(name, sizeof(name), "scan_elements/in_accel_%s_index",
                   leme_rotation_axes[index]);
    if (!leme_rotation_number(rotation, name, &position) || position < 0.0 ||
        position > 1024.0) {
      return false;
    }
    rotation->channels[index].index = (uint32_t)position;
  }
  rotation->record =
      leme_iio_scan_layout(rotation->channels, LEME_ROTATION_AXES);
  return rotation->record > 0;
}

static bool leme_rotation_buffer(struct leme_rotation *rotation,
                                 const char **step) {
  struct wl_event_loop *loop =
      wl_display_get_event_loop(rotation->server->display);

  *step = "buffer/enable";
  if (rotation->node == NULL) {
    errno = ENODEV;
    return false;
  }
  if (!leme_rotation_put(rotation, "buffer/enable", "0")) {
    return false;
  }
  *step = "scan_elements";
  if (!leme_rotation_elements(rotation)) {
    return false;
  }
  if (!leme_rotation_layout(rotation)) {
    errno = EINVAL;
    return false;
  }
  *step = "buffer/length";
  if (!leme_rotation_put(rotation, "buffer/length", LEME_ROTATION_LENGTH)) {
    return false;
  }
  (void)leme_rotation_put(rotation, "in_accel_hysteresis",
                          LEME_ROTATION_HYSTERESIS);
  *step = "buffer/enable";
  if (!leme_rotation_put(rotation, "buffer/enable", "1")) {
    return false;
  }
  *step = rotation->node;
  rotation->buffer = open(rotation->node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (rotation->buffer >= 0) {
    rotation->source =
        wl_event_loop_add_fd(loop, rotation->buffer, WL_EVENT_READABLE,
                             leme_rotation_handle_buffer, rotation);
    if (rotation->source != NULL) {
      return true;
    }
    errno = ENOMEM;
  }
  const int error = errno;

  if (rotation->buffer < 0) {
    (void)leme_rotation_put(rotation, "buffer/enable", "0");
  }
  leme_rotation_close(rotation);
  errno = error;
  return false;
}

static void leme_rotation_search(struct leme_rotation *rotation) {
  struct udev *udev = udev_new();
  struct udev_enumerate *enumerate =
      udev != NULL ? udev_enumerate_new(udev) : NULL;
  struct udev_list_entry *entry;

  rotation->searched = true;
  if (enumerate == NULL ||
      udev_enumerate_add_match_subsystem(enumerate, "iio") < 0 ||
      udev_enumerate_scan_devices(enumerate) < 0) {
    goto cleanup;
  }
  udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(enumerate)) {
    const char *path = udev_list_entry_get_name(entry);
    const int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    if (fd < 0 || faccessat(fd, "in_accel_x_raw", F_OK, 0) != 0) {
      if (fd >= 0) {
        (void)close(fd);
      }
      continue;
    }
    struct udev_device *device = udev_device_new_from_syspath(udev, path);
    const char *node = device != NULL ? udev_device_get_devnode(device) : NULL;

    rotation->directory = fd;
    rotation->node = node != NULL ? strdup(node) : NULL;
    (void)udev_device_unref(device);
    (void)leme_rotation_number(rotation, "in_accel_offset", &rotation->offset);
    wlr_log(WLR_INFO, "leme: accelerometer at %s", path);
    break;
  }
  if (rotation->directory < 0) {
    wlr_log(WLR_INFO, "%s", "leme: no accelerometer, auto_rotate does nothing");
  }

cleanup:
  (void)udev_enumerate_unref(enumerate);
  (void)udev_unref(udev);
}

static void leme_rotation_start(struct leme_rotation *rotation) {
  struct leme_rotation_reading reading = {0};
  const char *step = NULL;

  if (!rotation->searched) {
    leme_rotation_search(rotation);
  }
  if (rotation->directory < 0) {
    return;
  }
  rotation->running = true;
  (void)leme_rotation_put(rotation, "buffer/enable", "0");
  if (leme_rotation_sample(rotation, &reading)) {
    leme_rotation_read(rotation, &reading, true);
  }
  if (!rotation->running) {
    return;
  }
  if (!leme_rotation_buffer(rotation, &step)) {
    leme_rotation_fall_back(rotation, step, errno);
  }
}

static void leme_rotation_stop(struct leme_rotation *rotation) {
  struct leme_output *output;

  rotation->running = false;
  leme_rotation_close(rotation);
  (void)wl_event_source_timer_update(rotation->poll, 0);
  (void)wl_event_source_timer_update(rotation->delay, 0);
  wl_list_for_each(output, &rotation->server->outputs, link) {
    output->rotation.pending = false;
  }
}

static bool leme_rotation_wanted(const struct leme_rotation *rotation) {
  const struct leme_server *server = rotation->server;
  const struct leme_output *output;

  if (rotation->locked ||
      (server->session != NULL && !server->session->active)) {
    return false;
  }
  wl_list_for_each(output, &server->outputs, link) {
    if (output->wlr_output->enabled && leme_rotation_entry(output) != NULL) {
      return true;
    }
  }
  return false;
}

void leme_rotation_refresh(struct leme_server *server) {
  struct leme_rotation *rotation = server->rotation;
  struct leme_output *output;

  if (rotation == NULL) {
    return;
  }
  wl_list_for_each(output, &server->outputs, link) {
    if (leme_rotation_entry(output) == NULL) {
      output->rotation = (struct leme_rotation_output){0};
    }
  }
  const bool wanted = leme_rotation_wanted(rotation);

  if (wanted && !rotation->running) {
    leme_rotation_start(rotation);
  } else if (!wanted && rotation->running) {
    leme_rotation_stop(rotation);
  }
}

void leme_rotation_reload(struct leme_server *server) {
  struct leme_rotation *rotation = server->rotation;

  if (rotation != NULL && rotation->running) {
    leme_rotation_stop(rotation);
  }
  leme_rotation_refresh(server);
}

void leme_rotation_manual(struct leme_server *server) {
  struct leme_output *output;
  bool turned = false;

  if (server->rotation == NULL) {
    return;
  }
  wl_list_for_each(output, &server->outputs, link) {
    const struct leme_output_config *entry = leme_rotation_entry(output);
    struct leme_rotation_output *state = &output->rotation;
    const bool flipped = (uint32_t)output->wlr_output->transform > 3u;

    if (entry == NULL) {
      continue;
    }
    if (!flipped && leme_rotation_current(output) ==
                        (state->set ? state->chosen : entry->transform)) {
      continue;
    }
    state->chosen = leme_rotation_current(output);
    state->set = !flipped;
    state->pending = false;
    turned = true;
  }
  if (turned) {
    leme_rotation_set_locked(server, true);
  }
}

bool leme_rotation_locked(const struct leme_server *server) {
  return server->rotation != NULL && server->rotation->locked;
}

void leme_rotation_set_locked(struct leme_server *server, bool locked) {
  struct leme_rotation *rotation = server->rotation;

  if (rotation == NULL || rotation->locked == locked) {
    return;
  }
  rotation->locked = locked;
  leme_public_server_invalidate(server);
  leme_rotation_refresh(server);
}

void leme_rotation_init(struct leme_server *server) {
  struct wl_event_loop *loop = wl_display_get_event_loop(server->display);
  struct leme_rotation *rotation = calloc(1, sizeof(*rotation));

  if (rotation == NULL) {
    return;
  }
  rotation->server = server;
  rotation->directory = -1;
  rotation->buffer = -1;
  rotation->delay =
      wl_event_loop_add_timer(loop, leme_rotation_handle_delay, rotation);
  rotation->poll =
      wl_event_loop_add_timer(loop, leme_rotation_handle_poll, rotation);
  server->rotation = rotation;
  if (rotation->delay == NULL || rotation->poll == NULL) {
    leme_rotation_finish(server);
  }
}

void leme_rotation_finish(struct leme_server *server) {
  struct leme_rotation *rotation = server->rotation;

  if (rotation == NULL) {
    return;
  }
  leme_rotation_close(rotation);
  if (rotation->delay != NULL) {
    wl_event_source_remove(rotation->delay);
  }
  if (rotation->poll != NULL) {
    wl_event_source_remove(rotation->poll);
  }
  if (rotation->directory >= 0) {
    (void)close(rotation->directory);
  }
  free(rotation->node);
  free(rotation);
  server->rotation = NULL;
}
