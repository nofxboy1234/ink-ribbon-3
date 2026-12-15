#ifndef IR_PLAYER_H
#define IR_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"

/*
  Player radius: 5.7 world units. The narrowest editable Care Center doorway in
  data/care_center.irmap is ~14.71 world units wide, so this is ~38.7% of the
  narrowest doorway and ~35.6% of a standard 16-unit doorway.
*/
#define IR_PLAYER_RADIUS 5.7f

typedef struct IrPlayer {
  float x;
  float y;
  uint8_t floor_id;
  float heading;      /* radians */
  float vx;
  float vy;
  float radius;
  float transition_cooldown;
  int last_portal_id;
  bool portal_latch;  /* hysteresis: must leave portal zones before re-trigger */
  float last_exit_x;
  float last_exit_y;
} IrPlayer;

void player_init(IrPlayer* player, const IrMap* map);
void player_update(IrPlayer* player, const IrMap* map,
                   float input_x, float input_y, float dt,
                   bool* out_floor_changed);

#endif
