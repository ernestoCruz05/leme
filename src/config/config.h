#ifndef LEME_CONFIG_H
#define LEME_CONFIG_H

#include "config/diagnostics.h"
#include "config/expand.h"
#include "config/shader.h"
#include "config/source_table.h"
#include "core/leme.h"
#include "input/input.h"
#include "output/orientation.h"
#include "output/placement.h"
#include "render/animation.h"
#include "workspace/tag.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct leme_environment {
  char *name;
  char *value;
};

struct leme_startup {
  char **argv;
};

struct leme_scratchpad_config {
  char *name;
  char *identity;
  char **spawn;
  double width;
  double height;
  int spawn_timeout_ms;
  int line;
};

struct leme_keyboard_layout {
  char *name;
  char *variant;
};

#define LEME_ROTATE_DELAY_DEFAULT 500
#define LEME_ROTATE_DELAY_MAX 5000
#define LEME_ROTATE_ALLOW_ALL 0xfu
#define LEME_SDR_BRIGHTNESS_DEFAULT 203
#define LEME_SDR_BRIGHTNESS_MIN 80
#define LEME_SDR_BRIGHTNESS_MAX 1000

enum leme_adaptive_sync {
  LEME_ADAPTIVE_SYNC_OFF,
  LEME_ADAPTIVE_SYNC_ON,
  LEME_ADAPTIVE_SYNC_FULLSCREEN,
};

struct leme_output_config {
  char *name;
  int width;
  int height;
  int refresh_mhz;
  float scale;
  enum leme_output_transform transform;
  int x;
  int y;
  char *relative_to;
  enum leme_output_relation relation;
  bool configured;
  bool disabled;
  enum leme_adaptive_sync adaptive_sync;
  bool has_mode;
  bool has_refresh;
  bool has_position;
  bool auto_rotate;
  uint32_t rotate_delay;
  enum leme_rotate_mount rotate_mount;
  uint32_t rotate_allow;
  bool hdr;
  uint32_t sdr_brightness;
  char *shader;
};

enum leme_secondary_gpu {
  LEME_SECONDARY_GPU_ON_DEMAND,
  LEME_SECONDARY_GPU_ALWAYS,
};

struct leme_output_policy {
  bool cross_output_focus;
  bool cross_output_move;
  bool cross_output_drag;
  bool warp_cursor;
  enum leme_secondary_gpu secondary_gpu;
};

#define LEME_CURSOR_SIZE_DEFAULT 24
#define LEME_CURSOR_SIZE_MAX 512
#define LEME_KEYBOARD_REPEAT_RATE_DEFAULT 25
#define LEME_KEYBOARD_REPEAT_RATE_MAX 1000
#define LEME_KEYBOARD_REPEAT_DELAY_DEFAULT 600
#define LEME_KEYBOARD_REPEAT_DELAY_MAX 10000
#define LEME_KEYBOARD_OPTIONS_MAX 64

struct leme_cursor_config {
  char *theme;
  int size;
  int hide_after;
  bool hide_when_typing;
};

enum leme_tag_field {
  LEME_TAG_FIELD_LAYOUT = 1 << 0,
  LEME_TAG_FIELD_DROP_MODE = 1 << 1,
  LEME_TAG_FIELD_MFACT = 1 << 2,
  LEME_TAG_FIELD_NMASTER = 1 << 3,
  LEME_TAG_FIELD_GAP = 1 << 4,
  LEME_TAG_FIELD_SPLIT_RATIO = 1 << 5,
  LEME_TAG_FIELD_INSET = 1 << 6,
  LEME_TAG_FIELD_DIM = 1 << 7,
};

struct leme_tag_settings {
  enum leme_layout_kind layout;
  enum leme_drop_mode drop_mode;
  double mfact;
  uint16_t nmaster;
  int gap;
  double split_ratio;
  bool has_gap;
  int inset;
  double dim;
};

enum leme_overview_layout {
  LEME_OVERVIEW_LAYOUT_GRID,
  LEME_OVERVIEW_LAYOUT_STRIP,
};

enum leme_overview_strip {
  LEME_OVERVIEW_STRIP_BOTTOM,
  LEME_OVERVIEW_STRIP_TOP,
};

struct leme_overview_settings {
  enum leme_overview_layout layout;
  enum leme_overview_strip strip;
};

struct leme_tag_rule {
  uint16_t *ids;
  size_t id_count;
  uint32_t fields;
  struct leme_tag_settings settings;
};

enum leme_window_rule_field {
  LEME_WINDOW_RULE_TAG = 1 << 0,
  LEME_WINDOW_RULE_FLOATING = 1 << 1,
  LEME_WINDOW_RULE_FULLSCREEN = 1 << 2,
  LEME_WINDOW_RULE_OUTPUT = 1 << 3,
  LEME_WINDOW_RULE_OPACITY = 1 << 4,
  LEME_WINDOW_RULE_SHADER = 1 << 5,
};

struct leme_window_rule {
  char **identities;
  size_t identity_count;
  char *title;
  uint32_t fields;
  uint16_t tag_id;
  char *special;
  bool floating;
  bool fullscreen;
  char *output;
  double opacity;
  char *shader;
};

enum leme_pointer_accel_profile {
  LEME_POINTER_ACCEL_ADAPTIVE,
  LEME_POINTER_ACCEL_FLAT,
};

enum leme_pointer_click_method {
  LEME_POINTER_CLICK_NONE,
  LEME_POINTER_CLICK_BUTTON_AREAS,
  LEME_POINTER_CLICK_CLICKFINGER,
};

enum leme_pointer_scroll_method {
  LEME_POINTER_SCROLL_NONE,
  LEME_POINTER_SCROLL_TWO_FINGER,
  LEME_POINTER_SCROLL_EDGE,
  LEME_POINTER_SCROLL_ON_BUTTON_DOWN,
};

enum leme_pointer_button {
  LEME_POINTER_BUTTON_LEFT,
  LEME_POINTER_BUTTON_RIGHT,
  LEME_POINTER_BUTTON_MIDDLE,
  LEME_POINTER_BUTTON_SIDE,
  LEME_POINTER_BUTTON_EXTRA,
  LEME_POINTER_BUTTON_FORWARD,
  LEME_POINTER_BUTTON_BACK,
  LEME_POINTER_BUTTON_TASK,
};

enum leme_pointer_tap_button_map {
  LEME_POINTER_TAP_MAP_LRM,
  LEME_POINTER_TAP_MAP_LMR,
};

enum leme_pointer_drag_lock {
  LEME_POINTER_DRAG_LOCK_NONE,
  LEME_POINTER_DRAG_LOCK_TIMEOUT,
  LEME_POINTER_DRAG_LOCK_STICKY,
};

enum leme_pointer_choice {
  LEME_POINTER_CHOICE_CLICK_METHOD,
  LEME_POINTER_CHOICE_SCROLL_METHOD,
  LEME_POINTER_CHOICE_SCROLL_BUTTON,
  LEME_POINTER_CHOICE_TAP_BUTTON_MAP,
  LEME_POINTER_CHOICE_DRAG_LOCK,
};

enum leme_pointer_field {
  LEME_POINTER_PROFILE = 1 << 0,
  LEME_POINTER_SPEED = 1 << 1,
  LEME_POINTER_NATURAL_SCROLL = 1 << 2,
  LEME_POINTER_LEFT_HANDED = 1 << 3,
  LEME_POINTER_TAP = 1 << 4,
  LEME_POINTER_DISABLE_WHILE_TYPING = 1 << 5,
  LEME_POINTER_CLICK_METHOD = 1 << 6,
  LEME_POINTER_SCROLL_METHOD = 1 << 7,
  LEME_POINTER_SCROLL_BUTTON = 1 << 8,
  LEME_POINTER_MIDDLE_EMULATION = 1 << 9,
  LEME_POINTER_TAP_BUTTON_MAP = 1 << 10,
  LEME_POINTER_TAP_DRAG = 1 << 11,
  LEME_POINTER_DRAG_LOCK = 1 << 12,
  LEME_POINTER_DRAG_FINGERS = 1 << 13,
  LEME_POINTER_SCROLL_FACTOR = 1 << 14,
};

#define LEME_POINTER_SCROLL_FACTOR_MAX 100.0

struct leme_pointer_settings {
  uint32_t fields;
  enum leme_pointer_accel_profile profile;
  double speed;
  bool natural_scroll;
  bool left_handed;
  bool tap;
  bool disable_while_typing;
  enum leme_pointer_click_method click_method;
  enum leme_pointer_scroll_method scroll_method;
  enum leme_pointer_button scroll_button;
  bool middle_emulation;
  enum leme_pointer_tap_button_map tap_button_map;
  bool tap_drag;
  enum leme_pointer_drag_lock drag_lock;
  uint32_t drag_fingers;
  double scroll_factor;
};

struct leme_pointer_rule {
  char *name;
  struct leme_pointer_settings settings;
};

enum leme_touch_field {
  LEME_TOUCH_ENABLED = 1 << 0,
  LEME_TOUCH_OUTPUT = 1 << 1,
};

struct leme_touch_settings {
  uint32_t fields;
  bool enabled;
  char *output;
};

struct leme_touch_rule {
  char *name;
  struct leme_touch_settings settings;
};

enum leme_activation_policy {
  LEME_ACTIVATION_FOLLOW,
  LEME_ACTIVATION_URGENT,
  LEME_ACTIVATION_IGNORE,
};

struct leme_publication_config {
  enum leme_activation_policy activation;
};

enum leme_workspace_gesture_mode {
  LEME_WORKSPACE_GESTURE_SINGLE,
  LEME_WORKSPACE_GESTURE_SCRUB,
  LEME_WORKSPACE_GESTURE_FREE,
};

struct leme_workspace_switch_gesture_settings {
  enum leme_workspace_gesture_mode mode;
  uint32_t fingers;
  double distance;
  double threshold;
  double deceleration;
  uint32_t velocity_window_ms;
  bool occupied;
  uint32_t button;
};

#define LEME_EDGE_SIZE_MIN 2.0
#define LEME_EDGE_SIZE_MAX 30.0
#define LEME_EDGE_STEP_MIN 1.0
#define LEME_EDGE_STEP_MAX 50.0

struct leme_edge_gesture_settings {
  double size;
  double step;
};

enum leme_gesture_fire {
  LEME_GESTURE_FIRE_THRESHOLD,
  LEME_GESTURE_FIRE_RELEASE,
};

#define LEME_GESTURE_BIND_DISTANCE_MIN 16.0
#define LEME_GESTURE_BIND_SCALE_MIN 0.1

struct leme_gesture_bind_settings {
  enum leme_gesture_fire fire;
  double distance;
  double scale;
  double scroll;
};

struct leme_overview_gesture_settings {
  double distance;
  double threshold;
};

struct leme_touch_gesture_settings {
  double edge;
  double start_distance;
  uint32_t finger_wait;
};

struct leme_gesture_config {
  struct leme_workspace_switch_gesture_settings workspace_switch;
  struct leme_edge_gesture_settings edges;
  struct leme_gesture_bind_settings binds;
  struct leme_overview_gesture_settings overview;
  struct leme_overview_gesture_settings special;
  struct leme_touch_gesture_settings touch;
};

enum leme_fullscreen_coverage {
  LEME_FULLSCREEN_COVERS_NONE,
  LEME_FULLSCREEN_COVERS_TOP,
  LEME_FULLSCREEN_COVERS_OVERLAY,
};

enum leme_renderer_choice {
  LEME_RENDERER_AUTO,
  LEME_RENDERER_GLES2,
  LEME_RENDERER_VULKAN,
  LEME_RENDERER_PIXMAN,
};

enum leme_banner_position {
  LEME_BANNER_TOP,
  LEME_BANNER_BOTTOM,
};

struct leme_config_errors {
  bool show;
  enum leme_banner_position position;
  int timeout;
};

enum leme_mini_corner {
  LEME_MINI_CORNER_TOP_LEFT,
  LEME_MINI_CORNER_TOP_RIGHT,
  LEME_MINI_CORNER_BOTTOM_LEFT,
  LEME_MINI_CORNER_BOTTOM_RIGHT,
  LEME_MINI_CORNER_COUNT,
};

struct leme_mini_settings {
  int size;
  enum leme_mini_corner corner;
  int margin;
  int fps;
};

enum leme_workspace_animation_style {
  LEME_WORKSPACE_ANIMATION_FULL_SLIDE,
  LEME_WORKSPACE_ANIMATION_GLIDE_FADE,
};

struct leme_workspace_animation_settings {
  bool configured;
  uint32_t duration_ms;
  enum leme_workspace_animation_style style;
  double distance;
  struct leme_animation_curve curve;
  struct leme_animation_curve opacity_curve;
  enum leme_animation_kind kind;
  struct leme_animation_spring spring;
};

#define LEME_TITLEBAR_FONT_MAX 128

enum leme_titlebar_align {
  LEME_TITLEBAR_ALIGN_LEFT,
  LEME_TITLEBAR_ALIGN_CENTER,
};

enum leme_titlebar_button {
  LEME_TITLEBAR_BUTTON_MINIMIZE,
  LEME_TITLEBAR_BUTTON_MAXIMIZE,
  LEME_TITLEBAR_BUTTON_CLOSE,
};

struct leme_desk_style;

#define LEME_DESKTOP_MENU_ENTRIES_MAX 64

enum leme_desktop_menu {
  LEME_DESKTOP_MENU_BLANK,
  LEME_DESKTOP_MENU_FILES,
  LEME_DESKTOP_MENU_COUNT,
};

struct leme_desktop_menu_entry {
  char *label;
  struct leme_command command;
  int lineno;
};

struct leme_desktop_menu_list {
  struct leme_desktop_menu_entry *entries;
  size_t count;
};

struct leme_titlebar_style {
  float background_active[4];
  float background_inactive[4];
  float text_active[4];
  float text_inactive[4];
  char font[LEME_TITLEBAR_FONT_MAX];
  enum leme_titlebar_align align;
  enum leme_titlebar_button buttons[3];
  size_t button_count;
  size_t left;
  int height;
  int button_width;
};

struct leme_config {
  size_t refcount;
  bool is_effective_shell;
  struct leme_config *baseline;
  uint16_t initial_tags;
  uint16_t max_tags;
  int gap;
  struct leme_gaps gap_outer;
  bool smart_gaps;
  bool desktop_minimized_strip;
  bool desktop_launchers;
  uint32_t desktop_container_modifier;
  int border_width;
  int corner_radius;
  int blur;
  float border_active[4];
  float border_inactive[4];
  char *border_shader;
  struct leme_desk_style *desk_style;
  struct leme_desktop_menu_list desktop_menus[LEME_DESKTOP_MENU_COUNT];
  struct leme_mini_settings mini;
  double opacity_active;
  double opacity_inactive;
  enum leme_fullscreen_coverage fullscreen_covers;
  enum leme_renderer_choice renderer;
  struct leme_animation_settings animation[LEME_ANIMATION_EVENT_COUNT];
  struct leme_workspace_animation_settings workspace_animation;
  struct leme_tag_settings tag_defaults;
  enum leme_layout_kind layout_cycle[LEME_LAYOUT_COUNT];
  size_t layout_cycle_count;
  struct leme_tag_rule *tag_rules;
  size_t tag_rule_count;
  char *special_names[LEME_SPECIAL_NAMED_MAX];
  struct leme_overview_settings overview;
  struct leme_window_rule *window_rules;
  size_t window_rule_count;
  struct leme_shader_config *shaders;
  size_t shader_count;
  struct leme_keyboard_layout *keyboard_layouts;
  size_t keyboard_layout_count;
  char **keyboard_options;
  size_t keyboard_option_count;
  int keyboard_repeat_rate;
  int keyboard_repeat_delay;
  struct leme_output_config *outputs;
  size_t output_count;
  struct leme_output_policy output_policy;
  struct leme_cursor_config cursor;
  struct leme_gesture_config gestures;
  struct leme_publication_config publication;
  struct leme_pointer_settings pointer_defaults;
  struct leme_pointer_rule *pointer_rules;
  size_t pointer_rule_count;
  bool focus_follows_mouse;
  struct leme_touch_settings touch_defaults;
  struct leme_touch_rule *touch_rules;
  size_t touch_rule_count;
  struct leme_environment *environment;
  size_t environment_count;
  struct leme_startup *startup;
  size_t startup_count;
  struct leme_scratchpad_config *scratchpads;
  size_t scratchpad_count;
  struct leme_mode *modes;
  size_t mode_count;
  struct leme_config_errors config_errors;
  struct leme_diagnostics diagnostics;
  struct leme_source_table sources;
  struct leme_trail_table trails;
  char *path;
};

struct leme_server;

struct leme_config *leme_config_defaults(void);
struct leme_config *leme_config_ref(struct leme_config *config);
struct leme_config *leme_config_load(const char *path, char **error);
int leme_config_check(const char *path, FILE *stream);
bool leme_config_validate(const struct leme_config *config, char **error);
bool leme_config_apply(struct leme_server *server, struct leme_config *next,
                       char **error);
void leme_config_destroy(struct leme_config *config);
void leme_config_tag_settings(const struct leme_config *config, uint16_t id,
                              struct leme_tag_settings *settings);
uint16_t leme_config_special_id(const struct leme_config *config,
                                const char *name);
const char *leme_config_special_name(const struct leme_config *config,
                                     uint16_t id);
void leme_config_keep_special_ids(struct leme_config *next,
                                  const struct leme_config *previous);
bool leme_config_overview_layout(const struct leme_config *config,
                                 const char *name,
                                 enum leme_overview_layout *layout);
const struct leme_scratchpad_config *
leme_config_scratchpad(const struct leme_config *config, const char *name);
bool leme_config_validate_command(const struct leme_config *config,
                                  const struct leme_command *command);
const char *leme_config_path(void);
uint32_t leme_config_swipe_fingers(const struct leme_config *config);
const char *leme_pointer_choice_name(enum leme_pointer_choice choice,
                                     unsigned value);
bool leme_pointer_choice_find(enum leme_pointer_choice choice, const char *text,
                              size_t length, unsigned *value);
void leme_config_launch_startup(struct leme_server *server);

#endif
