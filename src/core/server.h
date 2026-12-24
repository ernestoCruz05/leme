#ifndef LEME_SERVER_H
#define LEME_SERVER_H

#include "core/leme.h"
#include "config/config.h"
#include "desktop/owner.h"
#include "shell/scratchpad.h"
#include "shell/sticky.h"
#include "input/swipe_tracker.h"
#include "input/gesture_axis.h"
#include "input/gesture_accel.h"
#include "workspace/tag.h"

#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>

struct leme_capture;
struct leme_ipc;
struct leme_render_shaders;
struct leme_data;
struct leme_decoration_protocol;
struct leme_desktop;
struct leme_desk;
struct leme_desk_strip;
struct leme_desk_icons;
struct leme_desk_drag;
struct leme_gpu;
struct leme_xwayland;
struct leme_input_protocols;
struct leme_layer_surface;
struct leme_output;
struct leme_pointer_grab;
struct leme_public_model;
struct leme_session;
struct leme_tearing;
struct leme_view;
struct leme_tags;
struct leme_config_store;
struct wlr_input_device;
struct wlr_pointer_gestures_v1;
struct wlr_virtual_keyboard_manager_v1;
struct leme_ime;
struct leme_rotation;
struct leme_touch_state;
struct wlr_virtual_pointer_manager_v1;

struct leme_workspace_gesture_state {
  enum leme_workspace_gesture_mode mode;
  bool active;
  bool engaged;
  bool natural_scroll;
  double dx_accum;         /* recognition only */
  double dy_accum;         /* recognition only */
  double displacement;     /* raw engaged travel, in tags */
  double initial_position; /* unwrapped visual baseline */
  double center_position;  /* integer focused-tag coordinate */
  uint16_t initial_tag_id;
  uint16_t ring[LEME_TAGS_RING_MAX];
  size_t ring_count;
  struct leme_swipe_tracker tracker;
  struct leme_gesture_accel accel;
  /* borrowed; cleared by device-destroy cleanup */
  struct wlr_input_device *device;
  struct leme_output *output; /* borrowed; cleared before output destruction */
};

enum leme_gesture_route {
  LEME_GESTURE_ROUTE_IDLE,
  LEME_GESTURE_ROUTE_PENDING,
  LEME_GESTURE_ROUTE_FORWARD,
  LEME_GESTURE_ROUTE_WORKSPACE,
  LEME_GESTURE_ROUTE_BINDING,
  LEME_GESTURE_ROUTE_SCRUB,
  LEME_GESTURE_ROUTE_GRAB,
  LEME_GESTURE_ROUTE_ZOOM,
};

struct leme_gesture_state {
  enum leme_gesture_route route;
  enum leme_binding_trigger kind;
  uint32_t fingers;
  uint32_t modifiers;
  uint32_t begin_msec;
  enum leme_binding_source source;
  bool workspace;
  bool bindings;
  bool stepping;
  bool select;
  double dx;
  double dy;
  double scale;
  double rotation;
  double progress;
  enum leme_gesture_axis axis;
  enum leme_gesture_direction direction;
  struct leme_swipe_tracker tracker;
  const struct leme_binding *binding;
  struct wlr_input_device *device;
  struct leme_output *zoom_output;
  double zoom_start;
  double zoom_content_x;
  double zoom_content_y;
  bool zoom_overview;
  uint32_t button;
  uint32_t held;
};

struct leme_mouse_bind_state {
  uint32_t first;
  uint32_t second;
  uint32_t modifiers;
  uint32_t swallow;
  bool drags;
  bool dragging;
  bool used;
  double dx;
  double dy;
};
struct wlr_alpha_modifier_v1;
struct wlr_color_manager_v1;
struct wlr_compositor;
struct wlr_content_type_manager_v1;
struct wlr_cursor;
struct wlr_fractional_scale_manager_v1;
struct wlr_layer_shell_v1;
struct wlr_linux_dmabuf_v1;
struct wlr_linux_drm_syncobj_manager_v1;
struct wlr_output_manager_v1;
struct wlr_gamma_control_manager_v1;
struct wlr_security_context_manager_v1;
struct wlr_output_power_manager_v1;
struct wlr_presentation;
struct wlr_single_pixel_buffer_manager_v1;
struct wlr_viewporter;
struct wlr_xdg_wm_dialog_v1;
struct wlr_xdg_output_manager_v1;
struct wlr_ext_workspace_manager_v1;
struct wlr_ext_foreign_toplevel_list_v1;
struct wlr_foreign_toplevel_manager_v1;

struct leme_view_refresh {
  size_t depth;
  bool reconciled;
  bool desktop_synced;
};

struct leme_server {
  struct wl_display *display;
  struct wlr_backend *backend;
  struct wlr_backend *headless_backend;
  struct wlr_session *session;
  struct leme_gpu *gpu;
  struct wlr_renderer *renderer;
  struct leme_render_shaders *shaders;
  uint32_t render_timing_seconds;
  bool arrange_instant;
  struct leme_view_refresh view_refresh;
  uint64_t minimize_order;
  struct wlr_allocator *allocator;
  struct wlr_compositor *compositor;
  struct wlr_linux_dmabuf_v1 *linux_dmabuf;
  struct wlr_linux_drm_syncobj_manager_v1 *linux_drm_syncobj;
  struct wlr_presentation *presentation;
  struct wlr_single_pixel_buffer_manager_v1 *single_pixel_buffer_manager;
  struct wlr_alpha_modifier_v1 *alpha_modifier;
  struct wlr_content_type_manager_v1 *content_type_manager;
  struct wlr_color_manager_v1 *color_manager;
  struct wlr_scene *scene;
  struct wlr_scene_output_layout *scene_output_layout;
  struct wlr_scene_tree *scene_background;
  struct wlr_scene_tree *scene_desktop;
  struct wlr_scene_tree *scene_bottom;
  struct wlr_scene_tree *scene_tiled;
  struct wlr_scene_tree *scene_floating;
  struct wlr_scene_tree *scene_minimized;
  struct wlr_scene_tree *scene_durable;
  struct wlr_scene_tree *scene_mini;
  struct wlr_scene_tree *scene_overview;
  struct wlr_scene_tree *scene_top;
  struct wlr_scene_tree *scene_fullscreen;
  struct wlr_scene_tree *scene_unmanaged;
  struct wlr_scene_tree *scene_overlay;
  struct wlr_scene_tree *scene_drag;
  struct wlr_scene_tree *scene_lock;
  struct leme_animation_manager animations;
  struct wlr_output_layout *output_layout;
  struct wl_listener render_output_layout_change;
  struct wl_listener session_active;
  struct wlr_seat *seat;
  struct wlr_xdg_shell *xdg_shell;
  struct wlr_xdg_wm_dialog_v1 *xdg_dialog_manager;
  struct wlr_layer_shell_v1 *layer_shell;
  struct wlr_viewporter *viewporter;
  struct wlr_fractional_scale_manager_v1 *fractional_scale_manager;
  struct wlr_output_manager_v1 *output_manager;
  struct wlr_output_power_manager_v1 *output_power_manager;
  struct wlr_gamma_control_manager_v1 *gamma_control_manager;
  struct wlr_security_context_manager_v1 *security_context_manager;
  struct wlr_xdg_output_manager_v1 *xdg_output_manager;
  struct wlr_ext_workspace_manager_v1 *workspace_manager;
  struct wlr_ext_foreign_toplevel_list_v1 *foreign_toplevel_list;
  struct wlr_foreign_toplevel_manager_v1 *foreign_toplevel_manager;
  struct wl_event_source *publication_idle;
  struct wl_event_source *pointer_rebase_idle;
  struct wl_event_source *binding_repeat_timer;
  struct wl_event_source *staging_idle;
  struct wl_event_source *renderer_recovery;
  struct wl_listener renderer_lost;
  bool renderer_recovering;
  struct wl_event_source *cursor_hide_timer;
  bool cursor_hidden;
  bool cursor_touch;
  const struct leme_binding *binding_repeat;
  int binding_repeat_interval;
  struct wl_list workspace_entries;
  struct wl_listener workspace_commit;
  bool publication_dirty;
  struct leme_output *focused_output;
  struct wl_list outputs;
  struct wl_list output_homes;
  struct leme_capture *capture;
  struct leme_ipc *ipc;
  struct leme_public_model *public_model;
  uint64_t public_config_generation;
  struct wl_event_source *public_warm_idle;
  struct leme_data *data;
  struct leme_decoration_protocol *decoration_protocol;
  struct leme_desktop *desktop;
  struct leme_desk *desk;
  struct leme_desk_strip *desk_strip;
  struct leme_desk_icons *desk_chrome_icons;
  bool desk_decorations_ready;
  struct leme_desk_buttons *desk_buttons;
  struct leme_desk_owner_state desk_owner;
  struct leme_desk_drag *desk_drag;
  struct leme_desk_menu *desk_menu;
  struct leme_overview *overview;
  struct leme_mini *mini;
  struct leme_desk_prompt *desk_prompt;
  struct leme_xwayland *xwayland;
  struct leme_input_protocols *input_protocols;
  struct leme_pointer_grab *pointer_grab;
  struct leme_session *session_protocols;
  struct leme_tearing *tearing;
  struct leme_view *focused_view;
  struct leme_view *hovered_view;
  struct leme_scratchpad_manager scratchpads;
  struct leme_sticky_manager sticky;
  struct leme_layer_surface *focused_layer;
  struct wl_list views;
  struct wl_list focus_history;
  struct wl_list layer_surfaces;
  struct wl_list keyboards;
  struct wl_list pointers;
  struct wl_list switches;
  struct wl_event_source *switch_sync;
  struct wlr_surface *pass_surface;
  struct wl_listener pass_surface_destroy;
  const struct wlr_keyboard *pass_keyboards[8];
  uint32_t pass_keycodes[8];
  size_t pass_count;
  struct wlr_cursor *cursor;
  struct leme_mode *modes;
  size_t mode_count;
  struct leme_mode *active_mode;
  xkb_layout_index_t keyboard_layout;
  struct wlr_virtual_keyboard_manager_v1 *virtual_keyboard_manager;
  struct leme_ime *ime;
  struct leme_touch_state *touch;
  struct leme_rotation *rotation;
  struct wlr_virtual_pointer_manager_v1 *virtual_pointer_manager;
  struct wl_listener new_input;
  struct wl_listener new_virtual_keyboard;
  struct wl_listener new_virtual_pointer;
  struct wl_listener cursor_motion;
  struct wl_listener cursor_motion_absolute;
  struct wl_listener cursor_button;
  struct wl_listener cursor_axis;
  struct wl_listener cursor_frame;
  struct wl_listener request_set_cursor;
  struct wl_listener cursor_swipe_begin;
  struct wl_listener cursor_swipe_update;
  struct wl_listener cursor_swipe_end;
  struct wl_listener cursor_pinch_begin;
  struct wl_listener cursor_pinch_update;
  struct wl_listener cursor_pinch_end;
  struct wl_listener cursor_hold_begin;
  struct wl_listener cursor_hold_end;
  struct leme_workspace_gesture_state gesture;
  struct leme_gesture_state gesture_route;
  struct leme_mouse_bind_state mouse_bind;
  double scroll_travel[2];
  bool scroll_bound[2];
  uint32_t typed_msec;
  struct wlr_pointer_gestures_v1 *pointer_gestures;
  struct wl_listener new_output;
  struct wl_listener output_manager_apply;
  struct wl_listener output_manager_test;
  struct wl_listener output_power_set_mode;
  struct wl_listener gamma_set;
  struct wl_listener new_xdg_toplevel;
  struct wl_listener new_layer_surface;
  struct wl_event_source *signal_sources[3];
  const char *socket;
  bool started;
  bool session_target;
  struct leme_config *config;
  struct leme_config *startup_config;
  struct leme_config_store *config_store;
};

bool leme_server_init(struct leme_server *server);
int leme_server_run(struct leme_server *server);
void leme_server_finish(struct leme_server *server);
void leme_server_report_diagnostics(const struct leme_server *server);

#endif
