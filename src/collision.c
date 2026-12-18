#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "collision.h"
#include "math2d.h"

#define IR_COLLISION_ITERATIONS 4
#define IR_SUBSTEP_RADIUS_FRACTION 0.25f
#define IR_STAIR_TRIGGER_PROGRESS 0.80f
#define IR_STAIR_COOLDOWN 0.55f
#define IR_PORTAL_COOLDOWN 1.50f

#define IR_GRID_W 128
#define IR_GRID_H 128
#define IR_GRID_CELL 32.0f
#define IR_GRID_ORIGIN_X (-512.0f)
#define IR_GRID_ORIGIN_Y (-512.0f)
#define IR_GRID_FLOORS 4
#define IR_GRID_CELLS (IR_GRID_FLOORS * IR_GRID_W * IR_GRID_H)
#define IR_GRID_MAX_SEGS 6000
#define IR_GRID_MAX_ITEMS 262144

typedef struct CollGridSeg {
  float x0;
  float y0;
  float x1;
  float y1;
  uint8_t kind;   /* 0 wall, 1 shutter, 2 door */
  uint8_t floor;
  uint16_t ref;
} CollGridSeg;

static CollGridSeg g_coll_segs[IR_GRID_MAX_SEGS];
static int32_t g_coll_cells[IR_GRID_CELLS];
static int32_t g_coll_items[IR_GRID_MAX_ITEMS];
static int32_t g_coll_next[IR_GRID_MAX_ITEMS];
static int32_t g_coll_item_count;
static int32_t g_coll_seg_count;
static uint32_t g_coll_seen[IR_GRID_MAX_SEGS];
static uint32_t g_coll_gen;
static const IrMap* g_coll_map;
static bool g_coll_ready;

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

static int grid_cell_x(float x) {
  int cx = (int)floorf((x - IR_GRID_ORIGIN_X) / IR_GRID_CELL);
  if (cx < 0) {
    cx = 0;
  } else if (cx >= IR_GRID_W) {
    cx = IR_GRID_W - 1;
  }
  return cx;
}

static int grid_cell_y(float y) {
  int cy = (int)floorf((y - IR_GRID_ORIGIN_Y) / IR_GRID_CELL);
  if (cy < 0) {
    cy = 0;
  } else if (cy >= IR_GRID_H) {
    cy = IR_GRID_H - 1;
  }
  return cy;
}

static bool grid_insert_segment(int seg_index) {
  const CollGridSeg* s = &g_coll_segs[seg_index];
  const float min_x = s->x0 < s->x1 ? s->x0 : s->x1;
  const float max_x = s->x0 > s->x1 ? s->x0 : s->x1;
  const float min_y = s->y0 < s->y1 ? s->y0 : s->y1;
  const float max_y = s->y0 > s->y1 ? s->y0 : s->y1;
  const int cx0 = grid_cell_x(min_x);
  const int cx1 = grid_cell_x(max_x);
  const int cy0 = grid_cell_y(min_y);
  const int cy1 = grid_cell_y(max_y);
  const int floor_base = (int)s->floor * IR_GRID_W * IR_GRID_H;
  for (int cy = cy0; cy <= cy1; ++cy) {
    for (int cx = cx0; cx <= cx1; ++cx) {
      if (g_coll_item_count >= IR_GRID_MAX_ITEMS) {
        return false;
      }
      const int cell = floor_base + cy * IR_GRID_W + cx;
      g_coll_items[g_coll_item_count] = seg_index;
      g_coll_next[g_coll_item_count] = g_coll_cells[cell];
      g_coll_cells[cell] = g_coll_item_count;
      g_coll_item_count += 1;
    }
  }
  return true;
}

void collision_prepare_map(const IrMap* map) {
  g_coll_ready = false;
  g_coll_map = NULL;
  if (map == NULL || map->floor_count > IR_GRID_FLOORS) {
    return;
  }
  memset(g_coll_cells, 0xFF, sizeof(g_coll_cells));
  memset(g_coll_seen, 0, sizeof(g_coll_seen));
  g_coll_item_count = 0;
  g_coll_seg_count = 0;
  g_coll_gen = 0;
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (g_coll_seg_count >= IR_GRID_MAX_SEGS) {
      return;
    }
    CollGridSeg* s = &g_coll_segs[g_coll_seg_count];
    s->x0 = w->x0;
    s->y0 = w->y0;
    s->x1 = w->x1;
    s->y1 = w->y1;
    s->kind = 0;
    s->floor = w->floor_id;
    s->ref = (uint16_t)i;
    if (!grid_insert_segment(g_coll_seg_count)) {
      return;
    }
    g_coll_seg_count += 1;
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* s0 = &map->shutters[i];
    if (g_coll_seg_count >= IR_GRID_MAX_SEGS) {
      return;
    }
    CollGridSeg* s = &g_coll_segs[g_coll_seg_count];
    s->x0 = s0->x0;
    s->y0 = s0->y0;
    s->x1 = s0->x1;
    s->y1 = s0->y1;
    s->kind = 1;
    s->floor = s0->floor_id;
    s->ref = (uint16_t)i;
    if (!grid_insert_segment(g_coll_seg_count)) {
      return;
    }
    g_coll_seg_count += 1;
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (g_coll_seg_count >= IR_GRID_MAX_SEGS) {
      return;
    }
    CollGridSeg* s = &g_coll_segs[g_coll_seg_count];
    s->x0 = d->x0;
    s->y0 = d->y0;
    s->x1 = d->x1;
    s->y1 = d->y1;
    s->kind = 2;
    s->floor = d->floor_id;
    s->ref = (uint16_t)i;
    if (!grid_insert_segment(g_coll_seg_count)) {
      return;
    }
    g_coll_seg_count += 1;
  }
  g_coll_map = map;
  g_coll_ready = true;
}

static bool collision_grid_active(const IrMap* map) {
  return g_coll_ready && map != NULL && map == g_coll_map;
}

static bool grid_segment_solid(const IrMap* map, const CollGridSeg* s) {
  if (s->kind == 2) {
    return s->ref < map->door_count &&
           map->doors[s->ref].color == DOOR_RED;
  }
  return true;
}

static uint32_t grid_next_generation(void) {
  g_coll_gen += 1u;
  if (g_coll_gen == 0u) {
    memset(g_coll_seen, 0, sizeof(g_coll_seen));
    g_coll_gen = 1u;
  }
  return g_coll_gen;
}

static bool grid_circle_clear(const IrMap* map, uint8_t floor_id,
                              float px, float py, float radius,
                              float margin) {
  if (floor_id >= IR_GRID_FLOORS) {
    return true;
  }
  const float limit = radius + margin;
  const float limit2 = limit * limit;
  const uint32_t gen = grid_next_generation();
  const int cx0 = grid_cell_x(px - limit);
  const int cx1 = grid_cell_x(px + limit);
  const int cy0 = grid_cell_y(py - limit);
  const int cy1 = grid_cell_y(py + limit);
  const int floor_base = (int)floor_id * IR_GRID_W * IR_GRID_H;
  for (int cy = cy0; cy <= cy1; ++cy) {
    for (int cx = cx0; cx <= cx1; ++cx) {
      int32_t item = g_coll_cells[floor_base + cy * IR_GRID_W + cx];
      while (item >= 0) {
        const int32_t si = g_coll_items[item];
        if (g_coll_seen[si] != gen) {
          g_coll_seen[si] = gen;
          const CollGridSeg* s = &g_coll_segs[si];
          if (grid_segment_solid(map, s)) {
            const float abx = s->x1 - s->x0;
            const float aby = s->y1 - s->y0;
            const float len2 = abx * abx + aby * aby;
            float ddx;
            float ddy;
            if (len2 <= 1.0e-12f) {
              ddx = px - s->x0;
              ddy = py - s->y0;
            } else {
              float t = ((px - s->x0) * abx + (py - s->y0) * aby) / len2;
              if (t < 0.0f) {
                t = 0.0f;
              } else if (t > 1.0f) {
                t = 1.0f;
              }
              ddx = px - (s->x0 + abx * t);
              ddy = py - (s->y0 + aby * t);
            }
            if (ddx * ddx + ddy * ddy < limit2) {
              return false;
            }
          }
        }
        item = g_coll_next[item];
      }
    }
  }
  return true;
}

static bool segments_intersect_2d(float ax, float ay, float bx, float by,
                                  float cx, float cy, float dx, float dy) {
  const float r_x = bx - ax;
  const float r_y = by - ay;
  const float s_x = dx - cx;
  const float s_y = dy - cy;
  const float denom = r_x * s_y - r_y * s_x;
  if (fabsf(denom) <= 1.0e-8f) {
    return false;
  }
  const float qp_x = cx - ax;
  const float qp_y = cy - ay;
  const float t = (qp_x * s_y - qp_y * s_x) / denom;
  const float u = (qp_x * r_y - qp_y * r_x) / denom;
  return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

bool collision_segment_clear(const IrMap* map, uint8_t floor_id,
                             float x0, float y0, float x1, float y1) {
  if (map == NULL) {
    return true;
  }
  if (collision_grid_active(map) && floor_id < IR_GRID_FLOORS) {
    const float min_x = x0 < x1 ? x0 : x1;
    const float max_x = x0 > x1 ? x0 : x1;
    const float min_y = y0 < y1 ? y0 : y1;
    const float max_y = y0 > y1 ? y0 : y1;
    const uint32_t gen = grid_next_generation();
    const int cx0 = grid_cell_x(min_x);
    const int cx1 = grid_cell_x(max_x);
    const int cy0 = grid_cell_y(min_y);
    const int cy1 = grid_cell_y(max_y);
    const int floor_base = (int)floor_id * IR_GRID_W * IR_GRID_H;
    for (int cy = cy0; cy <= cy1; ++cy) {
      for (int cx = cx0; cx <= cx1; ++cx) {
        int32_t item = g_coll_cells[floor_base + cy * IR_GRID_W + cx];
        while (item >= 0) {
          const int32_t si = g_coll_items[item];
          if (g_coll_seen[si] != gen) {
            g_coll_seen[si] = gen;
            const CollGridSeg* s = &g_coll_segs[si];
            if (grid_segment_solid(map, s) &&
                segments_intersect_2d(x0, y0, x1, y1,
                                      s->x0, s->y0, s->x1, s->y1)) {
              return false;
            }
          }
          item = g_coll_next[item];
        }
      }
    }
    return true;
  }
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id == floor_id &&
        segments_intersect_2d(x0, y0, x1, y1, w->x0, w->y0, w->x1, w->y1)) {
      return false;
    }
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id == floor_id &&
        segments_intersect_2d(x0, y0, x1, y1, sh->x0, sh->y0, sh->x1, sh->y1)) {
      return false;
    }
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id == floor_id && d->color == DOOR_RED &&
        segments_intersect_2d(x0, y0, x1, y1, d->x0, d->y0, d->x1, d->y1)) {
      return false;
    }
  }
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
  if (collision_grid_active(map)) {
    return grid_circle_clear(map, floor_id, x, y, radius, margin);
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

static bool resolve_iteration_grid(const IrMap* map, uint8_t floor_id,
                                   float* x, float* y, float radius,
                                   float* vx, float* vy) {
  if (floor_id >= IR_GRID_FLOORS) {
    return false;
  }
  const uint32_t gen = grid_next_generation();
  const int cx0 = grid_cell_x(*x - radius);
  const int cx1 = grid_cell_x(*x + radius);
  const int cy0 = grid_cell_y(*y - radius);
  const int cy1 = grid_cell_y(*y + radius);
  const int floor_base = (int)floor_id * IR_GRID_W * IR_GRID_H;
  bool hit = false;
  for (int cy = cy0; cy <= cy1; ++cy) {
    for (int cx = cx0; cx <= cx1; ++cx) {
      int32_t item = g_coll_cells[floor_base + cy * IR_GRID_W + cx];
      while (item >= 0) {
        const int32_t si = g_coll_items[item];
        if (g_coll_seen[si] != gen) {
          g_coll_seen[si] = gen;
          const CollGridSeg* s = &g_coll_segs[si];
          if (grid_segment_solid(map, s)) {
            if (resolve_one_segment(ir_v2(s->x0, s->y0),
                                    ir_v2(s->x1, s->y1), radius, x, y,
                                    vx, vy)) {
              hit = true;
            }
          }
        }
        item = g_coll_next[item];
      }
    }
  }
  return hit;
}

bool collision_resolve_circle(const IrMap* map, uint8_t floor_id,
                              float* x, float* y, float radius,
                              float* vx, float* vy) {
  if (map == NULL || x == NULL || y == NULL) {
    return false;
  }
  bool hit = false;
  for (int iter = 0; iter < IR_COLLISION_ITERATIONS; ++iter) {
    const bool h = collision_grid_active(map)
                       ? resolve_iteration_grid(map, floor_id, x, y, radius,
                                                vx, vy)
                       : resolve_iteration(map, floor_id, x, y, radius, vx,
                                           vy);
    if (h) {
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

static bool stair_trigger_moving(const IrMap* map, const IrStair* st, float x,
                                 float y, float vx, float vy) {
  (void)map;
  if (!stair_trigger_region(st, x, y)) {
    return false;
  }
  const float speed = sqrtf(vx * vx + vy * vy);
  if (speed <= 1e-5f) {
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
    return (vx * tang_x + vy * tang_y) > 0.35f * speed;
  }
  const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
  const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
  const IrVec2 e2 = ir_v2_sub(q3, q0);
  const float elen = sqrtf(e2.x * e2.x + e2.y * e2.y);
  if (elen <= 1e-5f) {
    return false;
  }
  return (vx * e2.x + vy * e2.y) > 0.35f * speed * elen;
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

void collision_find_landing(const IrMap* map, uint8_t target_floor,
                            uint8_t old_floor, float exit_x, float exit_y,
                            float dir_x, float dir_y, float radius,
                            bool avoid_reverse_stairs,
                            float* out_x, float* out_y) {
  if (out_x == NULL || out_y == NULL) {
    return;
  }
  *out_x = exit_x;
  *out_y = exit_y;
  if (map == NULL) {
    return;
  }
  find_landing(map, target_floor, old_floor, exit_x, exit_y,
               dir_x, dir_y, radius, avoid_reverse_stairs, out_x, out_y);
}

static void apply_stair_transition(const IrMap* map, IrPlayer* player,
                                   const IrStair* st) {
  const uint8_t old_floor = player->floor_id;
  /* Stair floor transitions preserve Grace's exact absolute (x, y), heading,
     and velocity so she walks seamlessly across the floor boundary. Only
     resolve a tiny wall graze on the target floor, with a last-resort
     clearance search centered on her current position (never the distant
     exit_x/exit_y teleport point). */
  float lx = player->x;
  float ly = player->y;
  if (!collision_circle_clear(map, st->target_floor_id, lx, ly,
                              player->radius, 0.0f)) {
    (void)collision_resolve_circle(map, st->target_floor_id, &lx, &ly,
                                   player->radius, NULL, NULL);
  }
  if (!collision_circle_clear(map, st->target_floor_id, lx, ly,
                              player->radius, 0.0f)) {
    find_landing(map, st->target_floor_id, old_floor, lx, ly,
                 st->exit_dir_x, st->exit_dir_y, player->radius, true,
                 &lx, &ly);
  }
  player->floor_id = st->target_floor_id;
  player->x = lx;
  player->y = ly;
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

static bool try_transition(const IrMap* map, IrPlayer* player,
                           int32_t allowed_stair_id,
                           int32_t allowed_portal_id) {
  if (player->transition_cooldown > 0.0f) {
    return false;
  }
  int best_stair = -1;
  float best_align = -2.0f;
  const float speed = sqrtf(player->vx * player->vx + player->vy * player->vy);
  if (allowed_stair_id != -2) {
    for (uint32_t i = 0; i < map->stair_count; ++i) {
      const IrStair* st = &map->stairs[i];
      if (allowed_stair_id >= 0 && (int32_t)st->id != allowed_stair_id) {
        continue;
      }
      if (st->floor_id != player->floor_id ||
          st->target_floor_id == player->floor_id ||
          st->target_floor_id >= map->floor_count) {
        continue;
      }
      if (!stair_trigger_moving(map, st, player->x, player->y,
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
  }
  if (best_stair >= 0) {
    apply_stair_transition(map, player, &map->stairs[best_stair]);
    return true;
  }

  if (player->portal_latch || allowed_portal_id == -2) {
    return false;
  }
  int best_portal = -1;
  float best_d2 = 0.0f;
  for (uint32_t i = 0; i < map->portal_count; ++i) {
    const IrPortal* p = &map->portals[i];
    if (allowed_portal_id >= 0 && (int32_t)p->id != allowed_portal_id) {
      continue;
    }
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

void collision_move_player_ex(const IrMap* map, IrPlayer* player, float dt,
                              int32_t allowed_stair_id,
                              int32_t allowed_portal_id,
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
    if (try_transition(map, player, allowed_stair_id, allowed_portal_id)) {
      if (out_floor_changed != NULL) {
        *out_floor_changed = true;
      }
      return;
    }
    (void)collision_resolve_circle(map, player->floor_id, &player->x, &player->y,
                                   player->radius, &player->vx, &player->vy);
  }
}

void collision_move_player(const IrMap* map, IrPlayer* player, float dt,
                           bool* out_floor_changed) {
  collision_move_player_ex(map, player, dt, -1, -1, out_floor_changed);
}
