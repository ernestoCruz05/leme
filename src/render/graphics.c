#include "render/graphics.h"

#include "config/config.h"
#include "core/server.h"

#include <stdlib.h>
#include <wlr/config.h>
#if WLR_HAS_GLES2_RENDERER
#include <wlr/render/gles2.h>
#endif
#if WLR_HAS_VULKAN_RENDERER
#include <wlr/render/vulkan.h>
#endif
#include <wlr/render/pixman.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_color_management_v1.h>
#include <wlr/types/wlr_content_type_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/util/log.h>

static bool leme_graphics_is_gles2(struct wlr_renderer *renderer) {
#if WLR_HAS_GLES2_RENDERER
  return wlr_renderer_is_gles2(renderer);
#else
  (void)renderer;
  return false;
#endif
}

static bool leme_graphics_is_vulkan(struct wlr_renderer *renderer) {
#if WLR_HAS_VULKAN_RENDERER
  return wlr_renderer_is_vk(renderer);
#else
  (void)renderer;
  return false;
#endif
}

const char *leme_graphics_renderer_name(struct wlr_renderer *renderer) {
  if (leme_graphics_is_vulkan(renderer)) {
    return "vulkan";
  }
  return leme_graphics_is_gles2(renderer) ? "gles2" : "pixman";
}

static bool leme_graphics_init_color_manager(struct leme_server *server) {
  const enum wp_color_manager_v1_render_intent intents[] = {
      WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL,
  };
  size_t transfer_functions_len = 0;
  size_t primaries_len = 0;
  enum wp_color_manager_v1_transfer_function *transfer_functions =
      wlr_color_manager_v1_transfer_function_list_from_renderer(
          server->renderer, &transfer_functions_len);
  enum wp_color_manager_v1_primaries *primaries =
      wlr_color_manager_v1_primaries_list_from_renderer(server->renderer,
                                                        &primaries_len);

  if (transfer_functions != NULL && primaries != NULL) {
    server->color_manager = wlr_color_manager_v1_create(
        server->display, 2,
        &(struct wlr_color_manager_v1_options){
            .features =
                {
                    .parametric = true,
                    .set_mastering_display_primaries = true,
                },
            .render_intents = intents,
            .render_intents_len = sizeof(intents) / sizeof(intents[0]),
            .transfer_functions = transfer_functions,
            .transfer_functions_len = transfer_functions_len,
            .primaries = primaries,
            .primaries_len = primaries_len,
        });
  }
  free(transfer_functions);
  free(primaries);
  if (server->color_manager == NULL) {
    return false;
  }
  wlr_scene_set_color_manager_v1(server->scene, server->color_manager);
  return true;
}

#define LEME_GRAPHICS_STAGING_IDLE_MS 2000

#if defined(LEME_HAVE_EFFECTS) && WLR_HAS_VULKAN_RENDERER
static int leme_graphics_handle_staging_idle(void *data) {
  struct leme_server *server = data;

  wlr_vk_renderer_release_staging(server->renderer);
  return 0;
}
#endif

bool leme_graphics_init(struct leme_server *server) {
  const struct wlr_drm_format_set *dmabuf_formats =
      wlr_renderer_get_texture_formats(server->renderer, WLR_BUFFER_CAP_DMABUF);
  int drm_fd = wlr_renderer_get_drm_fd(server->renderer);

  if (dmabuf_formats != NULL && drm_fd >= 0) {
    server->linux_dmabuf = wlr_linux_dmabuf_v1_create_with_renderer(
        server->display, 5, server->renderer);
    if (server->linux_dmabuf == NULL) {
      goto error;
    }
    wlr_scene_set_linux_dmabuf_v1(server->scene, server->linux_dmabuf);
  } else {
    wlr_log(WLR_INFO, "%s", "leme: renderer does not support linux-dmabuf");
  }

  if (drm_fd >= 0 && server->renderer->features.timeline &&
      server->backend->features.timeline) {
    server->linux_drm_syncobj =
        wlr_linux_drm_syncobj_manager_v1_create(server->display, 1, drm_fd);
    if (server->linux_drm_syncobj == NULL) {
      goto error;
    }
  } else {
    wlr_log(WLR_INFO, "%s",
            "leme: renderer/backend does not support explicit sync");
  }

  server->presentation =
      wlr_presentation_create(server->display, server->backend, 2);
  server->single_pixel_buffer_manager =
      wlr_single_pixel_buffer_manager_v1_create(server->display);
  server->alpha_modifier = wlr_alpha_modifier_v1_create(server->display);
  server->content_type_manager =
      wlr_content_type_manager_v1_create(server->display, 1);
  if (server->presentation == NULL ||
      server->single_pixel_buffer_manager == NULL ||
      server->alpha_modifier == NULL || server->content_type_manager == NULL) {
    goto error;
  }
  if (server->renderer->features.input_color_transform &&
      !leme_graphics_init_color_manager(server)) {
    goto error;
  }
#if defined(LEME_HAVE_EFFECTS) && WLR_HAS_VULKAN_RENDERER
  if (wlr_renderer_is_vk(server->renderer)) {
    server->staging_idle =
        wl_event_loop_add_timer(wl_display_get_event_loop(server->display),
                                leme_graphics_handle_staging_idle, server);
    if (server->staging_idle == NULL) {
      goto error;
    }
  }
#endif
  return true;

error:
  wlr_log(WLR_ERROR, "%s", "leme: failed to create graphics globals");
  return false;
}

void leme_graphics_frame_drawn(struct leme_server *server) {
  if (server->staging_idle != NULL) {
    (void)wl_event_source_timer_update(server->staging_idle,
                                       LEME_GRAPHICS_STAGING_IDLE_MS);
  }
}

void leme_graphics_finish(struct leme_server *server) {
  if (server->staging_idle != NULL) {
    wl_event_source_remove(server->staging_idle);
    server->staging_idle = NULL;
  }
  server->linux_dmabuf = NULL;
  server->linux_drm_syncobj = NULL;
  server->presentation = NULL;
  server->single_pixel_buffer_manager = NULL;
  server->alpha_modifier = NULL;
  server->content_type_manager = NULL;
  server->color_manager = NULL;
}

bool leme_graphics_effects_supported(const struct leme_server *server) {
#ifdef LEME_HAVE_EFFECTS
  return server != NULL && server->renderer != NULL &&
         (leme_graphics_is_gles2(server->renderer) ||
          leme_graphics_is_vulkan(server->renderer));
#else
  (void)server;
  return false;
#endif
}

void leme_graphics_report_effects(const struct leme_server *server) {
  const struct leme_config *config = server->config;

#ifndef LEME_HAVE_EFFECTS
  if (config != NULL && config->shader_count > 0) {
    wlr_log(WLR_ERROR, "%s",
            "leme: shader blocks do nothing in a build without "
            "-Deffects=true");
  }
#endif
  if (config == NULL || (config->blur <= 0 && config->corner_radius <= 0)) {
    return;
  }
#ifdef LEME_HAVE_EFFECTS
  if (server->renderer == NULL || leme_graphics_is_gles2(server->renderer) ||
      leme_graphics_is_vulkan(server->renderer) ||
      wlr_renderer_is_pixman(server->renderer)) {
    return;
  }
  wlr_log(WLR_ERROR, "%s",
          "leme: style blur and corner_radius do nothing with this renderer; "
          "they need WLR_RENDERER=gles2, vulkan or pixman");
#else
  wlr_log(WLR_ERROR, "%s",
          "leme: style blur and corner_radius do nothing in a build without "
          "-Deffects=true");
#endif
}
