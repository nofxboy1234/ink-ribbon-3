#include <math.h>
#include <stddef.h>

#include "collision.h"
#include "math2d.h"
#include "player.h"

#define PLAYER_MAX_SPEED 165.0f
#define PLAYER_ACCEL 1500.0f
#define PLAYER_REVERSE_ACCEL_MULT 1.8f
#define PLAYER_DAMPING 16.0f
#define PLAYER_STOP_SPEED 1.2f
#define PLAYER_TURN_RATE 9.0f
#define PLAYER_TURN_RESPONSE 12.0f

static float wrap_angle(float a) {
  a = fmodf(a + IR_PI, 2.0f * IR_PI);
  if (a < 0.0f) {
    a += 2.0f * IR_PI;
  }
  return a - IR_PI;
}

void player_init(IrPlayer* player, const IrMap* map) {
  if (player == NULL) {
    return;
  }
  player->x = 0.0f;
  player->y = 0.0f;
  player->floor_id = 0;
  player->heading = 0.0f;
  player->vx = 0.0f;
  player->vy = 0.0f;
  player->radius = IR_PLAYER_RADIUS;
  player->transition_cooldown = 0.0f;
  player->last_portal_id = -1;
  player->portal_latch = false;
  player->last_exit_x = 0.0f;
  player->last_exit_y = 0.0f;
  if (map != NULL) {
    player->x = map->player_spawn_x;
    player->y = map->player_spawn_y;
    player->floor_id = (uint8_t)(map->player_spawn_floor < map->floor_count
                                    ? map->player_spawn_floor
                                    : 0u);
    player->last_exit_x = player->x;
    player->last_exit_y = player->y;
  }
}

void player_update(IrPlayer* player, const IrMap* map,
                   float input_x, float input_y, float dt,
                   bool* out_floor_changed) {
  if (out_floor_changed != NULL) {
    *out_floor_changed = false;
  }
  if (player == NULL || map == NULL || !(dt > 0.0f)) {
    return;
  }
  float ix = input_x;
  float iy = input_y;
  const float input_len = sqrtf(ix * ix + iy * iy);
  if (input_len > 1.0f) {
    ix /= input_len;
    iy /= input_len;
  }
  const bool has_input = input_len > 1e-4f;

  if (has_input) {
    const float target_vx = ix * PLAYER_MAX_SPEED;
    const float target_vy = iy * PLAYER_MAX_SPEED;
    float dvx = target_vx - player->vx;
    float dvy = target_vy - player->vy;
    const float dv_len = sqrtf(dvx * dvx + dvy * dvy);
    const float cur_dot = player->vx * target_vx + player->vy * target_vy;
    float accel = PLAYER_ACCEL * dt;
    if (cur_dot < 0.0f) {
      accel *= PLAYER_REVERSE_ACCEL_MULT;
    }
    if (dv_len <= accel) {
      player->vx = target_vx;
      player->vy = target_vy;
    } else if (dv_len > 1e-6f) {
      player->vx += dvx / dv_len * accel;
      player->vy += dvy / dv_len * accel;
    }
  } else {
    const float factor = expf(-PLAYER_DAMPING * dt);
    player->vx *= factor;
    player->vy *= factor;
    if (sqrtf(player->vx * player->vx + player->vy * player->vy) < PLAYER_STOP_SPEED) {
      player->vx = 0.0f;
      player->vy = 0.0f;
    }
  }

  const float speed = sqrtf(player->vx * player->vx + player->vy * player->vy);
  if (speed > PLAYER_MAX_SPEED) {
    player->vx = player->vx / speed * PLAYER_MAX_SPEED;
    player->vy = player->vy / speed * PLAYER_MAX_SPEED;
  }

  const float move_speed = sqrtf(player->vx * player->vx + player->vy * player->vy);
  if (move_speed > 2.0f) {
    const float target_heading = atan2f(player->vy, player->vx);
    const float diff = wrap_angle(target_heading - player->heading);
    const float response = 1.0f - expf(-PLAYER_TURN_RESPONSE * dt);
    const float max_turn = PLAYER_TURN_RATE * dt;
    float turn = diff * response;
    if (turn > max_turn) {
      turn = max_turn;
    } else if (turn < -max_turn) {
      turn = -max_turn;
    }
    player->heading = wrap_angle(player->heading + turn);
  }

  collision_move_player(map, player, dt, out_floor_changed);
}
