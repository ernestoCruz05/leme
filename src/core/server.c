#include "core/server.h"
#include "desktop/desktop.h"
#include "desktop/decoration.h"
#include "desktop/drag.h"
#include "desktop/buttons.h"
#include "desktop/strip.h"
#include "overview/overview.h"

#include "config/config.h"
#include "config/internal.h"
#include "config/live.h"
#include "config/render.h"
#include "ipc/ipc.h"
#include "mini/mini.h"
#include "protocols/capture.h"
#include "protocols/data.h"
#include "protocols/decoration.h"
#include "protocols/desktop.h"
#include "protocols/publication.h"
#include "public/server.h"
#include "render/graphics.h"
#include "shell/layer.h"
#include "output/gpu.h"
#include "output/output.h"
#include "protocols/gamma.h"
#include "protocols/output_power.h"
#include "protocols/security.h"
#include "render/render.h"
#ifdef LEME_HAVE_EFFECTS
#include "render/shader.h"
#endif
#include "render/timing.h"
#include "protocols/session.h"
#include "core/session_environment.h"
#include "workspace/tag.h"
#include "protocols/tearing.h"
#include "input/ime.h"
#include "input/input.h"
#include "protocols/input.h"
#include "shell/view.h"
#include "shell/xwayland.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server-protocol.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/util/log.h>

#define LEME_SERVER_RENDERER_RETRY_MS 1000

static void leme_server_handle_session_active(struct wl_listener *listener,
                                              void *data) {
  struct leme_server *server =
      wl_container_of(listener, server, session_active);

  (void)data;
  leme_public_server_invalidate(server);
  if (server->session != NULL) {
    leme_render_handle_session_active(server, server->session->active);
  }
  leme_rotation_refresh(server);
}

static const int leme_server_signals[] = {SIGINT, SIGTERM, SIGHUP};

_Static_assert(
    LEME_ARRAY_LENGTH(leme_server_signals) ==
        LEME_ARRAY_LENGTH(((struct leme_server *)NULL)->signal_sources),
    "one event source per handled signal");

static int leme_server_handle_signal(int signal_number, void *data) {
  struct leme_server *server = data;

  wlr_log(WLR_INFO, "leme: received signal %d", signal_number);
  wl_display_terminate(server->display);
  return 0;
}

void leme_server_report_diagnostics(const struct leme_server *server) {
  const struct leme_config *config = server->config;
  size_t index;

  leme_graphics_report_effects(server);
  if (config == NULL || config->diagnostics.count == 0) {
    return;
  }
  wlr_log(WLR_ERROR, "leme: %zu configuration problems in %s",
          config->diagnostics.count,
          config->path == NULL ? "the configuration" : config->path);
  for (index = 0; index < config->diagnostics.count; index++) {
    const struct leme_diagnostic *entry = &config->diagnostics.entries[index];
    char *compact = leme_diagnostic_render_compact(config, entry);

    if (compact != NULL) {
      wlr_log(WLR_ERROR, "leme: %s", compact);
      free(compact);
    }
  }
  if (config->diagnostics.truncated) {
    wlr_log(WLR_ERROR, "%s",
            "leme: further configuration problems were not recorded");
  }
}

static void leme_server_read_config(struct leme_server *server) {
  const char *path = leme_config_path();
  char *error = NULL;

  if (path != NULL && access(path, R_OK) == 0) {
    server->startup_config = leme_config_load(path, &error);
    if (server->startup_config == NULL) {
      wlr_log(WLR_ERROR, "leme: initial config failed: %s",
              error == NULL ? "unknown error" : error);
    }
    free(error);
  } else if (path != NULL && errno != ENOENT) {
    wlr_log(WLR_ERROR, "leme: cannot read %s: %s; starting with safe defaults",
            path, strerror(errno));
  } else {
    wlr_log(WLR_INFO, "%s", "leme: using safe configuration defaults");
  }
}

static bool leme_server_config_wants_hdr(const struct leme_config *config) {
  if (config == NULL) {
    return false;
  }
  for (size_t index = 0; index < config->output_count; index++) {
    if (config->outputs[index].hdr) {
      return true;
    }
  }
  return false;
}

static struct wlr_renderer *
leme_server_create_named_renderer(struct leme_server *server,
                                  const char *name) {
  struct wlr_renderer *renderer = NULL;

  if (setenv("WLR_RENDERER", name, 1) == 0) {
    renderer = wlr_renderer_autocreate(server->backend);
    (void)unsetenv("WLR_RENDERER");
  }
  return renderer;
}

static struct wlr_renderer *
leme_server_create_renderer(struct leme_server *server) {
  const struct leme_config *config = server->startup_config;
  struct wlr_renderer *renderer = NULL;

  if (getenv("WLR_RENDERER") != NULL) {
    return wlr_renderer_autocreate(server->backend);
  }
  if (config != NULL && config->renderer != LEME_RENDERER_AUTO) {
    const char *name = leme_choice_renderer[config->renderer];

    renderer = leme_server_create_named_renderer(server, name);
    if (renderer != NULL) {
      wlr_log(WLR_INFO, "leme: starting the %s renderer from the style block",
              name);
      return renderer;
    }
    wlr_log(WLR_ERROR,
            "leme: the %s renderer from the style block failed; falling back "
            "to auto",
            name);
  }
  if (!leme_server_config_wants_hdr(config)) {
    return wlr_renderer_autocreate(server->backend);
  }
  renderer = leme_server_create_named_renderer(server, "vulkan");
  if (renderer != NULL) {
    wlr_log(WLR_INFO, "%s",
            "leme: hdr is on in the config; starting the Vulkan renderer");
    return renderer;
  }
  wlr_log(WLR_ERROR, "%s",
          "leme: hdr is on in the config; Vulkan failed, using the default "
          "renderer");
  return wlr_renderer_autocreate(server->backend);
}

static void leme_server_handle_renderer_lost(struct wl_listener *listener,
                                             void *data) {
  struct leme_server *server = wl_container_of(listener, server, renderer_lost);

  (void)data;
  if (server->renderer_recovering) {
    return;
  }
  wlr_log(WLR_ERROR, "%s", "leme: the GPU was reset; starting a new renderer");
  server->renderer_recovering = true;
  (void)wl_event_source_timer_update(server->renderer_recovery,
                                     LEME_SERVER_RENDERER_RETRY_MS);
}

#ifdef LEME_HAVE_EFFECTS
static void leme_server_set_shaders(struct leme_server *server,
                                    struct leme_render_shaders *shaders) {
  leme_render_shaders_destroy(server->shaders);
  server->shaders = shaders;
  leme_render_shader_apply_outputs(server);
  leme_render_refresh_views(server);
}
#endif

static int leme_server_handle_renderer_recovery(void *data) {
  struct leme_server *server = data;
  struct wlr_renderer *lost_renderer = server->renderer;
  struct wlr_allocator *lost_allocator = server->allocator;
  struct wlr_renderer *renderer = leme_server_create_named_renderer(
      server, leme_graphics_renderer_name(lost_renderer));
  struct wlr_allocator *allocator =
      renderer == NULL ? NULL
                       : wlr_allocator_autocreate(server->backend, renderer);
  struct leme_output *output;

  if (allocator == NULL) {
    wlr_log(WLR_ERROR, "%s",
            "leme: no renderer after the GPU reset; trying again");
    if (renderer != NULL) {
      wlr_renderer_destroy(renderer);
    }
    (void)wl_event_source_timer_update(server->renderer_recovery,
                                       LEME_SERVER_RENDERER_RETRY_MS);
    return 0;
  }

  leme_input_workspace_gesture_cancel(server);
  leme_overview_close(server);
  leme_animation_manager_finish_all(&server->animations);
  leme_capture_invalidate_all(server);
#ifdef LEME_HAVE_EFFECTS
  leme_server_set_shaders(server, NULL);
#endif

  server->renderer = renderer;
  server->allocator = allocator;
  wl_list_remove(&server->renderer_lost.link);
  wl_signal_add(&renderer->events.lost, &server->renderer_lost);
  wlr_compositor_set_renderer(server->compositor, renderer);
  wl_list_for_each(output, &server->outputs, link) {
    if (!wlr_output_init_render(output->wlr_output, allocator, renderer)) {
      wlr_log(WLR_ERROR, "leme: output %s cannot use the new renderer",
              output->wlr_output->name);
    }
  }
  wlr_allocator_destroy(lost_allocator);
  wlr_renderer_destroy(lost_renderer);

#ifdef LEME_HAVE_EFFECTS
  leme_server_set_shaders(server,
                          leme_render_shaders_create(server, server->config));
#endif
  if (!server->cursor_hidden) {
    leme_desktop_cursor_default(server);
  }
  wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
  server->renderer_recovering = false;
  wl_list_for_each(output, &server->outputs, link) {
    wlr_output_schedule_frame(output->wlr_output);
  }
  wlr_log(WLR_INFO, "%s", "leme: the renderer is back");
  return 0;
}

static bool leme_server_load_config(struct leme_server *server) {
  struct leme_config *defaults = leme_config_defaults();
  struct leme_config *loaded = server->startup_config;
  char *error = NULL;

  server->startup_config = NULL;
  if (defaults == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to allocate safe defaults");
    leme_config_destroy(loaded);
    return false;
  }
  if (loaded != NULL) {
    if (leme_config_apply(server, loaded, &error)) {
      wlr_log(WLR_INFO, "leme: loaded %s", leme_config_path());
      leme_server_report_diagnostics(server);
      leme_config_destroy(defaults);
      free(error);
      return true;
    }
    wlr_log(WLR_ERROR, "leme: initial config failed: %s",
            error == NULL ? "unknown error" : error);
    leme_config_destroy(loaded);
    free(error);
    error = NULL;
  }
  if (!leme_config_apply(server, defaults, &error)) {
    wlr_log(WLR_ERROR, "leme: safe defaults failed: %s",
            error == NULL ? "unknown error" : error);
    leme_config_destroy(defaults);
    free(error);
    return false;
  }
  free(error);
  return true;
}

bool leme_server_init(struct leme_server *server) {
  sigset_t handled;

  (void)sigemptyset(&handled);
  for (size_t index = 0; index < LEME_ARRAY_LENGTH(leme_server_signals);
       index++) {
    (void)sigaddset(&handled, leme_server_signals[index]);
  }
  (void)sigprocmask(SIG_BLOCK, &handled, NULL);

  memset(server, 0, sizeof(*server));
  wl_list_init(&server->new_output.link);
  wl_list_init(&server->session_active.link);
  wl_list_init(&server->renderer_lost.link);
  wl_list_init(&server->layer_surfaces);
  leme_animation_manager_init(&server->animations);

  server->display = wl_display_create();
  if (server->display == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create Wayland display");
    return false;
  }

  if (!leme_public_server_init(server)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: public model unavailable; compositor startup continues");
  }

  if (!leme_gpu_create_backend(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create backend");
    return false;
  }
  if (server->session != NULL) {
    server->session_active.notify = leme_server_handle_session_active;
    wl_signal_add(&server->session->events.active, &server->session_active);
  }

  leme_server_read_config(server);
  server->renderer = leme_server_create_renderer(server);
  if (server->renderer == NULL ||
      !wlr_renderer_init_wl_shm(server->renderer, server->display)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create renderer");
    return false;
  }
  server->renderer_recovery =
      wl_event_loop_add_timer(wl_display_get_event_loop(server->display),
                              leme_server_handle_renderer_recovery, server);
  if (server->renderer_recovery == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create the recovery timer");
    return false;
  }
  server->renderer_lost.notify = leme_server_handle_renderer_lost;
  wl_signal_add(&server->renderer->events.lost, &server->renderer_lost);

  if (!leme_render_timing_parse(getenv("LEME_RENDER_TIMING"),
                                &server->render_timing_seconds)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: LEME_RENDER_TIMING must be a whole number of seconds from "
            "1 through 60; render timing is off");
  }

  server->allocator =
      wlr_allocator_autocreate(server->backend, server->renderer);
  if (server->allocator == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create allocator");
    return false;
  }

  server->compositor =
      wlr_compositor_create(server->display, 5, server->renderer);
  if (server->compositor == NULL ||
      wlr_subcompositor_create(server->display) == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create Wayland globals");
    return false;
  }
  server->viewporter = wlr_viewporter_create(server->display);
  server->fractional_scale_manager =
      wlr_fractional_scale_manager_v1_create(server->display, 1);
  if (server->viewporter == NULL || server->fractional_scale_manager == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create surface globals");
    return false;
  }

  server->output_layout = wlr_output_layout_create(server->display);
  if (server->output_layout == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create output layout");
    return false;
  }

  leme_render_init(server);
  if (server->scene == NULL || server->scene_output_layout == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create scene");
    return false;
  }
  if (!leme_graphics_init(server)) {
    return false;
  }
  if (!leme_capture_init(server) || !leme_tearing_init(server)) {
    return false;
  }

  server->seat = wlr_seat_create(server->display, "leme-seat");
  if (server->seat == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create seat");
    return false;
  }
  if (!leme_data_init(server)) {
    return false;
  }
  if (!leme_session_init(server)) {
    return false;
  }

  if (!leme_server_load_config(server)) {
    return false;
  }

  leme_input_init(server);
  if (server->cursor == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create cursor");
    return false;
  }
  server->ime = leme_ime_create(server);
  if (server->ime == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create input method support");
  }
  if (!leme_input_protocols_init(server)) {
    return false;
  }
  server->pointer_gestures = wlr_pointer_gestures_v1_create(server->display);
  if (server->pointer_gestures == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create pointer gestures");
    return false;
  }
  if (!leme_scratchpad_init(server) || !leme_sticky_init(server)) {
    return false;
  }
  leme_xwayland_init(server);
  leme_view_init(server);
  if (server->xdg_shell == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create xdg shell");
    return false;
  }
  if (!leme_layer_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create layer shell");
    return false;
  }
  if (!leme_desktop_init(server)) {
    return false;
  }

  if (!leme_output_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to initialize output management");
    return false;
  }
  if (!leme_desk_strip_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: minimized recovery strip unavailable");
  }
  leme_desk_decoration_init(server);
  if (!leme_desk_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: desktop UI is unavailable");
  }
  if (!leme_output_power_init(server)) {
    wlr_log(WLR_ERROR, "%s",
            "leme: failed to initialize output power management");
    return false;
  }
  if (!leme_gamma_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to initialize gamma control");
    return false;
  }
  if (!leme_security_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to initialize security contexts");
    return false;
  }

  if (!leme_publication_init(server)) {
    return false;
  }
  if (!leme_decoration_protocol_init(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create the decoration global");
    return false;
  }

  for (size_t index = 0; index < LEME_ARRAY_LENGTH(leme_server_signals);
       index++) {
    server->signal_sources[index] = wl_event_loop_add_signal(
        wl_display_get_event_loop(server->display), leme_server_signals[index],
        leme_server_handle_signal, server);
    if (server->signal_sources[index] == NULL) {
      wlr_log(WLR_ERROR, "leme: failed to register handler for signal %d",
              leme_server_signals[index]);
      return false;
    }
  }

  server->socket = wl_display_add_socket_auto(server->display);
  if (server->socket == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create Wayland socket");
    return false;
  }

  if (!leme_public_server_prepare(server)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to prepare public runtime metadata");
  }
  if (!leme_ipc_init(server)) {
    return false;
  }

  return true;
}

int leme_server_run(struct leme_server *server) {
  if (!wlr_backend_start(server->backend)) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to start backend");
    return EXIT_FAILURE;
  }

  server->started = true;
  leme_input_switches_sync(server);
  wlr_log(WLR_INFO, "leme: WAYLAND_DISPLAY=%s", server->socket);
  leme_session_environment_publish(server);
  leme_config_launch_startup(server);
  wl_display_run(server->display);
  return EXIT_SUCCESS;
}

void leme_server_finish(struct leme_server *server) {
  if (server == NULL)
    return;
  if (server->display == NULL) {
    leme_public_server_finish(server);
    return;
  }
  leme_session_environment_withdraw(server);
  leme_desk_buttons_finish(server);
  leme_desk_drag_finish(server);
  leme_overview_close(server);
  leme_mini_close(server);
  leme_desk_owner_finish(server);
  leme_desk_decoration_finish(server);
  leme_desk_strip_finish(server);
  leme_desk_finish(server);
  leme_input_gesture_cancel(server);
  leme_xwayland_finish(server);
  if (server->display != NULL) {
    wl_display_destroy_clients(server->display);
  }
  leme_sticky_finish(server);
  leme_scratchpad_finish(server);

  leme_desktop_finish(server);
  leme_tearing_finish(server);
  leme_capture_finish(server);
  leme_session_finish(server);
  leme_data_finish(server);
  leme_input_protocols_finish(server);
  leme_ime_destroy(server->ime);
  server->ime = NULL;
  leme_input_finish(server);
  leme_view_finish(server);
  leme_layer_finish(server);
  leme_ipc_finish(server);
  leme_decoration_protocol_finish(server);
  leme_publication_finish(server);
  leme_gamma_finish(server);
  leme_output_power_finish(server);
  leme_output_finish(server);

  for (size_t index = 0; index < LEME_ARRAY_LENGTH(server->signal_sources);
       index++) {
    if (server->signal_sources[index] != NULL) {
      wl_event_source_remove(server->signal_sources[index]);
      server->signal_sources[index] = NULL;
    }
  }

  if (server->session_active.link.next != NULL) {
    wl_list_remove(&server->session_active.link);
    server->session_active.link.next = NULL;
    server->session_active.link.prev = NULL;
  }
  leme_gpu_finish(server);
  if (server->backend != NULL) {
    wlr_backend_destroy(server->backend);
    server->backend = NULL;
  }

  if (server->config_store != NULL) {
    leme_config_live_finish(server);
  }
  leme_config_destroy(server->config);
  server->config = NULL;
  leme_config_destroy(server->startup_config);
  server->startup_config = NULL;

  leme_animation_manager_finish(&server->animations);
  leme_render_finish(server);
  leme_graphics_finish(server);

  if (server->output_layout != NULL) {
    wlr_output_layout_destroy(server->output_layout);
    server->output_layout = NULL;
  }

  if (server->seat != NULL) {
    wlr_seat_destroy(server->seat);
    server->seat = NULL;
  }

  if (server->allocator != NULL) {
    wlr_allocator_destroy(server->allocator);
    server->allocator = NULL;
  }

  if (server->renderer_recovery != NULL) {
    wl_event_source_remove(server->renderer_recovery);
    server->renderer_recovery = NULL;
  }
  if (server->renderer != NULL) {
    wl_list_remove(&server->renderer_lost.link);
    wlr_renderer_destroy(server->renderer);
    server->renderer = NULL;
  }

  leme_public_server_finish(server);
  if (server->display != NULL) {
    wl_display_destroy(server->display);
    server->display = NULL;
  }
  server->compositor = NULL;
  server->viewporter = NULL;
  server->fractional_scale_manager = NULL;
}
