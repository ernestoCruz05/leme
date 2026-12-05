#ifndef LEME_ROTATION_H
#define LEME_ROTATION_H

#include "output/orientation.h"

#include <stdbool.h>
#include <stdint.h>

struct leme_server;

struct leme_rotation_output {
  enum leme_output_transform chosen;
  enum leme_output_transform wanted;
  uint32_t since;
  bool set;
  bool pending;
};

void leme_rotation_init(struct leme_server *server);
void leme_rotation_finish(struct leme_server *server);
void leme_rotation_refresh(struct leme_server *server);
void leme_rotation_reload(struct leme_server *server);
void leme_rotation_manual(struct leme_server *server);
bool leme_rotation_locked(const struct leme_server *server);
void leme_rotation_set_locked(struct leme_server *server, bool locked);

#endif
