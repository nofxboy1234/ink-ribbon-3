#ifndef IR_PLAYER_H
#define IR_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"
#include "nav.h"

/*
  Player radius: 4.0 world units (diameter 8.0 = half of a standard 16-unit
  doorway, matching the visual arrow half-width at maximum zoom).
*/
#define IR_PLAYER_RADIUS 4.0f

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

  /* Milestone 6 pure-pursuit autonomous navigation state. */
  bool auto_nav;
  bool auto_paused;
  int32_t auto_leg;
  int32_t auto_sample;
  float auto_speed;
  float lookahead_x;
  float lookahead_y;
  bool lookahead_valid;
  int32_t auto_last_waypoint;
  float auto_stall_time;
} IrPlayer;

void player_init(IrPlayer* player, const IrMap* map);
void player_update(IrPlayer* player, const IrMap* map,
                   float input_x, float input_y, float dt,
                   bool* out_floor_changed);

void player_auto_start(IrPlayer* player, const IrRoute* route);
void player_auto_cancel(IrPlayer* player);
void player_auto_toggle_pause(IrPlayer* player);
void player_update_auto(IrPlayer* player, const IrMap* map,
                        const IrRoute* route, float dt,
                        bool* out_floor_changed, bool* out_finished);

#endif
