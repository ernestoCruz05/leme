#ifndef LEME_SPECIAL_H
#define LEME_SPECIAL_H

#include <stdbool.h>
#include <stdint.h>

struct leme_config;
struct leme_output;
struct leme_server;
struct leme_special;
struct leme_view;
struct wlr_scene_tree;

struct leme_special *leme_special_create(struct leme_output *output);
void leme_special_destroy(struct leme_special *special);
void leme_special_sync(struct leme_output *output);
struct wlr_scene_tree *leme_special_parent(const struct leme_view *view,
                                           bool floating);
bool leme_special_sources(const struct leme_output *output,
                          struct wlr_scene_tree **tiled,
                          struct wlr_scene_tree **floating);
bool leme_special_hides(const struct leme_view *view);
bool leme_special_contains(const struct leme_output *output, double x,
                           double y);
struct leme_output *leme_special_home(const struct leme_server *server,
                                      uint16_t id);
bool leme_special_send(struct leme_view *view, uint16_t id);
void leme_special_reconcile_config(struct leme_server *server,
                                   const struct leme_config *previous,
                                   const struct leme_config *next);
bool leme_special_toggle(struct leme_output *output, uint16_t id);
void leme_special_set(struct leme_output *output, uint16_t id);
void leme_special_dismiss(struct leme_output *output);
bool leme_special_shown(const struct leme_output *output);
uint16_t leme_special_shown_id(const struct leme_output *output);
bool leme_special_scrub_begin(struct leme_output *output, uint16_t id);
void leme_special_scrub_update(struct leme_output *output, double progress);
void leme_special_scrub_end(struct leme_output *output, bool commit,
                            double velocity);

#endif
