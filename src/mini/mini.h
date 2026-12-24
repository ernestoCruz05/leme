#ifndef LEME_MINI_H
#define LEME_MINI_H

#include "config/config.h"

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

struct leme_decoration_window;
struct leme_output;
struct leme_render_hit;
struct leme_server;
struct leme_view;
struct wlr_pointer_button_event;
struct wlr_scene_rect;
struct wlr_scene_tree;
struct wlr_surface;

struct leme_mini {
  struct leme_server *server;
  struct leme_view *view;
  struct leme_output *output;
  enum leme_mini_corner corner;
  struct wlr_scene_tree *tree;
  struct wlr_scene_tree *content;
  struct wlr_scene_rect *border[4];
  struct wl_list copies;
  struct wl_event_source *timer;
  struct leme_decoration_window *decoration_window;
  int64_t drawn_ms;
  bool armed;
  bool shown;
  struct leme_box frame;
  struct leme_box picture;
  struct leme_gaps insets;
  double scale;
  int radius;
  bool placed;
  bool clickable;
  bool dragging;
  double press_x;
  double press_y;
  int grab_x;
  int grab_y;
};

bool leme_mini_toggle(struct leme_server *server, struct leme_view *view);
void leme_mini_close(struct leme_server *server);
void leme_mini_sync(struct leme_server *server);
bool leme_mini_shows(const struct leme_view *view);
bool leme_mini_handle_button(struct leme_server *server,
                             const struct leme_render_hit *hit,
                             const struct wlr_pointer_button_event *event);
bool leme_mini_start_drag(struct leme_mini *mini, struct wlr_surface *origin,
                          uint32_t serial);
void leme_mini_handle_view_commit(struct leme_view *view);
void leme_mini_handle_view_destroy(struct leme_view *view);
void leme_mini_handle_output_destroy(struct leme_output *output);

#endif
