#ifndef IR_COLLISION_H
#define IR_COLLISION_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"
#include "player.h"

/* True when a circle at (x,y) is clear of all solid obstacles on floor_id. */
bool collision_circle_clear(const IrMap* map, uint8_t floor_id,
                            float x, float y, float radius, float margin);

/* True when the line segment (x0,y0)->(x1,y1) does not cross any solid wall,
   railing, shutter, or Red door on floor_id. */
bool collision_segment_clear(const IrMap* map, uint8_t floor_id,
                             float x0, float y0, float x1, float y1);

/*
  Resolve a circle at *x,*y against solid walls/railings, shutters and Red
  doors on floor_id using four iterative solver passes. If vx/vy are non-null,
  only the inward normal velocity component is removed (tangential preserved).
*/
bool collision_resolve_circle(const IrMap* map, uint8_t floor_id,
                              float* x, float* y, float radius,
                              float* vx, float* vy);

/* Build the static spatial index for a loaded map (geometry is immutable;
   door colors are still checked dynamically). Optional acceleration. */
void collision_prepare_map(const IrMap* map);

/*
  Integrate one fixed step for the player with swept sub-stepping
  (sub-step displacement <= 0.25 * radius), iterative collision resolution,
  stair/portal transition checks, cooldown and portal-zone hysteresis.
  *out_floor_changed (optional) is set true when a floor transition occurred.
*/
void collision_move_player(const IrMap* map, IrPlayer* player, float dt,
                           bool* out_floor_changed);

/* Same as collision_move_player, but restricts floor transitions when >= 0
   (-1 allows any transition, -2 disables that transition category). */
void collision_move_player_ex(const IrMap* map, IrPlayer* player, float dt,
                              int32_t allowed_stair_id,
                              int32_t allowed_portal_id,
                              bool* out_floor_changed);

/*
  Compute the collision-safe landing point on target_floor for a stair or
  portal transition from old_floor. Exposed so the route planner uses the same
  landing position the collision transition will actually produce.
*/
void collision_find_landing(const IrMap* map, uint8_t target_floor,
                            uint8_t old_floor, float exit_x, float exit_y,
                            float dir_x, float dir_y, float radius,
                            bool avoid_reverse_stairs,
                            float* out_x, float* out_y);

#endif
