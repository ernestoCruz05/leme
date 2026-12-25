#include "protocols/input.h"

#include "input/input.h"
#include "render/render.h"
#include "core/server.h"
#include "desktop/owner.h"
#include "protocols/session.h"
#include "pointer-warp-v1-protocol.h"

#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>
#include <wlr/util/region.h>

struct leme_pointer_constraint {
  struct leme_input_protocols *protocols;
  struct wlr_pointer_constraint_v1 *constraint;
  struct wl_list link;
  struct wl_listener set_region;
  struct wl_listener destroy;
};

struct leme_shortcuts_inhibitor {
  struct leme_input_protocols *protocols;
  struct wlr_keyboard_shortcuts_inhibitor_v1 *inhibitor;
  struct wl_list link;
  struct wl_listener destroy;
};

struct leme_input_protocols {
  struct leme_server *server;
  struct wlr_relative_pointer_manager_v1 *relative_pointer_manager;
  struct wlr_pointer_constraints_v1 *pointer_constraints;
  struct wlr_keyboard_shortcuts_inhibit_manager_v1 *shortcuts_inhibit;
  struct wl_global *pointer_warp;
  struct wl_list constraints;
  struct wl_list inhibitors;
  struct wlr_pointer_constraint_v1 *active_constraint;
  struct leme_shortcuts_inhibitor *active_inhibitor;
  struct wl_listener new_constraint;
  struct wl_listener new_inhibitor;
};

struct leme_cursor_hint {
  struct wlr_surface *surface;
  int surf_x;
  int surf_y;
  double lx;
  double ly;
  bool valid;
};

static pixman_region32_t *leme_input_protocols_constraint_region(
    struct wlr_pointer_constraint_v1 *constraint) {
  if (pixman_region32_empty(&constraint->region) &&
      pixman_region32_empty(&constraint->current.region)) {
    return &constraint->surface->input_region;
  }
  return &constraint->region;
}

static bool leme_input_protocols_constraint_hit(
    struct leme_input_protocols *protocols,
    struct wlr_pointer_constraint_v1 *constraint, struct leme_render_hit *hit) {
  struct leme_server *server = protocols->server;
  struct wlr_surface *focused = server->seat->keyboard_state.focused_surface;

  if (leme_desk_owner_modal(server) || focused == NULL ||
      constraint->surface == NULL ||
      wlr_surface_get_root_surface(focused) !=
          wlr_surface_get_root_surface(constraint->surface) ||
      !leme_render_at(server, server->cursor->x, server->cursor->y, hit) ||
      hit->surface != constraint->surface ||
      server->seat->pointer_state.focused_surface != constraint->surface) {
    return false;
  }
  return pixman_region32_contains_point(
      leme_input_protocols_constraint_region(constraint),
      (int)floor(hit->surface_x), (int)floor(hit->surface_y), NULL);
}

static struct leme_cursor_hint leme_input_protocols_cursor_hint(
    const struct leme_input_protocols *protocols,
    const struct wlr_pointer_constraint_v1 *constraint) {
  struct leme_cursor_hint hint = {0};

  if (constraint->type != WLR_POINTER_CONSTRAINT_V1_LOCKED ||
      !constraint->current.cursor_hint.enabled || constraint->surface == NULL) {
    return hint;
  }
  const double sx = constraint->current.cursor_hint.x;
  const double sy = constraint->current.cursor_hint.y;
  if (!isfinite(sx) || !isfinite(sy) ||
      !wlr_surface_point_accepts_input(constraint->surface, sx, sy) ||
      !leme_render_surface_coords(protocols->server, constraint->surface,
                                  &hint.surf_x, &hint.surf_y)) {
    return hint;
  }
  hint.lx = (double)hint.surf_x + sx;
  hint.ly = (double)hint.surf_y + sy;
  if (!isfinite(hint.lx) || !isfinite(hint.ly)) {
    return hint;
  }
  hint.surface = constraint->surface;
  hint.valid = true;
  return hint;
}

static void
leme_input_protocols_apply_cursor_hint(struct leme_input_protocols *protocols,
                                       const struct leme_cursor_hint *hint) {
  struct leme_server *server = protocols->server;

  if (!hint->valid ||
      !wlr_cursor_warp(server->cursor, NULL, hint->lx, hint->ly)) {
    return;
  }
  if (server->seat->pointer_state.focused_surface == hint->surface) {
    wlr_seat_pointer_warp(server->seat,
                          server->cursor->x - (double)hint->surf_x,
                          server->cursor->y - (double)hint->surf_y);
  }
  leme_input_pointer_rebase(server);
}

static void leme_input_protocols_deactivate_constraint(
    struct leme_input_protocols *protocols) {
  struct wlr_pointer_constraint_v1 *constraint = protocols->active_constraint;

  if (constraint == NULL) {
    return;
  }
  const struct leme_cursor_hint hint =
      leme_input_protocols_cursor_hint(protocols, constraint);
  protocols->active_constraint = NULL;
  wlr_pointer_constraint_v1_send_deactivated(constraint);
  leme_input_protocols_apply_cursor_hint(protocols, &hint);
}

static void leme_input_protocols_activate_constraint(
    struct leme_input_protocols *protocols,
    struct wlr_pointer_constraint_v1 *constraint) {
  if (protocols->active_constraint == constraint) {
    return;
  }
  leme_input_protocols_deactivate_constraint(protocols);
  protocols->active_constraint = constraint;
  leme_desk_owner_cancel(protocols->server);
  wlr_pointer_constraint_v1_send_activated(constraint);
}

void leme_input_protocols_update_pointer_focus(struct leme_server *server) {
  struct leme_input_protocols *protocols = server->input_protocols;
  struct wlr_pointer_constraint_v1 *constraint = NULL;
  struct wlr_surface *surface;
  struct leme_render_hit hit;

  if (protocols == NULL) {
    return;
  }
  if (leme_input_pointer_grab_active(server) || leme_desk_owner_modal(server)) {
    leme_input_protocols_deactivate_constraint(protocols);
    return;
  }
  surface = server->seat->pointer_state.focused_surface;
  if (surface != NULL && server->seat->drag == NULL) {
    constraint = wlr_pointer_constraints_v1_constraint_for_surface(
        protocols->pointer_constraints, surface, server->seat);
    if (constraint != NULL &&
        !leme_input_protocols_constraint_hit(protocols, constraint, &hit)) {
      constraint = NULL;
    }
  }
  if (constraint == NULL) {
    leme_input_protocols_deactivate_constraint(protocols);
  } else {
    leme_input_protocols_activate_constraint(protocols, constraint);
  }
}

static void
leme_input_protocols_handle_constraint_region(struct wl_listener *listener,
                                              void *data) {
  struct leme_pointer_constraint *wrapper =
      wl_container_of(listener, wrapper, set_region);

  (void)data;
  leme_input_protocols_update_pointer_focus(wrapper->protocols->server);
}

static void
leme_input_protocols_handle_constraint_destroy(struct wl_listener *listener,
                                               void *data) {
  struct leme_pointer_constraint *wrapper =
      wl_container_of(listener, wrapper, destroy);
  struct leme_input_protocols *protocols = wrapper->protocols;
  const bool was_active = protocols->active_constraint == wrapper->constraint;
  const struct leme_cursor_hint hint =
      was_active
          ? leme_input_protocols_cursor_hint(protocols, wrapper->constraint)
          : (struct leme_cursor_hint){0};

  (void)data;
  if (was_active) {
    protocols->active_constraint = NULL;
  }
  wl_list_remove(&wrapper->set_region.link);
  wl_list_remove(&wrapper->destroy.link);
  wl_list_remove(&wrapper->link);
  free(wrapper);
  leme_input_protocols_apply_cursor_hint(protocols, &hint);
}

static void
leme_input_protocols_handle_new_constraint(struct wl_listener *listener,
                                           void *data) {
  struct leme_input_protocols *protocols =
      wl_container_of(listener, protocols, new_constraint);
  struct wlr_pointer_constraint_v1 *constraint = data;
  struct leme_pointer_constraint *wrapper = calloc(1, sizeof(*wrapper));

  if (wrapper == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to track pointer constraint");
    return;
  }
  wrapper->protocols = protocols;
  wrapper->constraint = constraint;
  wrapper->set_region.notify = leme_input_protocols_handle_constraint_region;
  wl_signal_add(&constraint->events.set_region, &wrapper->set_region);
  wrapper->destroy.notify = leme_input_protocols_handle_constraint_destroy;
  wl_signal_add(&constraint->events.destroy, &wrapper->destroy);
  wl_list_insert(&protocols->constraints, &wrapper->link);
  leme_input_protocols_update_pointer_focus(protocols->server);
}

void leme_input_protocols_update_keyboard_focus(struct leme_server *server) {
  struct leme_input_protocols *protocols = server->input_protocols;
  struct leme_shortcuts_inhibitor *wrapper;
  struct leme_shortcuts_inhibitor *target = NULL;
  struct wlr_surface *focused;

  if (protocols == NULL) {
    return;
  }
  focused = server->seat->keyboard_state.focused_surface;
  wl_list_for_each(wrapper, &protocols->inhibitors, link) {
    if (wrapper->inhibitor->seat == server->seat &&
        wrapper->inhibitor->surface == focused) {
      target = wrapper;
      break;
    }
  }
  if (protocols->active_inhibitor == target) {
    leme_input_protocols_update_pointer_focus(server);
    return;
  }
  if (protocols->active_inhibitor != NULL) {
    wlr_keyboard_shortcuts_inhibitor_v1_deactivate(
        protocols->active_inhibitor->inhibitor);
  }
  protocols->active_inhibitor = target;
  leme_desk_owner_cancel(server);
  if (target != NULL) {
    wlr_keyboard_shortcuts_inhibitor_v1_activate(target->inhibitor);
    leme_input_set_mode(server, "common");
  }
  leme_input_protocols_update_pointer_focus(server);
}

bool leme_input_protocols_shortcuts_inhibited(
    const struct leme_server *server) {
  const struct leme_input_protocols *protocols = server->input_protocols;

  return protocols != NULL && protocols->active_inhibitor != NULL &&
         protocols->active_inhibitor->inhibitor->active &&
         protocols->active_inhibitor->inhibitor->seat == server->seat &&
         protocols->active_inhibitor->inhibitor->surface ==
             server->seat->keyboard_state.focused_surface;
}

bool leme_input_protocols_toggle_shortcuts_inhibit(struct leme_server *server) {
  struct leme_input_protocols *protocols = server->input_protocols;
  struct wlr_keyboard_shortcuts_inhibitor_v1 *inhibitor;

  if (protocols == NULL || protocols->active_inhibitor == NULL) {
    wlr_log(WLR_INFO, "%s",
            "leme: the focused window does not inhibit shortcuts");
    return false;
  }
  inhibitor = protocols->active_inhibitor->inhibitor;
  leme_desk_owner_cancel(server);
  if (inhibitor->active) {
    wlr_keyboard_shortcuts_inhibitor_v1_deactivate(inhibitor);
  } else {
    wlr_keyboard_shortcuts_inhibitor_v1_activate(inhibitor);
    leme_input_set_mode(server, "common");
  }
  return true;
}

static void
leme_input_protocols_handle_inhibitor_destroy(struct wl_listener *listener,
                                              void *data) {
  struct leme_shortcuts_inhibitor *wrapper =
      wl_container_of(listener, wrapper, destroy);
  struct leme_input_protocols *protocols = wrapper->protocols;

  (void)data;
  if (protocols->active_inhibitor == wrapper) {
    protocols->active_inhibitor = NULL;
  }
  wl_list_remove(&wrapper->destroy.link);
  wl_list_remove(&wrapper->link);
  free(wrapper);
  leme_input_protocols_update_keyboard_focus(protocols->server);
}

static void
leme_input_protocols_handle_new_inhibitor(struct wl_listener *listener,
                                          void *data) {
  struct leme_input_protocols *protocols =
      wl_container_of(listener, protocols, new_inhibitor);
  struct wlr_keyboard_shortcuts_inhibitor_v1 *inhibitor = data;
  struct leme_shortcuts_inhibitor *wrapper = calloc(1, sizeof(*wrapper));

  if (wrapper == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to track shortcut inhibitor");
    return;
  }
  wrapper->protocols = protocols;
  wrapper->inhibitor = inhibitor;
  wrapper->destroy.notify = leme_input_protocols_handle_inhibitor_destroy;
  wl_signal_add(&inhibitor->events.destroy, &wrapper->destroy);
  wl_list_insert(&protocols->inhibitors, &wrapper->link);
  leme_input_protocols_update_keyboard_focus(protocols->server);
}

static uint32_t leme_input_protocols_now_msec(void) {
  struct timespec now = {0};

  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_sec < 0 ||
      now.tv_nsec < 0) {
    return 0;
  }
  return (uint32_t)((uint64_t)now.tv_sec * 1000u +
                    (uint64_t)now.tv_nsec / 1000000u);
}

static void leme_input_protocols_warp_destroy(struct wl_client *client,
                                              struct wl_resource *resource) {
  (void)client;
  wl_resource_destroy(resource);
}

static void leme_input_protocols_warp_pointer(
    struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *surface_resource, struct wl_resource *pointer_resource,
    wl_fixed_t x, wl_fixed_t y, uint32_t serial) {
  struct leme_input_protocols *protocols = wl_resource_get_user_data(resource);
  const double sx = wl_fixed_to_double(x);
  const double sy = wl_fixed_to_double(y);
  int surf_x = 0;
  int surf_y = 0;

  (void)client;
  if (protocols == NULL) {
    return;
  }
  struct leme_server *server = protocols->server;
  if (server->cursor == NULL || server->seat == NULL ||
      server->seat->drag != NULL || wlr_seat_pointer_has_grab(server->seat) ||
      leme_input_pointer_grab_active(server) ||
      leme_input_protocols_pointer_locked(server)) {
    return;
  }
  struct wlr_seat_client *seat_client =
      wlr_seat_client_from_pointer_resource(pointer_resource);
  struct wlr_surface *surface = wlr_surface_from_resource(surface_resource);
  if (seat_client == NULL || seat_client->seat != server->seat ||
      seat_client != server->seat->pointer_state.focused_client ||
      surface == NULL ||
      surface != server->seat->pointer_state.focused_surface ||
      !leme_session_surface_allowed(server, surface) ||
      !wlr_seat_client_validate_event_serial(seat_client, serial)) {
    return;
  }
  if (!isfinite(sx) || !isfinite(sy) ||
      !wlr_surface_point_accepts_input(surface, sx, sy)) {
    return;
  }
  if (protocols->active_constraint != NULL &&
      !pixman_region32_contains_point(
          leme_input_protocols_constraint_region(protocols->active_constraint),
          (int)floor(sx), (int)floor(sy), NULL)) {
    return;
  }
  if (!leme_render_surface_coords(server, surface, &surf_x, &surf_y)) {
    return;
  }
  if (!wlr_cursor_warp(server->cursor, NULL, (double)surf_x + sx,
                       (double)surf_y + sy)) {
    return;
  }
  leme_input_pointer_notify_warp(server, leme_input_protocols_now_msec());
}

static const struct wp_pointer_warp_v1_interface
    leme_input_protocols_warp_impl = {
        .destroy = leme_input_protocols_warp_destroy,
        .warp_pointer = leme_input_protocols_warp_pointer,
};

static void leme_input_protocols_bind_warp(struct wl_client *client, void *data,
                                           uint32_t version, uint32_t id) {
  struct leme_input_protocols *protocols = data;
  struct wl_resource *resource = wl_resource_create(
      client, &wp_pointer_warp_v1_interface, (int)version, id);

  if (resource == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &leme_input_protocols_warp_impl,
                                 protocols, NULL);
}

bool leme_input_protocols_init(struct leme_server *server) {
  struct leme_input_protocols *protocols = calloc(1, sizeof(*protocols));

  if (protocols == NULL) {
    return false;
  }
  protocols->server = server;
  wl_list_init(&protocols->constraints);
  wl_list_init(&protocols->inhibitors);
  protocols->relative_pointer_manager =
      wlr_relative_pointer_manager_v1_create(server->display);
  protocols->pointer_constraints =
      wlr_pointer_constraints_v1_create(server->display);
  protocols->shortcuts_inhibit =
      wlr_keyboard_shortcuts_inhibit_v1_create(server->display);
  protocols->pointer_warp =
      wl_global_create(server->display, &wp_pointer_warp_v1_interface, 1,
                       protocols, leme_input_protocols_bind_warp);
  if (protocols->relative_pointer_manager == NULL ||
      protocols->pointer_constraints == NULL ||
      protocols->shortcuts_inhibit == NULL || protocols->pointer_warp == NULL) {
    wlr_log(WLR_ERROR, "%s", "leme: failed to create gaming input protocols");
    if (protocols->pointer_warp != NULL) {
      wl_global_destroy(protocols->pointer_warp);
    }
    free(protocols);
    return false;
  }
  protocols->new_constraint.notify = leme_input_protocols_handle_new_constraint;
  wl_signal_add(&protocols->pointer_constraints->events.new_constraint,
                &protocols->new_constraint);
  protocols->new_inhibitor.notify = leme_input_protocols_handle_new_inhibitor;
  wl_signal_add(&protocols->shortcuts_inhibit->events.new_inhibitor,
                &protocols->new_inhibitor);
  server->input_protocols = protocols;
  return true;
}

void leme_input_protocols_finish(struct leme_server *server) {
  struct leme_input_protocols *protocols = server->input_protocols;
  struct leme_pointer_constraint *constraint;
  struct leme_pointer_constraint *constraint_temporary;
  struct leme_shortcuts_inhibitor *inhibitor;
  struct leme_shortcuts_inhibitor *inhibitor_temporary;

  if (protocols == NULL) {
    return;
  }
  protocols->active_constraint = NULL;
  wl_list_for_each_safe(constraint, constraint_temporary,
                        &protocols->constraints, link) {
    wl_list_remove(&constraint->set_region.link);
    wl_list_remove(&constraint->destroy.link);
    wl_list_remove(&constraint->link);
    free(constraint);
  }
  if (protocols->active_inhibitor != NULL) {
    wlr_keyboard_shortcuts_inhibitor_v1_deactivate(
        protocols->active_inhibitor->inhibitor);
    protocols->active_inhibitor = NULL;
  }
  wl_list_for_each_safe(inhibitor, inhibitor_temporary, &protocols->inhibitors,
                        link) {
    wl_list_remove(&inhibitor->destroy.link);
    wl_list_remove(&inhibitor->link);
    free(inhibitor);
  }
  if (protocols->new_constraint.link.next != NULL) {
    wl_list_remove(&protocols->new_constraint.link);
  }
  if (protocols->new_inhibitor.link.next != NULL) {
    wl_list_remove(&protocols->new_inhibitor.link);
  }
  if (protocols->pointer_warp != NULL) {
    wl_global_destroy(protocols->pointer_warp);
  }
  free(protocols);
  server->input_protocols = NULL;
}

void leme_input_protocols_send_relative(struct leme_server *server,
                                        uint32_t time_msec, double dx,
                                        double dy, double unaccel_dx,
                                        double unaccel_dy) {
  if (server->input_protocols == NULL) {
    return;
  }
  wlr_relative_pointer_manager_v1_send_relative_motion(
      server->input_protocols->relative_pointer_manager, server->seat,
      (uint64_t)time_msec * 1000, dx, dy, unaccel_dx, unaccel_dy);
}

bool leme_input_protocols_pointer_locked(const struct leme_server *server) {
  const struct leme_input_protocols *protocols = server->input_protocols;

  return protocols != NULL && protocols->active_constraint != NULL &&
         protocols->active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED;
}

bool leme_input_protocols_constraint_active(const struct leme_server *server) {
  return server->input_protocols != NULL &&
         server->input_protocols->active_constraint != NULL;
}

bool leme_input_protocols_constrain_motion(struct leme_server *server,
                                           double *dx, double *dy) {
  struct leme_input_protocols *protocols = server->input_protocols;
  struct wlr_pointer_constraint_v1 *constraint;
  struct leme_render_hit hit;
  double confined_x;
  double confined_y;

  if (protocols == NULL || protocols->active_constraint == NULL) {
    return false;
  }
  if (leme_input_pointer_grab_active(server)) {
    leme_input_protocols_deactivate_constraint(protocols);
    return false;
  }
  constraint = protocols->active_constraint;
  if (server->seat->drag != NULL ||
      !leme_input_protocols_constraint_hit(protocols, constraint, &hit)) {
    leme_input_protocols_deactivate_constraint(protocols);
    return false;
  }
  if (constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
    return true;
  }
  if (!wlr_region_confine(leme_input_protocols_constraint_region(constraint),
                          hit.surface_x, hit.surface_y, hit.surface_x + *dx,
                          hit.surface_y + *dy, &confined_x, &confined_y)) {
    leme_input_protocols_deactivate_constraint(protocols);
    return false;
  }
  *dx = confined_x - hit.surface_x;
  *dy = confined_y - hit.surface_y;
  return false;
}

void leme_input_protocols_cancel_constraint(struct leme_server *server) {
  if (server->input_protocols != NULL) {
    leme_input_protocols_deactivate_constraint(server->input_protocols);
  }
}
