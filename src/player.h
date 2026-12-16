#ifndef IR_PLAYER_H
#define IR_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"
#include "nav.h"

/*
  Player radius: 4.0 world units (diameter 8.0 = half of a standard 16-unit
  doorway). Walk & Run speeds measured directly from reference/in-game-map.mp4
  (Grace crossing 149.93 world units between Central Hall West & East doors):
    Walk: 19.5 world units/sec (~1.90 m/s, ~7.9s)
    Run:  31.3 world units/sec (~3.05 m/s, ~4.85s)
*/
#define IR_PLAYER_RADIUS 4.0f
#define IR_PLAYER_WALK_SPEED 19.5f
#define IR_PLAYER_RUN_SPEED 31.3f

typedef struct IrPlayer {
  float x;
  float y;
  uint8_t floor_id;
  float heading;      /* radians */
  float vx;
  float vy;
  float radius;
  bool running;       /* walk by default; run latch resets when input stops */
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
void player_latch_run(IrPlayer* player);
void player_update(IrPlayer* player, const IrMap* map,
                   float input_x, float input_y, float dt,
                   bool* out_floor_changed);
void player_update_ex(IrPlayer* player, const IrMap* map,
                      float input_x, float input_y, float dt,
                      bool aiming, float aim_target_x, float aim_target_y,
                      bool* out_floor_changed);

void player_auto_start(IrPlayer* player, const IrRoute* route);
void player_auto_cancel(IrPlayer* player);
void player_auto_toggle_pause(IrPlayer* player);
void player_update_auto(IrPlayer* player, const IrMap* map,
                        const IrRoute* route, float dt,
                        bool* out_floor_changed, bool* out_finished);

#endif
