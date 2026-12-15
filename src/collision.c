#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "collision.h"
#include "math2d.h"

#define IR_COLLISION_ITERATIONS 4
#define IR_SUBSTEP_RADIUS_FRACTION 0.25f
#define IR_STAIR_TRIGGER_PROGRESS 0.85f
#define IR_STAIR_COOLDOWN 0.75f
#define IR_PORTAL_COOLDOWN 1.0f

static bool closest_point_on_segment(IrVec2 a, IrVec2 b, IrVec2 p, IrVec2* out) {
  const IrVec2 ab = ir_v2_sub(b, a);
  const float len2 = ir_v2_dot(ab, ab);
  if (len2 <= 1e-12f) {
    *out = a;
    return false;
  }
  float t = ir_v2_dot(ir_v2_sub(p, a), ab) / len2;
  t = ir_clampf(t, 0.0f, 1.0f);
  *out = ir_v2_add(a, ir_v2_scale(ab, t));
  return true;
}

static bool resolve_one_segment(IrVec2 a, IrVec2 b, float radius,
                                float* x, float* y, float* vx, float* vy) {
  const IrVec2 p = ir_v2(*x, *y);
  if (radius <= 0.0f) {
    return false;
  }
  IrVec2 closest;
  const bool has_len = closest_point_on_segment(a, b, p, &closest);
  if (!has_len) {
    return false;
  }
  float dx = p.x - closest.x;
  float dy = p.y - closest.y;
  float d2 = dx * dx + dy * dy;
  const float r2 = radius * radius;
  if (d2 >= r2) {
    return false;
  }
  float d = sqrtf(d2);
  float nx = 0.0f;
  float ny = 0.0f;
  if (d > 1e-6f) {
    nx = dx / d;
    ny = dy / d;
  } else {
    const IrVec2 seg = ir_v2_sub(b, a);
    const float seg_len = ir_v2_len(seg);
    if (seg_len > 1e-9f) {
      nx = -seg.y / seg_len;
      ny = seg.x / seg_len;
    } else {
      return false;
    }
    d = 0.0f;
  }
  const float push = radius - d;
  *x += nx * push;
  *y += ny * push;
  if (vx != NULL && vy != NULL) {
    const float vn = (*vx) * nx + (*vy) * ny;
    if (vn < 0.0f) {
      *vx -= vn * nx;
      *vy -= vn * ny;
    }
  }
  return true;
}

static bool resolve_iteration(const IrMap* map, uint8_t floor_id,
                              float* x, float* y, float radius,
                              float* vx, float* vy) {
  bool hit = false;
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id != floor_id) {
      continue;
    }
    if (resolve_one_segment(ir_v2(w->x0, w->y0), ir_v2(w->x1, w->y1),
                            radius, x, y, vx, vy)) {
      hit = true;
    }
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id != floor_id) {
      continue;
    }
    if (resolve_one_segment(ir_v2(sh->x0, sh->y0), ir_v2(sh->x1, sh->y1),
                            radius, x, y, vx, vy)) {
      hit = true;
    }
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != floor_id || d->color != DOOR_RED) {
      continue;
    }
    if (resolve_one_segment(ir_v2(d->x0, d->y0), ir_v2(d->x1, d->y1),
                            radius, x, y, vx, vy)) {
      hit = true;
    }
  }
  return hit;
}

static bool circle_hits_segment(IrVec2 a, IrVec2 b, IrVec2 p, float radius,
                                float margin) {
  IrVec2 closest;
  if (!closest_point_on_segment(a, b, p, &closest)) {
    return false;
  }
  const IrVec2 diff = ir_v2_sub(p, closest);
  const float limit = radius + margin;
  return ir_v2_dot(diff, diff) < limit * limit;
}

bool collision_circle_clear(const IrMap* map, uint8_t floor_id,
                            float x, float y, float radius, float margin) {
  if (map == NULL) {
    return true;
  }
  const IrVec2 p = ir_v2(x, y);
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id != floor_id) {
      continue;
    }
    if (circle_hits_segment(ir_v2(w->x0, w->y0), ir_v2(w->x1, w->y1),
                            p, radius, margin)) {
      return false;
    }
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id != floor_id) {
      continue;
    }
    if (circle_hits_segment(ir_v2(sh->x0, sh->y0), ir_v2(sh->x1, sh->y1),
                            p, radius, margin)) {
      return false;
    }
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != floor_id || d->color != DOOR_RED) {
      continue;
    }
    if (circle_hits_segment(ir_v2(d->x0, d->y0), ir_v2(d->x1, d->y1),
                            p, radius, margin)) {
      return false;
    }
  }
  return true;
}

bool collision_resolve_circle(const IrMap* map, uint8_t floor_id,
                              float* x, float* y, float radius,
                              float* vx, float* vy) {
  if (map == NULL || x == NULL || y == NULL) {
    return false;
  }
  bool hit = false;
  for (int iter = 0; iter < IR_COLLISION_ITERATIONS; ++iter) {
    if (resolve_iteration(map, floor_id, x, y, radius, vx, vy)) {
      hit = true;
    }
  }
  return hit;
}

static bool straight_stair_progress(const IrStair* st, float x, float y,
                                    float* out_u, float* out_v) {
  const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
  const IrVec2 q1 = ir_v2(st->quad_x[1], st->quad_y[1]);
  const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
  const IrVec2 e1 = ir_v2_sub(q1, q0);
  const IrVec2 e2 = ir_v2_sub(q3, q0);
  const float det = e1.x * e2.y - e1.y * e2.x;
  if (fabsf(det) <= 1e-6f) {
    return false;
  }
  const IrVec2 rel = ir_v2(x - q0.x, y - q0.y);
  const float u = (rel.x * e2.y - rel.y * e2.x) / det;
  const float v = (e1.x * rel.y - e1.y * rel.x) / det;
  if (out_u != NULL) {
    *out_u = u;
  }
  if (out_v != NULL) {
    *out_v = v;
  }
  return true;
}

static bool curved_stair_progress(const IrStair* st, float x, float y,
                                  float* out_r, float* out_t) {
  const float dx = x - st->arc_cx;
  const float dy = y - st->arc_cy;
  const float r = sqrtf(dx * dx + dy * dy);
  const float span = st->arc_angle_end - st->arc_angle_start;
  if (fabsf(span) <= 1e-5f) {
    return false;
  }
  const float theta = atan2f(dy, dx);
  const float sign = span > 0.0f ? 1.0f : -1.0f;
  float rel = fmodf((theta - st->arc_angle_start) * sign, 2.0f * IR_PI);
  if (rel < 0.0f) {
    rel += 2.0f * IR_PI;
  }
  const float total = fabsf(span);
  const float t = rel / total;
  if (out_r != NULL) {
    *out_r = r;
  }
  if (out_t != NULL) {
    *out_t = t;
  }
  return true;
}

static bool stair_trigger_region(const IrStair* st, float x, float y) {
  if ((st->flags & IR_STAIR_FLAG_FLOOR_TRANSITION) == 0) {
    return false;
  }
  if (st->shape == STAIR_CURVED_ARC) {
    float r = 0.0f;
    float t = 0.0f;
    if (!curved_stair_progress(st, x, y, &r, &t)) {
      return false;
    }
    if (r < st->arc_inner_r - 1e-3f || r > st->arc_outer_r + 1e-3f) {
      return false;
    }
    return t >= IR_STAIR_TRIGGER_PROGRESS && t <= 1.02f;
  }
  float u = 0.0f;
  float v = 0.0f;
  if (!straight_stair_progress(st, x, y, &u, &v)) {
    return false;
  }
  if (u < -0.02f || u > 1.02f || v < 0.0f || v > 1.02f) {
    return false;
  }
  return v >= IR_STAIR_TRIGGER_PROGRESS;
}

static bool stair_trigger_moving(const IrStair* st, float x, float y,
                                 float vx, float vy) {
  if (!stair_trigger_region(st, x, y)) {
    return false;
  }
  if (st->shape == STAIR_CURVED_ARC) {
    const float dx = x - st->arc_cx;
    const float dy = y - st->arc_cy;
    const float r = sqrtf(dx * dx + dy * dy);
    if (r <= 1e-5f) {
      return false;
    }
    const float span = st->arc_angle_end - st->arc_angle_start;
    const float sign = span > 0.0f ? 1.0f : -1.0f;
    const float theta = atan2f(dy, dx);
    const float tang_x = sign * (-sinf(theta));
    const float tang_y = sign * (cosf(theta));
    return vx * tang_x + vy * tang_y > 0.0f;
  }
  const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
  const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
  const IrVec2 e2 = ir_v2_sub(q3, q0);
  return vx * e2.x + vy * e2.y > 0.0f;
}

static bool landing_is_clear(const IrMap* map, uint8_t target_floor,
                             uint8_t old_floor, float x, float y, float radius,
                             bool avoid_reverse_stairs) {
  if (!collision_circle_clear(map, target_floor, x, y, radius, 0.05f)) {
    return false;
  }
  if (!avoid_reverse_stairs) {
    return true;
  }
  for (uint32_t i = 0; i < map->stair_count; ++i) {
    const IrStair* st = &map->stairs[i];
    if (st->floor_id != target_floor ||
        st->target_floor_id != old_floor ||
        (st->flags & IR_STAIR_FLAG_FLOOR_TRANSITION) == 0) {
      continue;
    }
    if (stair_trigger_region(st, x, y)) {
      return false;
    }
  }
  return true;
}

static void find_landing(const IrMap* map, uint8_t target_floor, uint8_t old_floor,
                         float exit_x, float exit_y, float dir_x, float dir_y,
                         float radius, bool avoid_reverse_stairs,
                         float* out_x, float* out_y) {
  *out_x = exit_x;
  *out_y = exit_y;
  float ux = dir_x;
  float uy = dir_y;
  const float dlen = sqrtf(ux * ux + uy * uy);
  if (dlen > 1e-6f) {
    ux /= dlen;
    uy /= dlen;
  } else {
    ux = 0.0f;
    uy = 0.0f;
  }
  if (landing_is_clear(map, target_floor, old_floor, exit_x, exit_y, radius,
                       avoid_reverse_stairs)) {
    return;
  }
  const float step = ir_maxf(0.25f, radius * 0.05f);
  for (int ring = 1; ring <= 96; ++ring) {
    const float dist = step * (float)ring;
    for (int ai = 0; ai < 16; ++ai) {
      const float angle = (float)ai * (2.0f * IR_PI / 16.0f);
      const float cx = exit_x + cosf(angle) * dist;
      const float cy = exit_y + sinf(angle) * dist;
      if (landing_is_clear(map, target_floor, old_floor, cx, cy, radius,
                           avoid_reverse_stairs)) {
        *out_x = cx;
        *out_y = cy;
        return;
      }
    }
  }
  (void)ux;
  (void)uy;
}

static void apply_stair_transition(const IrMap* map, IrPlayer* player,
                                   const IrStair* st) {
  float dir_x = st->exit_dir_x;
  float dir_y = st->exit_dir_y;
  const float dlen = sqrtf(dir_x * dir_x + dir_y * dir_y);
  if (dlen <= 1e-6f) {
    dir_x = 0.0f;
    dir_y = 1.0f;
  } else {
    dir_x /= dlen;
    dir_y /= dlen;
  }
  const uint8_t old_floor = player->floor_id;
  float lx = st->exit_x;
  float ly = st->exit_y;
  find_landing(map, st->target_floor_id, old_floor, st->exit_x, st->exit_y,
               dir_x, dir_y, player->radius, true, &lx, &ly);
  player->floor_id = st->target_floor_id;
  player->x = lx;
  player->y = ly;
  player->heading = atan2f(dir_y, dir_x);
  player->vx = 0.0f;
  player->vy = 0.0f;
  player->transition_cooldown = IR_STAIR_COOLDOWN;
  player->last_portal_id = -1;
  player->portal_latch = false;
  player->last_exit_x = lx;
  player->last_exit_y = ly;
}

static void apply_portal_transition(const IrMap* map, IrPlayer* player,
                                    const IrPortal* portal) {
  float dir_x = portal->exit_dir_x;
  float dir_y = portal->exit_dir_y;
  const float dlen = sqrtf(dir_x * dir_x + dir_y * dir_y);
  if (dlen <= 1e-6f) {
    dir_x = 0.0f;
    dir_y = 1.0f;
  } else {
    dir_x /= dlen;
    dir_y /= dlen;
  }
  const uint8_t old_floor = player->floor_id;
  float lx = portal->exit_x;
  float ly = portal->exit_y;
  find_landing(map, portal->target_floor_id, old_floor, portal->exit_x,
               portal->exit_y, dir_x, dir_y, player->radius, false, &lx, &ly);
  player->floor_id = portal->target_floor_id;
  player->x = lx;
  player->y = ly;
  player->heading = atan2f(dir_y, dir_x);
  player->vx = 0.0f;
  player->vy = 0.0f;
  player->transition_cooldown = IR_PORTAL_COOLDOWN;
  player->last_portal_id = (int)portal->id;
  player->portal_latch = true;
  player->last_exit_x = lx;
  player->last_exit_y = ly;
}

static bool try_transition(const IrMap* map, IrPlayer* player) {
  if (player->transition_cooldown > 0.0f) {
    return false;
  }
  int best_stair = -1;
  float best_align = -2.0f;
  const float speed = sqrtf(player->vx * player->vx + player->vy * player->vy);
  for (uint32_t i = 0; i < map->stair_count; ++i) {
    const IrStair* st = &map->stairs[i];
    if (st->floor_id != player->floor_id ||
        st->target_floor_id == player->floor_id ||
        st->target_floor_id >= map->floor_count) {
      continue;
    }
    if (!stair_trigger_moving(st, player->x, player->y,
                              player->vx, player->vy)) {
      continue;
    }
    float align = 0.0f;
    const float elen = sqrtf(st->exit_dir_x * st->exit_dir_x +
                             st->exit_dir_y * st->exit_dir_y);
    if (speed > 1e-5f && elen > 1e-5f) {
      align = (player->vx * st->exit_dir_x + player->vy * st->exit_dir_y) /
              (speed * elen);
    }
    if (align > best_align) {
      best_align = align;
      best_stair = (int)i;
    }
  }
  if (best_stair >= 0) {
    apply_stair_transition(map, player, &map->stairs[best_stair]);
    return true;
  }

  if (player->portal_latch) {
    return false;
  }
  int best_portal = -1;
  float best_d2 = 0.0f;
  for (uint32_t i = 0; i < map->portal_count; ++i) {
    const IrPortal* p = &map->portals[i];
    if (p->floor_id != player->floor_id ||
        p->target_floor_id == player->floor_id ||
        p->target_floor_id >= map->floor_count) {
      continue;
    }
    const float dx = player->x - p->x;
    const float dy = player->y - p->y;
    const float d2 = dx * dx + dy * dy;
    if (d2 > p->radius * p->radius) {
      continue;
    }
    if (best_portal < 0 || d2 < best_d2) {
      best_d2 = d2;
      best_portal = (int)i;
    }
  }
  if (best_portal >= 0) {
    apply_portal_transition(map, player, &map->portals[best_portal]);
    return true;
  }
  return false;
}

static bool player_inside_any_portal_zone(const IrMap* map, const IrPlayer* player) {
  for (uint32_t i = 0; i < map->portal_count; ++i) {
    const IrPortal* p = &map->portals[i];
    if (p->floor_id != player->floor_id) {
      continue;
    }
    const float dx = player->x - p->x;
    const float dy = player->y - p->y;
    if (dx * dx + dy * dy <= p->radius * p->radius) {
      return true;
    }
  }
  return false;
}

void collision_move_player(const IrMap* map, IrPlayer* player, float dt,
                           bool* out_floor_changed) {
  if (out_floor_changed != NULL) {
    *out_floor_changed = false;
  }
  if (map == NULL || player == NULL || !(dt > 0.0f) || player->radius <= 0.0f) {
    return;
  }
  if (player->transition_cooldown > 0.0f) {
    player->transition_cooldown -= dt;
    if (player->transition_cooldown < 0.0f) {
      player->transition_cooldown = 0.0f;
    }
  }
  if (player->portal_latch && !player_inside_any_portal_zone(map, player)) {
    player->portal_latch = false;
  }

  const float dx = player->vx * dt;
  const float dy = player->vy * dt;
  const float dist = sqrtf(dx * dx + dy * dy);
  const float max_step = IR_SUBSTEP_RADIUS_FRACTION * player->radius;
  int steps = 1;
  if (max_step > 1e-6f && dist > max_step) {
    steps = (int)ceilf(dist / max_step);
  }
  if (steps < 1) {
    steps = 1;
  }
  if (steps > 4096) {
    steps = 4096;
  }
  const float step_dx = dx / (float)steps;
  const float step_dy = dy / (float)steps;

  for (int step = 0; step < steps; ++step) {
    player->x += step_dx;
    player->y += step_dy;
    if (try_transition(map, player)) {
      if (out_floor_changed != NULL) {
        *out_floor_changed = true;
      }
      return;
    }
    (void)collision_resolve_circle(map, player->floor_id, &player->x, &player->y,
                                   player->radius, &player->vx, &player->vy);
  }
}
