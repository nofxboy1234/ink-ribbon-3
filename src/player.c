#include <math.h>
#include <stddef.h>

#include "collision.h"
#include "math2d.h"
#include "player.h"

#define PLAYER_ACCEL 260.0f
#define PLAYER_REVERSE_ACCEL_MULT 1.8f
#define PLAYER_DAMPING 15.0f
#define PLAYER_STOP_SPEED 0.5f
#define PLAYER_TURN_RATE 9.0f
#define PLAYER_TURN_RESPONSE 12.0f

#define PLAYER_AUTO_MAX_SPEED IR_PLAYER_RUN_SPEED
#define PLAYER_AUTO_ACCEL 160.0f
#define PLAYER_AUTO_BRAKE 240.0f
#define PLAYER_AUTO_OMEGA_MAX 6.2f
#define PLAYER_AUTO_CURV_GAIN 28.0f
#define PLAYER_AUTO_STOP_RADIUS 2.6f
#define PLAYER_AUTO_WAYPOINT_RADIUS 3.2f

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
  player->running = false;
  player->transition_cooldown = 0.0f;
  player->last_portal_id = -1;
  player->portal_latch = false;
  player->last_exit_x = 0.0f;
  player->last_exit_y = 0.0f;
  player->auto_nav = false;
  player->auto_paused = false;
  player->auto_leg = 0;
  player->auto_sample = 0;
  player->auto_speed = 0.0f;
  player->lookahead_x = 0.0f;
  player->lookahead_y = 0.0f;
  player->lookahead_valid = false;
  player->auto_last_waypoint = -1;
  player->auto_stall_time = 0.0f;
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

void player_latch_run(IrPlayer* player) {
  if (player == NULL) {
    return;
  }
  player->running = true;
}

void player_update_ex(IrPlayer* player, const IrMap* map,
                      float input_x, float input_y, float dt,
                      bool aiming, float aim_target_x, float aim_target_y,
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

  /* Walk by default; run latch resets when input stops or while aiming. */
  if (!has_input || aiming) {
    player->running = false;
  }
  const float max_speed =
      player->running ? IR_PLAYER_RUN_SPEED : IR_PLAYER_WALK_SPEED;

  if (has_input) {
    const float target_vx = ix * max_speed;
    const float target_vy = iy * max_speed;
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
  if (speed > max_speed) {
    player->vx = player->vx / speed * max_speed;
    player->vy = player->vy / speed * max_speed;
  }

  if (aiming) {
    /* While aiming, rotate Grace toward the reticle at 2x normal turn speed. */
    const float adx = aim_target_x - player->x;
    const float ady = aim_target_y - player->y;
    if (adx * adx + ady * ady > 1.0e-4f) {
      const float target_heading = atan2f(ady, adx);
      const float diff = wrap_angle(target_heading - player->heading);
      const float response = 1.0f - expf(-(PLAYER_TURN_RESPONSE * 2.0f) * dt);
      const float max_turn = (PLAYER_TURN_RATE * 2.0f) * dt;
      float turn = diff * response;
      if (turn > max_turn) {
        turn = max_turn;
      } else if (turn < -max_turn) {
        turn = -max_turn;
      }
      player->heading = wrap_angle(player->heading + turn);
    }
  } else {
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
  }

  collision_move_player(map, player, dt, out_floor_changed);
}

void player_update(IrPlayer* player, const IrMap* map,
                   float input_x, float input_y, float dt,
                   bool* out_floor_changed) {
  player_update_ex(player, map, input_x, input_y, dt, false, 0.0f, 0.0f,
                   out_floor_changed);
}

void player_auto_start(IrPlayer* player, const IrRoute* route) {
  if (player == NULL || route == NULL || !route->reachable ||
      route->leg_count <= 0) {
    return;
  }
  player->auto_nav = true;
  player->auto_paused = false;
  player->auto_leg = 0;
  player->auto_sample = 0;
  player->auto_speed = 0.0f;
  player->lookahead_valid = false;
  player->auto_last_waypoint = -1;
  player->auto_stall_time = 0.0f;
  player->vx = 0.0f;
  player->vy = 0.0f;
}

void player_auto_cancel(IrPlayer* player) {
  if (player == NULL) {
    return;
  }
  player->auto_nav = false;
  player->auto_paused = false;
  player->auto_speed = 0.0f;
  player->lookahead_valid = false;
  player->auto_stall_time = 0.0f;
}

void player_auto_toggle_pause(IrPlayer* player) {
  if (player == NULL || !player->auto_nav) {
    return;
  }
  player->auto_paused = !player->auto_paused;
  if (player->auto_paused) {
    player->vx = 0.0f;
    player->vy = 0.0f;
    player->auto_speed = 0.0f;
  }
}

static float auto_curve_curvature(const IrRoute* route, const IrRouteLeg* leg,
                                  int32_t idx) {
  const int32_t count = (int32_t)leg->smooth_count;
  if (count < 3) {
    return 0.0f;
  }
  int32_t i0 = idx - 3;
  int32_t i1 = idx;
  int32_t i2 = idx + 3;
  if (i0 < 0) {
    i0 = 0;
  }
  if (i2 >= count) {
    i2 = count - 1;
  }
  if (i1 <= i0) {
    i1 = i0 + 1;
  }
  if (i1 >= i2) {
    i1 = i2 - 1;
  }
  if (i0 >= i1 || i1 >= i2) {
    return 0.0f;
  }
  const IrRoutePoint p0 = route->smooth[leg->smooth_offset + i0];
  const IrRoutePoint p1 = route->smooth[leg->smooth_offset + i1];
  const IrRoutePoint p2 = route->smooth[leg->smooth_offset + i2];
  const float ax = p1.x - p0.x;
  const float ay = p1.y - p0.y;
  const float bx = p2.x - p1.x;
  const float by = p2.y - p1.y;
  const float cx = p2.x - p0.x;
  const float cy = p2.y - p0.y;
  const float a = hypotf(ax, ay);
  const float b = hypotf(bx, by);
  const float c = hypotf(cx, cy);
  if (a < 1.0e-4f || b < 1.0e-4f || c < 1.0e-4f) {
    return 0.0f;
  }
  const float area2 = fabsf(ax * by - ay * bx);
  return (2.0f * area2) / (a * b * c);
}

void player_update_auto(IrPlayer* player, const IrMap* map,
                        const IrRoute* route, float dt,
                        bool* out_floor_changed, bool* out_finished) {
  if (out_floor_changed != NULL) {
    *out_floor_changed = false;
  }
  if (out_finished != NULL) {
    *out_finished = false;
  }
  if (player == NULL || map == NULL || route == NULL || !(dt > 0.0f)) {
    return;
  }
  if (!player->auto_nav) {
    return;
  }
  if (route->leg_count <= 0 || !route->reachable) {
    player_auto_cancel(player);
    return;
  }
  if (player->auto_paused) {
    player->vx = 0.0f;
    player->vy = 0.0f;
    return;
  }

  const float radius = player->radius > 0.0f ? player->radius : IR_PLAYER_RADIUS;

  /* Skip zero-length / already-completed legs and intermediate waypoints. */
  for (int guard = 0; guard < IR_ROUTE_MAX_LEGS; ++guard) {
    if (player->auto_leg < 0 || player->auto_leg >= route->leg_count) {
      player->auto_nav = false;
      player->auto_paused = false;
      player->auto_speed = 0.0f;
      player->lookahead_valid = false;
      player->vx = 0.0f;
      player->vy = 0.0f;
      return;
    }
    const IrRouteLeg* leg = &route->legs[player->auto_leg];
    if (leg->smooth_count <= 0) {
      const bool is_final = player->auto_leg == route->leg_count - 1;
      if (is_final) {
        player->auto_last_waypoint = leg->waypoint_index;
        player_auto_cancel(player);
        player->vx = 0.0f;
        player->vy = 0.0f;
        if (out_finished != NULL) {
          *out_finished = true;
        }
        return;
      }
      player->auto_leg += 1;
      player->auto_sample = 0;
      continue;
    }
    const bool is_final = player->auto_leg == route->leg_count - 1;
    if (leg->ends_at_waypoint && !is_final && leg->waypoint_index >= 0) {
      const IrRoutePoint endp =
          route->smooth[leg->smooth_offset + leg->smooth_count - 1];
      const float dx = player->x - endp.x;
      const float dy = player->y - endp.y;
      if (dx * dx + dy * dy <=
          PLAYER_AUTO_WAYPOINT_RADIUS * PLAYER_AUTO_WAYPOINT_RADIUS) {
        player->auto_last_waypoint = leg->waypoint_index;
        player->auto_leg += 1;
        player->auto_sample = 0;
        player->auto_stall_time = 0.0f;
        continue;
      }
    }
    break;
  }

  if (player->auto_leg >= route->leg_count) {
    player->auto_nav = false;
    player->auto_paused = false;
    player->auto_speed = 0.0f;
    player->lookahead_valid = false;
    player->vx = 0.0f;
    player->vy = 0.0f;
    return;
  }

  const IrRouteLeg* leg = &route->legs[player->auto_leg];
  if (leg->floor_id != player->floor_id) {
    /* Try to resync to a leg on the player's current floor. */
    int32_t found = -1;
    for (int32_t i = player->auto_leg; i < route->leg_count; ++i) {
      if (route->legs[i].floor_id == player->floor_id &&
          route->legs[i].smooth_count > 0) {
        found = i;
        break;
      }
    }
    if (found < 0) {
      player_auto_cancel(player);
      return;
    }
    player->auto_leg = found;
    player->auto_sample = 0;
    leg = &route->legs[player->auto_leg];
  }
  const int32_t leg_count = (int32_t)leg->smooth_count;
  if (leg_count <= 0) {
    player->auto_leg += 1;
    return;
  }
  const IrRoutePoint* pts = &route->smooth[leg->smooth_offset];
  const IrRoutePoint endp = pts[leg_count - 1];
  const bool is_final = player->auto_leg == route->leg_count - 1;
  const bool is_transition = leg->transition_kind != IR_ROUTE_TRANS_NONE;

  const float dist_end = hypotf(endp.x - player->x, endp.y - player->y);
  if (is_final && dist_end <= PLAYER_AUTO_STOP_RADIUS) {
    player->auto_last_waypoint = leg->waypoint_index;
    player_auto_cancel(player);
    player->vx = 0.0f;
    player->vy = 0.0f;
    if (out_finished != NULL) {
      *out_finished = true;
    }
    return;
  }

  /* Find nearest visible sample along the current leg without jumping across
     internal walls. Search a local window around auto_sample first. */
  int32_t cur_sample = player->auto_sample;
  if (cur_sample < 0 || cur_sample >= leg_count) {
    cur_sample = 0;
  }
  int32_t win_start = cur_sample - 6;
  if (win_start < 0) {
    win_start = 0;
  }
  int32_t win_end = cur_sample + 24;
  if (win_end >= leg_count) {
    win_end = leg_count - 1;
  }
  int32_t nearest = cur_sample;
  float best_d2 = 1.0e30f;
  bool found_vis = false;
  for (int32_t i = win_start; i <= win_end; ++i) {
    const float dx = pts[i].x - player->x;
    const float dy = pts[i].y - player->y;
    const float d2 = dx * dx + dy * dy;
    if (d2 < best_d2 &&
        collision_segment_clear(map, player->floor_id,
                                player->x, player->y, pts[i].x, pts[i].y)) {
      best_d2 = d2;
      nearest = i;
      found_vis = true;
    }
  }
  if (!found_vis) {
    /* Fallback: search whole leg for closest visible sample, else closest raw. */
    for (int32_t i = 0; i < leg_count; ++i) {
      const float dx = pts[i].x - player->x;
      const float dy = pts[i].y - player->y;
      const float d2 = dx * dx + dy * dy;
      if (d2 < best_d2 &&
          collision_segment_clear(map, player->floor_id,
                                  player->x, player->y, pts[i].x, pts[i].y)) {
        best_d2 = d2;
        nearest = i;
        found_vis = true;
      }
    }
  }
  if (!found_vis) {
    best_d2 = 1.0e30f;
    for (int32_t i = win_start; i <= win_end; ++i) {
      const float dx = pts[i].x - player->x;
      const float dy = pts[i].y - player->y;
      const float d2 = dx * dx + dy * dy;
      if (d2 < best_d2) {
        best_d2 = d2;
        nearest = i;
      }
    }
  }
  player->auto_sample = nearest;

  /* Pure-pursuit lookahead point along the smoothed curve. */
  const float speed_now = hypotf(player->vx, player->vy);
  float lookahead = ir_clampf(speed_now * 0.35f, 1.5f * radius, 3.5f * radius);
  if (lookahead < 1.5f * radius) {
    lookahead = 1.5f * radius;
  }
  float target_x = endp.x;
  float target_y = endp.y;
  int32_t target_idx = leg_count - 1;
  if (is_transition && dist_end <= 3.5f * radius &&
      collision_segment_clear(map, player->floor_id,
                              player->x, player->y,
                              leg->trigger_x, leg->trigger_y)) {
    target_x = leg->trigger_x;
    target_y = leg->trigger_y;
  } else {
    float accum = 0.0f;
    int32_t j = nearest;
    while (j + 1 < leg_count) {
      const float seg_len = hypotf(pts[j + 1].x - pts[j].x,
                                   pts[j + 1].y - pts[j].y);
      if (accum + seg_len >= lookahead) {
        float t = 0.0f;
        if (seg_len > 1.0e-6f) {
          t = (lookahead - accum) / seg_len;
        }
        if (t < 0.0f) {
          t = 0.0f;
        } else if (t > 1.0f) {
          t = 1.0f;
        }
        target_x = pts[j].x + (pts[j + 1].x - pts[j].x) * t;
        target_y = pts[j].y + (pts[j + 1].y - pts[j].y) * t;
        target_idx = j;
        break;
      }
      accum += seg_len;
      j += 1;
      target_idx = j;
    }
    if (j + 1 >= leg_count) {
      target_x = endp.x;
      target_y = endp.y;
      target_idx = leg_count - 1;
    }
  }
  if (dist_end <= lookahead && !is_transition &&
      collision_segment_clear(map, player->floor_id,
                              player->x, player->y, endp.x, endp.y)) {
    target_x = endp.x;
    target_y = endp.y;
  }
  /* Never cut corners through a solid wall or doorway jamb: pull target_idx
     back toward nearest until the player has clear line-of-sight. */
  if (!collision_segment_clear(map, player->floor_id,
                               player->x, player->y, target_x, target_y)) {
    int32_t k = target_idx;
    while (k > nearest) {
      if (collision_segment_clear(map, player->floor_id,
                                  player->x, player->y, pts[k].x, pts[k].y)) {
        break;
      }
      k -= 1;
    }
    target_x = pts[k].x;
    target_y = pts[k].y;
    target_idx = k;
  }
  player->lookahead_x = target_x;
  player->lookahead_y = target_y;
  player->lookahead_valid = true;

  float kappa = auto_curve_curvature(route, leg, nearest);
  const float kappa_look = auto_curve_curvature(route, leg, target_idx);
  if (kappa_look > kappa) {
    kappa = kappa_look;
  }
  float v_target =
      PLAYER_AUTO_MAX_SPEED / (1.0f + PLAYER_AUTO_CURV_GAIN * kappa);
  if (v_target < 14.0f) {
    v_target = 14.0f;
  }
  if (is_final) {
    float slow = dist_end * 5.0f;
    if (slow < 8.0f) {
      slow = 8.0f;
    }
    if (slow < v_target) {
      v_target = slow;
    }
  }
  if (is_transition && dist_end < 2.2f * radius) {
    v_target = ir_minf(v_target, 32.0f);
  }

  float desired_heading = atan2f(target_y - player->y, target_x - player->x);
  const float dx_t = target_x - player->x;
  const float dy_t = target_y - player->y;
  if (dx_t * dx_t + dy_t * dy_t <= 1.0e-5f) {
    desired_heading = player->heading;
  }
  const float diff = wrap_angle(desired_heading - player->heading);
  const float turn_rate =
      ir_clampf(diff * 10.0f, -PLAYER_AUTO_OMEGA_MAX, PLAYER_AUTO_OMEGA_MAX);
  player->heading = wrap_angle(player->heading + turn_rate * dt);

  const float dv = v_target - player->auto_speed;
  if (dv > 0.0f) {
    const float step = PLAYER_AUTO_ACCEL * dt;
    player->auto_speed += dv < step ? dv : step;
  } else {
    const float step = PLAYER_AUTO_BRAKE * dt;
    player->auto_speed += (-dv) < step ? dv : -step;
  }
  if (player->auto_speed < 0.0f) {
    player->auto_speed = 0.0f;
  }

  player->vx = cosf(player->heading) * player->auto_speed;
  player->vy = sinf(player->heading) * player->auto_speed;
  const float prev_x = player->x;
  const float prev_y = player->y;
  const int32_t allowed_stair =
      leg->transition_kind == IR_ROUTE_TRANS_STAIR
          ? (int32_t)leg->transition_id
          : -2;
  const int32_t allowed_portal =
      leg->transition_kind == IR_ROUTE_TRANS_PORTAL
          ? (int32_t)leg->transition_id
          : -2;
  bool floor_changed = false;
  collision_move_player_ex(map, player, dt, allowed_stair, allowed_portal,
                           &floor_changed);
  if (out_floor_changed != NULL) {
    *out_floor_changed = floor_changed;
  }

  if (floor_changed) {
    player->auto_leg += 1;
    player->auto_sample = 0;
    player->auto_stall_time = 0.0f;
    player->lookahead_valid = false;
    if (player->auto_leg >= route->leg_count) {
      player->auto_nav = false;
      player->auto_paused = false;
      player->auto_speed = 0.0f;
      if (is_final && out_finished != NULL) {
        *out_finished = true;
      }
    } else {
      player->auto_speed *= 0.65f;
      if (player->auto_speed < 18.0f) {
        player->auto_speed = 18.0f;
      }
    }
    return;
  }

  const float moved = hypotf(player->x - prev_x, player->y - prev_y);
  if (player->auto_speed > 8.0f && moved < player->auto_speed * dt * 0.15f) {
    player->auto_stall_time += dt;
    if (player->auto_stall_time > 1.4f) {
      /* Recovery nudge: steer straight at the trigger / next sample. */
      if (is_transition) {
        player->auto_sample = 0;
        player->lookahead_x = leg->trigger_x;
        player->lookahead_y = leg->trigger_y;
      }
      player->auto_stall_time = 0.0f;
    }
  } else {
    player->auto_stall_time = 0.0f;
  }
}
