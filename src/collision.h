#ifndef IR_COLLISION_H
#define IR_COLLISION_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"
#include "player.h"

/* True when a circle at (x,y) is clear of all solid obstacles on floor_id. */
bool collision_circle_clear(const IrMap* map, uint8_t floor_id,
                            float x, float y, float radius, float margin);

/*
  Resolve a circle at *x,*y against solid walls/railings, shutters and Red
  doors on floor_id using four iterative solver passes. If vx/vy are non-null,
  only the inward normal velocity component is removed (tangential preserved).
*/
bool collision_resolve_circle(const IrMap* map, uint8_t floor_id,
                              float* x, float* y, float radius,
                              float* vx, float* vy);

/*
  Integrate one fixed step for the player with swept sub-stepping
  (sub-step displacement <= 0.25 * radius), iterative collision resolution,
  stair/portal transition checks, cooldown and portal-zone hysteresis.
  *out_floor_changed (optional) is set true when a floor transition occurred.
*/
void collision_move_player(const IrMap* map, IrPlayer* player, float dt,
                           bool* out_floor_changed);

#endif
