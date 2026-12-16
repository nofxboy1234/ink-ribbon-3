#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "collision.h"
#include "math2d.h"
#include "nav.h"

#define NAV_INF 1.0e30f
#define NAV_SMOOTH_DS_FACTOR 0.26f
#define NAV_FILLET_RADIUS_FACTOR 2.2f
#define NAV_FILLET_INSET_FACTOR 2.20f
#define NAV_CLAMP_STEP_MIN 0.35f
#define NAV_CLAMP_RING_STEP_FACTOR 0.12f
#define NAV_CLAMP_ANGLES 24
#define NAV_MAX_TRANSITIONS 64
#define NAV_MAX_RAW_LEG 4096
#define NAV_MAX_SAFE_POINTS 16384

typedef struct NavPortal {
  float lx;
  float ly;
  float rx;
  float ry;
} NavPortal;

typedef struct NavTransition {
  uint8_t kind;
  uint8_t src_floor;
  uint8_t dst_floor;
  uint8_t reserved;
  int16_t ref;
} NavTransition;

typedef struct NavQueryCtx {
  uint32_t gen;
  uint32_t seen[IR_NAV_MAX_TRIS];
  float g_score[IR_NAV_MAX_TRIS];
  float f_score[IR_NAV_MAX_TRIS];
  int32_t parent[IR_NAV_MAX_TRIS];
  int8_t parent_edge[IR_NAV_MAX_TRIS];
  int32_t heap_pos[IR_NAV_MAX_TRIS];
  int32_t heap[IR_NAV_MAX_TRIS];
  int32_t heap_size;
  int32_t corridor[IR_NAV_MAX_TRIS];
  int8_t corridor_edge[IR_NAV_MAX_TRIS];
  int32_t corridor_len;
  int32_t corridor_rev[IR_NAV_MAX_TRIS];
} NavQueryCtx;

static NavQueryCtx g_nav;
static NavPortal g_ports[IR_NAV_MAX_TRIS + 2];
static IrRoutePoint g_funnel_path[NAV_MAX_RAW_LEG];
static IrRoutePoint g_safe_raw[NAV_MAX_SAFE_POINTS];
static IrRoutePoint g_safe_pass[NAV_MAX_SAFE_POINTS];
static IrRoutePoint g_smooth_dense[IR_ROUTE_MAX_SMOOTH_POINTS];
static IrRoutePoint g_dense_clear[IR_ROUTE_MAX_SMOOTH_POINTS];

static float wrap_pi(float a) {
  while (a > IR_PI) {
    a -= 2.0f * IR_PI;
  }
  while (a < -IR_PI) {
    a += 2.0f * IR_PI;
  }
  return a;
}


static float cross2(float ax, float ay, float bx, float by) {
  return ax * by - ay * bx;
}

static float triarea2(float ax, float ay, float bx, float by,
                      float cx, float cy) {
  return cross2(bx - ax, by - ay, cx - ax, cy - ay);
}

static bool nearly_equal_point(float ax, float ay, float bx, float by) {
  const float dx = ax - bx;
  const float dy = ay - by;
  return dx * dx + dy * dy <= 1.0e-8f;
}

static bool point_in_tri(const IrMap* map, const IrNavTri* tri,
                         float x, float y) {
  const IrNavVert* va = &map->nav_verts[tri->v[0]];
  const IrNavVert* vb = &map->nav_verts[tri->v[1]];
  const IrNavVert* vc = &map->nav_verts[tri->v[2]];
  const float d1 = triarea2(va->x, va->y, vb->x, vb->y, x, y);
  const float d2 = triarea2(vb->x, vb->y, vc->x, vc->y, x, y);
  const float d3 = triarea2(vc->x, vc->y, va->x, va->y, x, y);
  const bool has_neg = (d1 < -1.0e-4f) || (d2 < -1.0e-4f) || (d3 < -1.0e-4f);
  const bool has_pos = (d1 > 1.0e-4f) || (d2 > 1.0e-4f) || (d3 > 1.0e-4f);
  return !(has_neg && has_pos);
}

static bool nav_point_inside(const IrMap* map, uint8_t floor_id,
                             float x, float y, int32_t* out_tri) {
  if (map == NULL || floor_id >= map->floor_count) {
    return false;
  }
  for (uint32_t i = 0; i < map->nav_tri_count; ++i) {
    const IrNavTri* tri = &map->nav_tris[i];
    if (tri->floor_id != floor_id) {
      continue;
    }
    if (point_in_tri(map, tri, x, y)) {
      if (out_tri != NULL) {
        *out_tri = (int32_t)i;
      }
      return true;
    }
  }
  return false;
}

static bool point_clear_margin(const IrMap* map, uint8_t floor_id,
                               float x, float y, float radius, float margin) {
  return collision_circle_clear(map, floor_id, x, y, radius, margin);
}

bool nav_find_triangle(const IrMap* map, uint8_t floor_id,
                       float x, float y, float radius,
                       int32_t* out_tri, float* out_x, float* out_y) {
  if (out_tri != NULL) {
    *out_tri = -1;
  }
  if (out_x != NULL) {
    *out_x = x;
  }
  if (out_y != NULL) {
    *out_y = y;
  }
  if (map == NULL || floor_id >= map->floor_count ||
      map->nav_tri_count == 0 || map->nav_tri_count > IR_NAV_MAX_TRIS) {
    return false;
  }
  const float eff_radius = radius > 0.0f ? radius : 0.1f;
  const float margin = eff_radius * 0.06f;
  const float tolerance = eff_radius * IR_NAV_CLAMP_TOLERANCE_FACTOR + 2.0f;
  const float tol2 = tolerance * tolerance;

  int32_t tri_index = -1;
  const bool inside = nav_point_inside(map, floor_id, x, y, &tri_index);
  if (inside) {
    if (point_clear_margin(map, floor_id, x, y, eff_radius, margin)) {
      if (out_tri != NULL) {
        *out_tri = tri_index;
      }
      return true;
    }
    /* Fast path for clicks near a wall: resolve the circle into the room. */
    float rx = x;
    float ry = y;
    if (collision_resolve_circle(map, floor_id, &rx, &ry,
                                 eff_radius + margin, NULL, NULL)) {
      int32_t rtri = -1;
      const float ddx = rx - x;
      const float ddy = ry - y;
      if (ddx * ddx + ddy * ddy <= tol2 &&
          nav_point_inside(map, floor_id, rx, ry, &rtri) &&
          point_clear_margin(map, floor_id, rx, ry, eff_radius, margin)) {
        if (out_tri != NULL) {
          *out_tri = rtri;
        }
        if (out_x != NULL) {
          *out_x = rx;
        }
        if (out_y != NULL) {
          *out_y = ry;
        }
        return true;
      }
    }
  }

  float step = eff_radius * NAV_CLAMP_RING_STEP_FACTOR;
  if (step < NAV_CLAMP_STEP_MIN) {
    step = NAV_CLAMP_STEP_MIN;
  }
  const int max_rings = (int)ceilf(tolerance / step);
  const float angle_step = 2.0f * IR_PI / (float)NAV_CLAMP_ANGLES;
  for (int ring = 1; ring <= max_rings; ++ring) {
    const float dist = step * (float)ring;
    if (dist > tolerance) {
      break;
    }
    for (int ai = 0; ai < NAV_CLAMP_ANGLES; ++ai) {
      float angle = angle_step * (float)ai;
      if ((ring & 1) != 0) {
        angle += angle_step * 0.5f;
      }
      const float cx = x + cosf(angle) * dist;
      const float cy = y + sinf(angle) * dist;
      int32_t ct = -1;
      if (!nav_point_inside(map, floor_id, cx, cy, &ct)) {
        continue;
      }
      if (!point_clear_margin(map, floor_id, cx, cy, eff_radius, margin)) {
        continue;
      }
      if (out_tri != NULL) {
        *out_tri = ct;
      }
      if (out_x != NULL) {
        *out_x = cx;
      }
      if (out_y != NULL) {
        *out_y = cy;
      }
      return true;
    }
  }
  return false;
}

static uint32_t nav_next_generation(void) {
  g_nav.gen += 1u;
  if (g_nav.gen == 0u) {
    memset(g_nav.seen, 0, sizeof(g_nav.seen));
    g_nav.gen = 1u;
  }
  return g_nav.gen;
}

static float tri_cx(const IrMap* map, int32_t tri_index) {
  const IrNavTri* t = &map->nav_tris[tri_index];
  return (map->nav_verts[t->v[0]].x + map->nav_verts[t->v[1]].x +
          map->nav_verts[t->v[2]].x) / 3.0f;
}

static float tri_cy(const IrMap* map, int32_t tri_index) {
  const IrNavTri* t = &map->nav_tris[tri_index];
  return (map->nav_verts[t->v[0]].y + map->nav_verts[t->v[1]].y +
          map->nav_verts[t->v[2]].y) / 3.0f;
}

static float point_seg_dist2f(float px, float py, float ax, float ay,
                              float bx, float by) {
  const float abx = bx - ax;
  const float aby = by - ay;
  const float len2 = abx * abx + aby * aby;
  if (len2 <= 1.0e-12f) {
    const float dx = px - ax;
    const float dy = py - ay;
    return dx * dx + dy * dy;
  }
  float t = ((px - ax) * abx + (py - ay) * aby) / len2;
  if (t < 0.0f) {
    t = 0.0f;
  } else if (t > 1.0f) {
    t = 1.0f;
  }
  const float qx = ax + abx * t;
  const float qy = ay + aby * t;
  const float dx = px - qx;
  const float dy = py - qy;
  return dx * dx + dy * dy;
}

static float heuristic_cost(const IrMap* map, int32_t tri_index,
                            uint8_t goal_floor, float gx, float gy) {
  const IrNavTri* tri = &map->nav_tris[tri_index];
  if (tri->floor_id != goal_floor) {
    return 0.0f;
  }
  if (point_in_tri(map, tri, gx, gy)) {
    return 0.0f;
  }
  const IrNavVert* va = &map->nav_verts[tri->v[0]];
  const IrNavVert* vb = &map->nav_verts[tri->v[1]];
  const IrNavVert* vc = &map->nav_verts[tri->v[2]];
  float d2 = point_seg_dist2f(gx, gy, va->x, va->y, vb->x, vb->y);
  const float d2b = point_seg_dist2f(gx, gy, vb->x, vb->y, vc->x, vc->y);
  const float d2c = point_seg_dist2f(gx, gy, vc->x, vc->y, va->x, va->y);
  if (d2b < d2) {
    d2 = d2b;
  }
  if (d2c < d2) {
    d2 = d2c;
  }
  return sqrtf(d2);
}

static bool edge_cost(const IrMap* map, int32_t tri_index, int edge,
                      bool same_floor_only, float* out_cost) {
  const IrNavTri* tri = &map->nav_tris[tri_index];
  const int32_t nb = (int32_t)tri->neighbor[edge];
  if (nb < 0 || nb >= (int32_t)map->nav_tri_count) {
    return false;
  }
  const IrNavTri* next = &map->nav_tris[nb];
  const uint8_t kind = tri->edge_kind[edge];
  if (same_floor_only && next->floor_id != tri->floor_id) {
    return false;
  }
  float cost = 0.0f;
  switch (kind) {
    case EDGE_OPEN: {
      if (next->floor_id == tri->floor_id) {
        const float dx = tri_cx(map, tri_index) - tri_cx(map, nb);
        const float dy = tri_cy(map, tri_index) - tri_cy(map, nb);
        cost = sqrtf(dx * dx + dy * dy);
      }
      break;
    }
    case EDGE_DOOR: {
      const int16_t ref = tri->edge_ref[edge];
      if (ref < 0 || (uint32_t)ref >= map->door_count) {
        return false;
      }
      if (map->doors[ref].color == DOOR_RED) {
        return false;
      }
      if (next->floor_id == tri->floor_id) {
        const float dx = tri_cx(map, tri_index) - tri_cx(map, nb);
        const float dy = tri_cy(map, tri_index) - tri_cy(map, nb);
        cost = sqrtf(dx * dx + dy * dy);
      }
      break;
    }
    case EDGE_STAIR_PORTAL: {
      const int16_t ref = tri->edge_ref[edge];
      if (ref < 0 || (uint32_t)ref >= map->stair_count) {
        return false;
      }
      cost = map->stairs[ref].travel_cost;
      if (!(cost > 0.0f)) {
        cost = 1.0f;
      }
      break;
    }
    case EDGE_VERTICAL_PORTAL: {
      const int16_t ref = tri->edge_ref[edge];
      if (ref < 0 || (uint32_t)ref >= map->portal_count) {
        return false;
      }
      cost = map->portals[ref].travel_cost;
      if (!(cost > 0.0f)) {
        cost = 1.0f;
      }
      break;
    }
    default:
      return false;
  }
  if (cost < 0.0f) {
    cost = 0.0f;
  }
  *out_cost = cost;
  return true;
}

static void heap_swap(int32_t a, int32_t b) {
  const int32_t ta = g_nav.heap[a];
  const int32_t tb = g_nav.heap[b];
  g_nav.heap[a] = tb;
  g_nav.heap[b] = ta;
  g_nav.heap_pos[tb] = a;
  g_nav.heap_pos[ta] = b;
}

static void heap_sift_up(int32_t pos) {
  while (pos > 0) {
    const int32_t parent = (pos - 1) >> 1;
    const int32_t node = g_nav.heap[pos];
    const int32_t pnode = g_nav.heap[parent];
    if (g_nav.f_score[pnode] <= g_nav.f_score[node]) {
      break;
    }
    heap_swap(pos, parent);
    pos = parent;
  }
}

static void heap_sift_down(int32_t pos) {
  for (;;) {
    const int32_t left = pos * 2 + 1;
    const int32_t right = left + 1;
    int32_t smallest = pos;
    if (left < g_nav.heap_size &&
        g_nav.f_score[g_nav.heap[left]] < g_nav.f_score[g_nav.heap[smallest]]) {
      smallest = left;
    }
    if (right < g_nav.heap_size &&
        g_nav.f_score[g_nav.heap[right]] < g_nav.f_score[g_nav.heap[smallest]]) {
      smallest = right;
    }
    if (smallest == pos) {
      break;
    }
    heap_swap(pos, smallest);
    pos = smallest;
  }
}

static void heap_push(int32_t tri_index) {
  if (g_nav.heap_size >= (int32_t)IR_NAV_MAX_TRIS) {
    return;
  }
  const int32_t pos = g_nav.heap_size;
  g_nav.heap[pos] = tri_index;
  g_nav.heap_pos[tri_index] = pos;
  g_nav.heap_size += 1;
  heap_sift_up(pos);
}

static void heap_decrease(int32_t tri_index) {
  const int32_t pos = g_nav.heap_pos[tri_index];
  if (pos >= 0) {
    heap_sift_up(pos);
  } else {
    heap_push(tri_index);
  }
}

static int32_t heap_pop(void) {
  if (g_nav.heap_size <= 0) {
    return -1;
  }
  const int32_t result = g_nav.heap[0];
  g_nav.heap_pos[result] = -1;
  g_nav.heap_size -= 1;
  if (g_nav.heap_size > 0) {
    g_nav.heap[0] = g_nav.heap[g_nav.heap_size];
    g_nav.heap_pos[g_nav.heap[0]] = 0;
    heap_sift_down(0);
  }
  return result;
}

static NavResult astar_triangles(const IrMap* map, int32_t start_tri,
                                 int32_t goal_tri, uint8_t goal_floor,
                                 float goal_x, float goal_y,
                                 bool same_floor_only) {
  if (start_tri < 0 || goal_tri < 0 ||
      start_tri >= (int32_t)map->nav_tri_count ||
      goal_tri >= (int32_t)map->nav_tri_count) {
    return NAV_INVALID_POINT;
  }
  const uint32_t gen = nav_next_generation();
  g_nav.heap_size = 0;
  g_nav.corridor_len = 0;
  g_nav.seen[start_tri] = gen;
  g_nav.g_score[start_tri] = 0.0f;
  g_nav.f_score[start_tri] =
      heuristic_cost(map, start_tri, goal_floor, goal_x, goal_y);
  g_nav.parent[start_tri] = -1;
  g_nav.parent_edge[start_tri] = -1;
  g_nav.heap_pos[start_tri] = -1;
  heap_push(start_tri);

  bool found = false;
  int32_t found_tri = -1;
  while (g_nav.heap_size > 0) {
    const int32_t cur = heap_pop();
    if (cur < 0) {
      break;
    }
    if (cur == goal_tri) {
      found = true;
      found_tri = cur;
      break;
    }
    const float cur_g = g_nav.g_score[cur];
    for (int k = 0; k < 3; ++k) {
      const int32_t nb = (int32_t)map->nav_tris[cur].neighbor[k];
      if (nb < 0) {
        continue;
      }
      float cost = 0.0f;
      if (!edge_cost(map, cur, k, same_floor_only, &cost)) {
        continue;
      }
      const float new_g = cur_g + cost;
      if (g_nav.seen[nb] != gen) {
        g_nav.seen[nb] = gen;
        g_nav.g_score[nb] = new_g;
        g_nav.f_score[nb] =
            new_g + heuristic_cost(map, nb, goal_floor, goal_x, goal_y);
        g_nav.parent[nb] = cur;
        g_nav.parent_edge[nb] = (int8_t)k;
        g_nav.heap_pos[nb] = -1;
        heap_push(nb);
      } else if (new_g + 1.0e-4f < g_nav.g_score[nb]) {
        g_nav.g_score[nb] = new_g;
        g_nav.f_score[nb] =
            new_g + heuristic_cost(map, nb, goal_floor, goal_x, goal_y);
        g_nav.parent[nb] = cur;
        g_nav.parent_edge[nb] = (int8_t)k;
        heap_decrease(nb);
      }
    }
  }
  if (!found) {
    return NAV_UNREACHABLE;
  }

  int32_t n = 0;
  int32_t t = found_tri;
  while (t >= 0 && n < (int32_t)IR_NAV_MAX_TRIS) {
    g_nav.corridor_rev[n] = t;
    n += 1;
    if (t == start_tri) {
      break;
    }
    t = g_nav.parent[t];
  }
  if (n <= 0 || g_nav.corridor_rev[n - 1] != start_tri) {
    return NAV_UNREACHABLE;
  }
  for (int32_t i = 0; i < n; ++i) {
    g_nav.corridor[i] = g_nav.corridor_rev[n - 1 - i];
  }
  g_nav.corridor_len = n;
  for (int32_t i = 0; i < n; ++i) {
    if (i + 1 < n) {
      g_nav.corridor_edge[i] = g_nav.parent_edge[g_nav.corridor[i + 1]];
    } else {
      g_nav.corridor_edge[i] = -1;
    }
  }
  return NAV_OK;
}

NavResult nav_astar_query(const IrMap* map,
                          uint8_t start_floor, float start_x, float start_y,
                          uint8_t goal_floor, float goal_x, float goal_y,
                          float player_radius) {
  if (map == NULL || map->nav_tri_count == 0 ||
      map->nav_tri_count > IR_NAV_MAX_TRIS) {
    return NAV_INVALID_POINT;
  }
  int32_t start_tri = -1;
  int32_t goal_tri = -1;
  float sx = start_x;
  float sy = start_y;
  float gx = goal_x;
  float gy = goal_y;
  if (!nav_find_triangle(map, start_floor, start_x, start_y, player_radius,
                         &start_tri, &sx, &sy)) {
    return NAV_INVALID_POINT;
  }
  if (!nav_find_triangle(map, goal_floor, goal_x, goal_y, player_radius,
                         &goal_tri, &gx, &gy)) {
    return NAV_INVALID_POINT;
  }
  return astar_triangles(map, start_tri, goal_tri, goal_floor, gx, gy, false);
}

int32_t nav_debug_corridor_count(void) {
  return g_nav.corridor_len;
}

int32_t nav_debug_corridor_tri(int32_t index) {
  if (index < 0 || index >= g_nav.corridor_len) {
    return -1;
  }
  return g_nav.corridor[index];
}

int8_t nav_debug_corridor_edge(int32_t index) {
  if (index < 0 || index >= g_nav.corridor_len) {
    return -1;
  }
  return g_nav.corridor_edge[index];
}

static int funnel_string_pull(const NavPortal* ports, int port_count,
                              IrRoutePoint* out, int max_out) {
  if (port_count <= 0 || out == NULL || max_out <= 0) {
    return 0;
  }
  float apex_x = ports[0].lx;
  float apex_y = ports[0].ly;
  float left_x = apex_x;
  float left_y = apex_y;
  float right_x = apex_x;
  float right_y = apex_y;
  int apex_index = 0;
  int left_index = 0;
  int right_index = 0;
  int count = 0;
  out[count].x = apex_x;
  out[count].y = apex_y;
  count += 1;

  for (int i = 1; i < port_count; ++i) {
    const float lx = ports[i].lx;
    const float ly = ports[i].ly;
    const float rx = ports[i].rx;
    const float ry = ports[i].ry;

    if (triarea2(apex_x, apex_y, right_x, right_y, rx, ry) <= 0.0f) {
      if (nearly_equal_point(apex_x, apex_y, right_x, right_y) ||
          triarea2(apex_x, apex_y, left_x, left_y, rx, ry) > 0.0f) {
        right_x = rx;
        right_y = ry;
        right_index = i;
      } else {
        if (count < max_out) {
          out[count].x = left_x;
          out[count].y = left_y;
          count += 1;
        }
        apex_x = left_x;
        apex_y = left_y;
        apex_index = left_index;
        left_x = apex_x;
        left_y = apex_y;
        right_x = apex_x;
        right_y = apex_y;
        left_index = apex_index;
        right_index = apex_index;
        i = apex_index;
        continue;
      }
    }
    if (triarea2(apex_x, apex_y, left_x, left_y, lx, ly) >= 0.0f) {
      if (nearly_equal_point(apex_x, apex_y, left_x, left_y) ||
          triarea2(apex_x, apex_y, right_x, right_y, lx, ly) < 0.0f) {
        left_x = lx;
        left_y = ly;
        left_index = i;
      } else {
        if (count < max_out) {
          out[count].x = right_x;
          out[count].y = right_y;
          count += 1;
        }
        apex_x = right_x;
        apex_y = right_y;
        apex_index = right_index;
        left_x = apex_x;
        left_y = apex_y;
        right_x = apex_x;
        right_y = apex_y;
        left_index = apex_index;
        right_index = apex_index;
        i = apex_index;
      }
    }
  }
  const float end_x = ports[port_count - 1].lx;
  const float end_y = ports[port_count - 1].ly;
  if (!nearly_equal_point(out[count - 1].x, out[count - 1].y, end_x, end_y)) {
    if (count < max_out) {
      out[count].x = end_x;
      out[count].y = end_y;
      count += 1;
    }
  }
  return count;
}

static bool segments_proper_intersect(float ax, float ay, float bx, float by,
                                      float cx, float cy, float dx, float dy) {
  const float d1 = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  const float d2 = (bx - ax) * (dy - ay) - (by - ay) * (dx - ax);
  const float d3 = (dx - cx) * (ay - cy) - (dy - cy) * (ax - cx);
  const float d4 = (dx - cx) * (by - cy) - (dy - cy) * (bx - cx);
  return ((d1 > 0.0f && d2 < 0.0f) || (d1 < 0.0f && d2 > 0.0f)) &&
         ((d3 > 0.0f && d4 < 0.0f) || (d3 < 0.0f && d4 > 0.0f));
}


static bool build_funnel_portals(const IrMap* map, float start_x, float start_y,
                                 float goal_x, float goal_y, float inset) {
  const int32_t clen = g_nav.corridor_len;
  if (clen <= 0 || clen + 2 > (int32_t)(IR_NAV_MAX_TRIS + 2)) {
    return false;
  }
  g_ports[0].lx = start_x;
  g_ports[0].ly = start_y;
  g_ports[0].rx = start_x;
  g_ports[0].ry = start_y;
  for (int32_t i = 0; i + 1 < clen; ++i) {
    const IrNavTri* tri = &map->nav_tris[g_nav.corridor[i]];
    const int k = (int)g_nav.corridor_edge[i];
    if (k < 0 || k > 2) {
      return false;
    }
    const IrNavVert* va = &map->nav_verts[tri->v[k]];
    const IrNavVert* vb = &map->nav_verts[tri->v[(k + 1) % 3]];
    /* CCW triangle: interior is left of a->b; crossing outward puts a right. */
    float lx = va->x;
    float ly = va->y;
    float rx = vb->x;
    float ry = vb->y;
    const float dx = rx - lx;
    const float dy = ry - ly;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len > 1.0e-4f) {
      float frac = inset / len;
      if (frac > 0.45f) {
        frac = 0.45f;
      }
      if (frac < 0.0f) {
        frac = 0.0f;
      }
      const float nlx = lx + dx * frac;
      const float nly = ly + dy * frac;
      const float nrx = rx - dx * frac;
      const float nry = ry - dy * frac;
      lx = nlx;
      ly = nly;
      rx = nrx;
      ry = nry;
    }
    g_ports[i + 1].lx = lx;
    g_ports[i + 1].ly = ly;
    g_ports[i + 1].rx = rx;
    g_ports[i + 1].ry = ry;
  }
  const int32_t last = clen;
  g_ports[last].lx = goal_x;
  g_ports[last].ly = goal_y;
  g_ports[last].rx = goal_x;
  g_ports[last].ry = goal_y;
  return true;
}

static void route_append_point(IrRoutePoint* out, int* count, int max_out,
                               float x, float y) {
  if (*count > 0 &&
      nearly_equal_point(out[*count - 1].x, out[*count - 1].y, x, y)) {
    return;
  }
  if (*count < max_out) {
    out[*count].x = x;
    out[*count].y = y;
    *count += 1;
  }
}

static bool segment_is_clear_with_step(const IrMap* map, uint8_t floor_id,
                                       float radius, float margin,
                                       float ax, float ay, float bx, float by,
                                       float step) {
  const float dx = bx - ax;
  const float dy = by - ay;
  const float len = hypotf(dx, dy);
  if (step < 0.25f) {
    step = 0.25f;
  }
  int n = (int)ceilf(len / step);
  if (n < 1) {
    n = 1;
  }
  if (n > 2048) {
    n = 2048;
  }
  for (int i = 0; i <= n; ++i) {
    const float t = (float)i / (float)n;
    const float px = ax + dx * t;
    const float py = ay + dy * t;
    if (!point_clear_margin(map, floor_id, px, py, radius, margin)) {
      return false;
    }
  }
  return true;
}


static bool nearest_solid_segment(const IrMap* map, uint8_t floor_id,
                                  float px, float py, float* ax, float* ay,
                                  float* bx, float* by) {
  float best = 1.0e30f;
  bool found = false;
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id != floor_id) {
      continue;
    }
    const float d2 = point_seg_dist2f(px, py, w->x0, w->y0, w->x1, w->y1);
    if (d2 < best) {
      best = d2;
      *ax = w->x0;
      *ay = w->y0;
      *bx = w->x1;
      *by = w->y1;
      found = true;
    }
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* s = &map->shutters[i];
    if (s->floor_id != floor_id) {
      continue;
    }
    const float d2 = point_seg_dist2f(px, py, s->x0, s->y0, s->x1, s->y1);
    if (d2 < best) {
      best = d2;
      *ax = s->x0;
      *ay = s->y0;
      *bx = s->x1;
      *by = s->y1;
      found = true;
    }
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != floor_id || d->color != DOOR_RED) {
      continue;
    }
    const float d2 = point_seg_dist2f(px, py, d->x0, d->y0, d->x1, d->y1);
    if (d2 < best) {
      best = d2;
      *ax = d->x0;
      *ay = d->y0;
      *bx = d->x1;
      *by = d->y1;
      found = true;
    }
  }
  return found;
}

static bool biased_push_point(const IrMap* map, uint8_t floor_id,
                              float radius, float margin, float x, float y,
                              float ref_x, float ref_y, float* out_x,
                              float* out_y) {
  if (point_clear_margin(map, floor_id, x, y, radius, margin)) {
    *out_x = x;
    *out_y = y;
    return true;
  }
  float ax = 0.0f;
  float ay = 0.0f;
  float bx = 0.0f;
  float by = 0.0f;
  if (nearest_solid_segment(map, floor_id, x, y, &ax, &ay, &bx, &by)) {
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len2 = dx * dx + dy * dy;
    if (len2 > 1.0e-8f) {
      float t = ((x - ax) * dx + (y - ay) * dy) / len2;
      if (t < 0.0f) {
        t = 0.0f;
      } else if (t > 1.0f) {
        t = 1.0f;
      }
      const float cx = ax + dx * t;
      const float cy = ay + dy * t;
      const bool at_start = t <= 0.001f;
      const bool at_end = t >= 0.999f;
      if (at_start || at_end) {
        const float ex = at_start ? ax : bx;
        const float ey = at_start ? ay : by;
        float dir_x = x - ex;
        float dir_y = y - ey;
        float dlen = hypotf(dir_x, dir_y);
        if (dlen > 1.0e-4f) {
          dir_x /= dlen;
          dir_y /= dlen;
        } else {
          const float rdx = ref_x - ex;
          const float rdy = ref_y - ey;
          dlen = hypotf(rdx, rdy);
          if (dlen > 1.0e-4f) {
            dir_x = rdx / dlen;
            dir_y = rdy / dlen;
          } else {
            dir_x = 0.0f;
            dir_y = -1.0f;
          }
        }
        float qx = ex + dir_x * (radius + margin + 0.05f);
        float qy = ey + dir_y * (radius + margin + 0.05f);
        if (!point_clear_margin(map, floor_id, qx, qy, radius, margin)) {
          collision_resolve_circle(map, floor_id, &qx, &qy,
                                   radius + margin + 0.05f, NULL, NULL);
        }
        if (point_clear_margin(map, floor_id, qx, qy, radius, margin)) {
          *out_x = qx;
          *out_y = qy;
          return true;
        }
      }
      const float ref_side = dx * (ref_y - ay) - dy * (ref_x - ax);
      const float p_side = dx * (y - ay) - dy * (x - ax);
      float side = ref_side;
      if (fabsf(side) <= 1.0e-4f) {
        side = p_side;
      }
      if (fabsf(side) <= 1.0e-4f) {
        side = 1.0f;
      }
      const float sign = side > 0.0f ? 1.0f : -1.0f;
      const float len = sqrtf(len2);
      const float nx = -dy / len * sign;
      const float ny = dx / len * sign;
      float qx = cx + nx * (radius + margin + 0.05f);
      float qy = cy + ny * (radius + margin + 0.05f);
      if (!point_clear_margin(map, floor_id, qx, qy, radius, margin)) {
        collision_resolve_circle(map, floor_id, &qx, &qy,
                                 radius + margin + 0.05f, NULL, NULL);
      }
      if (point_clear_margin(map, floor_id, qx, qy, radius, margin)) {
        *out_x = qx;
        *out_y = qy;
        return true;
      }
    }
  }
  float qx = x;
  float qy = y;
  collision_resolve_circle(map, floor_id, &qx, &qy, radius + margin + 0.05f,
                           NULL, NULL);
  if (point_clear_margin(map, floor_id, qx, qy, radius, margin)) {
    *out_x = qx;
    *out_y = qy;
    return true;
  }
  return false;
}

static bool nearest_clear_point(const IrMap* map, uint8_t floor_id,
                                float radius, float margin, float x, float y,
                                float* out_x, float* out_y) {
  if (point_clear_margin(map, floor_id, x, y, radius, margin)) {
    *out_x = x;
    *out_y = y;
    return true;
  }
  const float step = radius * 0.16f > 0.25f ? radius * 0.16f : 0.25f;
  const int max_rings = (int)ceilf((radius * 2.5f) / step);
  for (int ring = 1; ring <= max_rings; ++ring) {
    const float dist = step * (float)ring;
    for (int ai = 0; ai < 16; ++ai) {
      const float angle = (float)ai * (2.0f * IR_PI / 16.0f);
      const float cx = x + cosf(angle) * dist;
      const float cy = y + sinf(angle) * dist;
      if (point_clear_margin(map, floor_id, cx, cy, radius, margin)) {
        *out_x = cx;
        *out_y = cy;
        return true;
      }
    }
  }
  return false;
}

typedef struct FilletGeom {
  float radius;
  float cx;
  float cy;
  float t0x;
  float t0y;
  float t1x;
  float t1y;
  float a0;
  float sweep;
  bool valid;
} FilletGeom;

static bool compute_fillet(float px, float py, float cx0, float cy0,
                           float nx, float ny, float radius,
                           FilletGeom* out) {
  out->valid = false;
  if (!(radius > 1.0e-4f)) {
    return false;
  }
  float upx = px - cx0;
  float upy = py - cy0;
  float unx = nx - cx0;
  float uny = ny - cy0;
  const float lp = sqrtf(upx * upx + upy * upy);
  const float ln = sqrtf(unx * unx + uny * uny);
  if (lp <= 1.0e-5f || ln <= 1.0e-5f) {
    return false;
  }
  upx /= lp;
  upy /= lp;
  unx /= ln;
  uny /= ln;
  float dot = upx * unx + upy * uny;
  if (dot > 0.999999f) {
    dot = 0.999999f;
  } else if (dot < -0.999999f) {
    dot = -0.999999f;
  }
  const float theta = acosf(dot);
  if (theta < 0.06f || theta > IR_PI - 0.02f) {
    return false;
  }
  const float sin_half = sinf(theta * 0.5f);
  const float tan_half = tanf(theta * 0.5f);
  if (sin_half < 1.0e-4f || tan_half < 1.0e-4f) {
    return false;
  }
  const float tdist = radius / tan_half;
  const float t0x = cx0 + upx * tdist;
  const float t0y = cy0 + upy * tdist;
  const float t1x = cx0 + unx * tdist;
  const float t1y = cy0 + uny * tdist;
  float bx = upx + unx;
  float by = upy + uny;
  const float blen = sqrtf(bx * bx + by * by);
  if (blen <= 1.0e-5f) {
    return false;
  }
  bx /= blen;
  by /= blen;
  const float cdist = radius / sin_half;
  const float fcx = cx0 + bx * cdist;
  const float fcy = cy0 + by * cdist;
  const float a0 = atan2f(t0y - fcy, t0x - fcx);
  const float a1 = atan2f(t1y - fcy, t1x - fcx);
  const float sweep = wrap_pi(a1 - a0);
  out->radius = radius;
  out->cx = fcx;
  out->cy = fcy;
  out->t0x = t0x;
  out->t0y = t0y;
  out->t1x = t1x;
  out->t1y = t1y;
  out->a0 = a0;
  out->sweep = sweep;
  out->valid = true;
  return true;
}

static bool arc_is_clear(const IrMap* map, uint8_t floor_id, float player_radius,
                         const FilletGeom* f) {
  if (!f->valid) {
    return false;
  }
  const float arc_len = fabsf(f->sweep) * f->radius;
  float step = player_radius * 0.10f;
  if (step < 0.2f) {
    step = 0.2f;
  }
  int n = (int)ceilf(arc_len / step);
  if (n < 4) {
    n = 4;
  }
  if (n > 256) {
    n = 256;
  }
  const float margin = player_radius * 0.10f;
  for (int i = 0; i <= n; ++i) {
    const float t = (float)i / (float)n;
    const float angle = f->a0 + f->sweep * t;
    const float px = f->cx + cosf(angle) * f->radius;
    const float py = f->cy + sinf(angle) * f->radius;
    if (!collision_circle_clear(map, floor_id, px, py, player_radius, margin)) {
      return false;
    }
  }
  return true;
}

static bool compute_clear_fillet(const IrMap* map, uint8_t floor_id,
                                 float player_radius,
                                 float px, float py, float cx0, float cy0,
                                 float nx, float ny, float desired_radius,
                                 FilletGeom* out) {
  float upx = px - cx0;
  float upy = py - cy0;
  float unx = nx - cx0;
  float uny = ny - cy0;
  const float lp = sqrtf(upx * upx + upy * upy);
  const float ln = sqrtf(unx * unx + uny * uny);
  if (lp <= 1.0e-5f || ln <= 1.0e-5f) {
    return false;
  }
  upx /= lp;
  upy /= lp;
  unx /= ln;
  uny /= ln;
  float dot = upx * unx + upy * uny;
  if (dot > 0.999999f) {
    dot = 0.999999f;
  } else if (dot < -0.999999f) {
    dot = -0.999999f;
  }
  const float theta = acosf(dot);
  if (theta < 0.06f || theta > IR_PI - 0.02f) {
    return false;
  }
  const float max_t = 0.45f * ir_minf(lp, ln);
  const float max_radius = max_t * tanf(theta * 0.5f);
  float r_hi = ir_minf(desired_radius, max_radius);
  if (r_hi <= 1.0e-3f) {
    return false;
  }
  FilletGeom geom;
  if (compute_fillet(px, py, cx0, cy0, nx, ny, r_hi, &geom) &&
      arc_is_clear(map, floor_id, player_radius, &geom)) {
    *out = geom;
    return true;
  }
  float lo = 0.0f;
  float hi = r_hi;
  bool found = false;
  FilletGeom best;
  for (int iter = 0; iter < 16; ++iter) {
    const float mid = (lo + hi) * 0.5f;
    if (mid <= 1.0e-4f) {
      break;
    }
    FilletGeom g;
    if (compute_fillet(px, py, cx0, cy0, nx, ny, mid, &g) &&
        arc_is_clear(map, floor_id, player_radius, &g)) {
      lo = mid;
      best = g;
      found = true;
    } else {
      hi = mid;
    }
  }
  if (found && best.valid) {
    *out = best;
    return true;
  }
  return false;
}

static bool build_dense_smooth(const IrMap* map, uint8_t floor_id,
                               float player_radius, const IrRoutePoint* pts,
                               int count, int* out_dense_count) {
  *out_dense_count = 0;
  if (count <= 0) {
    return false;
  }
  int dn = 0;
  g_smooth_dense[dn++] = pts[0];
  const float ds = NAV_SMOOTH_DS_FACTOR * player_radius;
  for (int i = 1; i + 1 < count; ++i) {
    const float px = pts[i - 1].x;
    const float py = pts[i - 1].y;
    const float cx0 = pts[i].x;
    const float cy0 = pts[i].y;
    const float nx = pts[i + 1].x;
    const float ny = pts[i + 1].y;
    FilletGeom f;
    const float desired = NAV_FILLET_RADIUS_FACTOR * player_radius;
    if (compute_clear_fillet(map, floor_id, player_radius, px, py, cx0, cy0,
                             nx, ny, desired, &f) && f.valid) {
      route_append_point(g_smooth_dense, &dn, IR_ROUTE_MAX_SMOOTH_POINTS,
                         f.t0x, f.t0y);
      const float arc_len = fabsf(f.sweep) * f.radius;
      float step = ds * 0.30f;
      if (step < 0.25f) {
        step = 0.25f;
      }
      int steps = (int)ceilf(arc_len / step);
      if (steps < 4) {
        steps = 4;
      }
      if (steps > 512) {
        steps = 512;
      }
      for (int k = 1; k <= steps; ++k) {
        const float t = (float)k / (float)steps;
        const float angle = f.a0 + f.sweep * t;
        const float ax = f.cx + cosf(angle) * f.radius;
        const float ay = f.cy + sinf(angle) * f.radius;
        route_append_point(g_smooth_dense, &dn, IR_ROUTE_MAX_SMOOTH_POINTS,
                           ax, ay);
      }
    } else {
      route_append_point(g_smooth_dense, &dn, IR_ROUTE_MAX_SMOOTH_POINTS,
                         cx0, cy0);
    }
  }
  if (count >= 2) {
    route_append_point(g_smooth_dense, &dn, IR_ROUTE_MAX_SMOOTH_POINTS,
                       pts[count - 1].x, pts[count - 1].y);
  }
  *out_dense_count = dn;
  return dn > 0;
}

static bool path_crosses_solid(const IrMap* map, uint8_t floor_id, float ax,
                               float ay, float bx, float by);
static bool segment_is_clear_with_step(const IrMap* map, uint8_t floor_id,
                                       float radius, float margin, float ax,
                                       float ay, float bx, float by,
                                       float step);

static bool resample_uniform(const IrMap* map, uint8_t floor_id,
                             float player_radius, const IrRoutePoint* dense,
                             int dense_count, IrRoutePoint* out, int max_out,
                             int* out_count, float* out_length) {
  *out_count = 0;
  *out_length = 0.0f;
  if (dense_count <= 0 || max_out <= 0) {
    return false;
  }
  const float ds = NAV_SMOOTH_DS_FACTOR * player_radius;
  int n = 0;
  float total = 0.0f;
  for (int i = 0; i < dense_count; ++i) {
    if (i == 0) {
      if (n >= max_out) {
        return false;
      }
      out[n++] = dense[0];
      continue;
    }
    const float ax = dense[i - 1].x;
    const float ay = dense[i - 1].y;
    const float bx = dense[i].x;
    const float by = dense[i].y;
    const float seg_len = hypotf(bx - ax, by - ay);
    if (seg_len <= 1.0e-7f) {
      continue;
    }
    total += seg_len;
    int intervals = (int)ceilf(seg_len / ds);
    if (intervals < 1) {
      intervals = 1;
    }
    /* Preserve every dense vertex and check each emitted point/segment. */
    for (int k = 1; k <= intervals; ++k) {
      const float t = (float)k / (float)intervals;
      const float px = ax + (bx - ax) * t;
      const float py = ay + (by - ay) * t;
      if (!collision_circle_clear(map, floor_id, px, py, player_radius,
                                  player_radius * 0.02f)) {
        return false;
      }
      if (n >= max_out) {
        return false;
      }
      out[n].x = px;
      out[n].y = py;
      n += 1;
    }
  }
  if (n <= 0) {
    return false;
  }
  for (int i = 1; i < n; ++i) {
    if (path_crosses_solid(map, floor_id, out[i - 1].x, out[i - 1].y,
                           out[i].x, out[i].y) ||
        !segment_is_clear_with_step(map, floor_id, player_radius,
                                    player_radius * 0.02f,
                                    out[i - 1].x, out[i - 1].y,
                                    out[i].x, out[i].y,
                                    player_radius * 0.10f)) {
      return false;
    }
  }
  *out_count = n;
  *out_length = total;
  return true;
}

static int resample_linear_plain(const IrRoutePoint* input, int count,
                                 float step, IrRoutePoint* out, int max_out) {
  if (count <= 0 || max_out <= 0) {
    return 0;
  }
  if (count == 1) {
    out[0] = input[0];
    return 1;
  }
  float total = 0.0f;
  for (int i = 1; i < count; ++i) {
    total += hypotf(input[i].x - input[i - 1].x,
                    input[i].y - input[i - 1].y);
  }
  if (total <= 1.0e-4f) {
    out[0] = input[0];
    return 1;
  }
  int intervals = (int)ceilf(total / step);
  if (intervals < 1) {
    intervals = 1;
  }
  if (intervals + 1 > max_out) {
    intervals = max_out - 1;
  }
  const float spacing = total / (float)intervals;
  int seg = 1;
  float seg_start = 0.0f;
  float seg_len = hypotf(input[1].x - input[0].x,
                         input[1].y - input[0].y);
  for (int j = 0; j <= intervals; ++j) {
    const float s = spacing * (float)j;
    while (seg < count - 1 && s > seg_start + seg_len + 1.0e-5f) {
      seg_start += seg_len;
      seg += 1;
      seg_len = hypotf(input[seg].x - input[seg - 1].x,
                       input[seg].y - input[seg - 1].y);
    }
    float t = 0.0f;
    if (seg_len > 1.0e-8f) {
      t = (s - seg_start) / seg_len;
    }
    if (t < 0.0f) {
      t = 0.0f;
    } else if (t > 1.0f) {
      t = 1.0f;
    }
    out[j].x = input[seg - 1].x + (input[seg].x - input[seg - 1].x) * t;
    out[j].y = input[seg - 1].y + (input[seg].y - input[seg - 1].y) * t;
  }
  out[intervals] = input[count - 1];
  return intervals + 1;
}

static bool path_crosses_solid(const IrMap* map, uint8_t floor_id, float ax,
                               float ay, float bx, float by) {
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id == floor_id &&
        segments_proper_intersect(ax, ay, bx, by, w->x0, w->y0, w->x1,
                                  w->y1)) {
      return true;
    }
  }
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* s = &map->shutters[i];
    if (s->floor_id == floor_id &&
        segments_proper_intersect(ax, ay, bx, by, s->x0, s->y0, s->x1,
                                  s->y1)) {
      return true;
    }
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id == floor_id && d->color == DOOR_RED &&
        segments_proper_intersect(ax, ay, bx, by, d->x0, d->y0, d->x1,
                                  d->y1)) {
      return true;
    }
  }
  return false;
}

static bool dense_path_valid(const IrMap* map, uint8_t floor_id, float radius,
                             const IrRoutePoint* pts, int count) {
  if (count <= 0) {
    return false;
  }
  for (int i = 0; i < count; ++i) {
    if (!collision_circle_clear(map, floor_id, pts[i].x, pts[i].y, radius,
                                radius * 0.02f)) {
      return false;
    }
  }
  for (int i = 1; i < count; ++i) {
    if (path_crosses_solid(map, floor_id, pts[i - 1].x, pts[i - 1].y,
                           pts[i].x, pts[i].y)) {
      return false;
    }
    if (!segment_is_clear_with_step(map, floor_id, radius, radius * 0.02f,
                                    pts[i - 1].x, pts[i - 1].y, pts[i].x,
                                    pts[i].y, radius * 0.10f)) {
      return false;
    }
  }
  return true;
}


static bool smooth_raw_polyline(const IrMap* map, uint8_t floor_id,
                                float player_radius,
                                const IrRoutePoint* raw, int raw_count,
                                IrRoutePoint* dest, int max_dest,
                                int* out_count, float* out_length) {
  if (raw_count <= 0) {
    return false;
  }
  int raw_n = 0;
  for (int i = 0; i < raw_count; ++i) {
    route_append_point(g_safe_raw, &raw_n, NAV_MAX_SAFE_POINTS, raw[i].x,
                       raw[i].y);
  }
  if (raw_n <= 0) {
    return false;
  }
  int dense_n = 0;
  if (build_dense_smooth(map, floor_id, player_radius, g_safe_raw, raw_n,
                         &dense_n) &&
      dense_n > 1 &&
      dense_path_valid(map, floor_id, player_radius, g_smooth_dense,
                       dense_n)) {
    if (resample_uniform(map, floor_id, player_radius, g_smooth_dense,
                         dense_n, dest, max_dest, out_count, out_length)) {
      return true;
    }
  }
  const float ds = NAV_SMOOTH_DS_FACTOR * player_radius;
  const int sampled_n = resample_linear_plain(g_safe_raw, raw_n, ds,
                                              g_safe_pass,
                                              NAV_MAX_SAFE_POINTS);
  if (sampled_n <= 0) {
    return false;
  }
  int work_n = sampled_n;
  for (int pass = 0; pass < 3; ++pass) {
    int pushed_n = 0;
    float ref_x = g_safe_pass[0].x;
    float ref_y = g_safe_pass[0].y;
    for (int i = 0; i < work_n; ++i) {
      float x = g_safe_pass[i].x;
      float y = g_safe_pass[i].y;
      if (!collision_circle_clear(map, floor_id, x, y, player_radius,
                                  player_radius * 0.10f)) {
        if (!biased_push_point(map, floor_id, player_radius,
                               player_radius * 0.10f, x, y, ref_x, ref_y,
                               &x, &y)) {
          if (!nearest_clear_point(map, floor_id, player_radius,
                                   player_radius * 0.02f, x, y, &x, &y)) {
            if (!nav_find_triangle(map, floor_id, x, y, player_radius, NULL,
                                   &x, &y)) {
              return false;
            }
          }
        }
      }
      if (pushed_n >= IR_ROUTE_MAX_SMOOTH_POINTS) {
        return false;
      }
      g_dense_clear[pushed_n].x = x;
      g_dense_clear[pushed_n].y = y;
      pushed_n += 1;
      ref_x = x;
      ref_y = y;
    }
    work_n = resample_linear_plain(g_dense_clear, pushed_n, ds, g_safe_pass,
                                   NAV_MAX_SAFE_POINTS);
    if (work_n <= 0) {
      return false;
    }
  }
  float ref_x = g_safe_pass[0].x;
  float ref_y = g_safe_pass[0].y;
  for (int i = 0; i < work_n; ++i) {
    float x = g_safe_pass[i].x;
    float y = g_safe_pass[i].y;
    if (!collision_circle_clear(map, floor_id, x, y, player_radius,
                                player_radius * 0.10f)) {
      if (!biased_push_point(map, floor_id, player_radius,
                             player_radius * 0.10f, x, y, ref_x, ref_y,
                             &x, &y)) {
        if (!nearest_clear_point(map, floor_id, player_radius,
                                 player_radius * 0.02f, x, y, &x, &y)) {
          if (!nav_find_triangle(map, floor_id, x, y, player_radius, NULL,
                                 &x, &y)) {
            return false;
          }
        }
      }
      g_safe_pass[i].x = x;
      g_safe_pass[i].y = y;
    }
    ref_x = g_safe_pass[i].x;
    ref_y = g_safe_pass[i].y;
  }
  const float max_gap = 3.0f * player_radius;
  int src_n = work_n;
  for (int i = 0; i < src_n; ++i) {
    g_smooth_dense[i] = g_safe_pass[i];
  }
  int final_n = 0;
  for (int pass = 0; pass < 10; ++pass) {
    int out_n = 0;
    route_append_point(g_dense_clear, &out_n, IR_ROUTE_MAX_SMOOTH_POINTS,
                       g_smooth_dense[0].x, g_smooth_dense[0].y);
    bool split = false;
    for (int i = 1; i < src_n; ++i) {
      float bx = g_smooth_dense[i].x;
      float by = g_smooth_dense[i].y;
      const float ax = g_dense_clear[out_n - 1].x;
      const float ay = g_dense_clear[out_n - 1].y;
      if (!collision_circle_clear(map, floor_id, bx, by, player_radius,
                                  player_radius * 0.08f)) {
        float nx = bx;
        float ny = by;
        if (!biased_push_point(map, floor_id, player_radius,
                               player_radius * 0.08f, bx, by, ax, ay,
                               &nx, &ny)) {
          if (!nearest_clear_point(map, floor_id, player_radius,
                                   player_radius * 0.08f, bx, by, &nx, &ny)) {
            nx = bx;
            ny = by;
          }
        }
        bx = nx;
        by = ny;
        g_smooth_dense[i].x = bx;
        g_smooth_dense[i].y = by;
      }
      const float sl = hypotf(bx - ax, by - ay);
      if (sl > max_gap && out_n < IR_ROUTE_MAX_SMOOTH_POINTS - 2) {
        float mx = (ax + bx) * 0.5f;
        float my = (ay + by) * 0.5f;
        if (!collision_circle_clear(map, floor_id, mx, my, player_radius,
                                    player_radius * 0.08f)) {
          float nx = mx;
          float ny = my;
          if (!biased_push_point(map, floor_id, player_radius,
                                 player_radius * 0.08f, mx, my, ax, ay,
                                 &nx, &ny)) {
            if (!nearest_clear_point(map, floor_id, player_radius,
                                     player_radius * 0.08f, mx, my,
                                     &nx, &ny)) {
              nx = mx;
              ny = my;
            }
          }
          mx = nx;
          my = ny;
        }
        route_append_point(g_dense_clear, &out_n,
                           IR_ROUTE_MAX_SMOOTH_POINTS, mx, my);
        split = true;
      }
      route_append_point(g_dense_clear, &out_n, IR_ROUTE_MAX_SMOOTH_POINTS,
                         bx, by);
    }
    final_n = out_n;
    for (int i = 0; i < final_n; ++i) {
      g_smooth_dense[i] = g_dense_clear[i];
    }
    src_n = final_n;
    if (!split) {
      break;
    }
  }
  if (final_n <= 0 || final_n > max_dest) {
    return false;
  }
  float length = 0.0f;
  for (int i = 0; i < final_n; ++i) {
    dest[i] = g_smooth_dense[i];
    if (i > 0) {
      length += hypotf(g_smooth_dense[i].x - g_smooth_dense[i - 1].x,
                       g_smooth_dense[i].y - g_smooth_dense[i - 1].y);
    }
  }
  *out_count = final_n;
  *out_length = length;
  return true;
}

static bool stair_center_point(const IrStair* st, float t, float* out_x,
                               float* out_y) {
  if (st->shape == STAIR_CURVED_ARC) {
    const float rm = (st->arc_inner_r + st->arc_outer_r) * 0.5f;
    const float angle = st->arc_angle_start +
                        (st->arc_angle_end - st->arc_angle_start) * t;
    *out_x = st->arc_cx + cosf(angle) * rm;
    *out_y = st->arc_cy + sinf(angle) * rm;
    return true;
  }
  const float ex = (st->quad_x[0] + st->quad_x[1]) * 0.5f;
  const float ey = (st->quad_y[0] + st->quad_y[1]) * 0.5f;
  const float xx = (st->quad_x[2] + st->quad_x[3]) * 0.5f;
  const float xy = (st->quad_y[2] + st->quad_y[3]) * 0.5f;
  *out_x = ex + (xx - ex) * t;
  *out_y = ey + (xy - ey) * t;
  return true;
}

static bool stair_approach_info(const IrMap* map, uint8_t floor_id,
                                const IrStair* st, float radius,
                                float* out_ax, float* out_ay,
                                float* out_tx, float* out_ty) {
  const float margin = radius * 0.06f;
  float chosen_t = -1.0f;
  float chosen_x = 0.0f;
  float chosen_y = 0.0f;
  for (int ti = 98; ti >= 50; --ti) {
    const float t = (float)ti / 100.0f;
    float px = 0.0f;
    float py = 0.0f;
    (void)stair_center_point(st, t, &px, &py);
    if (!point_clear_margin(map, floor_id, px, py, radius, margin)) {
      continue;
    }
    if (!nav_point_inside(map, floor_id, px, py, NULL)) {
      continue;
    }
    chosen_t = t;
    chosen_x = px;
    chosen_y = py;
    break;
  }
  if (chosen_t < 0.0f) {
    /* Fall back to the lower part of the flight; trigger steering handles the
       final approach. */
    for (int ti = 84; ti >= 20; --ti) {
      const float t = (float)ti / 100.0f;
      float px = 0.0f;
      float py = 0.0f;
      (void)stair_center_point(st, t, &px, &py);
      if (point_clear_margin(map, floor_id, px, py, radius, margin) &&
          nav_point_inside(map, floor_id, px, py, NULL)) {
        chosen_t = t;
        chosen_x = px;
        chosen_y = py;
        break;
      }
    }
  }
  if (chosen_t < 0.0f) {
    return false;
  }
  float trig_x = chosen_x;
  float trig_y = chosen_y;
  if (chosen_t < 0.85f) {
    (void)stair_center_point(st, 0.90f, &trig_x, &trig_y);
  }
  *out_ax = chosen_x;
  *out_ay = chosen_y;
  *out_tx = trig_x;
  *out_ty = trig_y;
  return true;
}

static NavResult build_floor_leg(const IrMap* map, uint8_t floor_id,
                                 float start_x, float start_y,
                                 float goal_x, float goal_y,
                                 float player_radius,
                                 uint8_t target_floor_id,
                                 uint8_t transition_kind,
                                 uint16_t transition_id,
                                 float landing_x, float landing_y,
                                 float trigger_x, float trigger_y,
                                 int32_t waypoint_index,
                                 bool ends_at_waypoint,
                                 IrRoute* route) {
  int32_t start_tri = -1;
  int32_t goal_tri = -1;
  float sx = start_x;
  float sy = start_y;
  float gx = goal_x;
  float gy = goal_y;
  if (!nav_find_triangle(map, floor_id, start_x, start_y, player_radius,
                         &start_tri, &sx, &sy)) {
    return NAV_INVALID_POINT;
  }
  if (!nav_find_triangle(map, floor_id, goal_x, goal_y, player_radius,
                         &goal_tri, &gx, &gy)) {
    return NAV_INVALID_POINT;
  }
  NavResult res = astar_triangles(map, start_tri, goal_tri, floor_id, gx, gy,
                                  true);
  int raw_count = 0;
  if (res == NAV_OK) {
    const float inset = player_radius * NAV_FILLET_INSET_FACTOR;
    if (build_funnel_portals(map, sx, sy, gx, gy, inset)) {
      raw_count = funnel_string_pull(g_ports, g_nav.corridor_len + 1,
                                     g_funnel_path, NAV_MAX_RAW_LEG);
    }
  }
  if (raw_count <= 0) {
    /* The physical stair/portal approach can live in a navmesh sub-island
       that is only linked through the portal. Fall back to a direct connector
       which the collision-verified smoother will offset around obstacles. */
    g_funnel_path[0].x = sx;
    g_funnel_path[0].y = sy;
    g_funnel_path[1].x = gx;
    g_funnel_path[1].y = gy;
    raw_count = 2;
  }
  if (route->raw_count + raw_count > IR_ROUTE_MAX_RAW_POINTS ||
      route->leg_count >= IR_ROUTE_MAX_LEGS) {
    return NAV_UNREACHABLE;
  }
  const int raw_offset = route->raw_count;
  for (int i = 0; i < raw_count; ++i) {
    route->raw[raw_offset + i] = g_funnel_path[i];
  }
  const int remaining_smooth = IR_ROUTE_MAX_SMOOTH_POINTS - route->smooth_count;
  if (remaining_smooth <= 1) {
    return NAV_UNREACHABLE;
  }
  int smooth_count = 0;
  float leg_length = 0.0f;
  if (!smooth_raw_polyline(map, floor_id, player_radius,
                           g_funnel_path, raw_count,
                           &route->smooth[route->smooth_count],
                           remaining_smooth, &smooth_count, &leg_length)) {
    return NAV_UNREACHABLE;
  }
  if (smooth_count <= 0) {
    return NAV_UNREACHABLE;
  }
  IrRouteLeg* leg = &route->legs[route->leg_count];
  memset(leg, 0, sizeof(*leg));
  leg->floor_id = floor_id;
  leg->target_floor_id = target_floor_id;
  leg->transition_kind = transition_kind;
  leg->transition_id = transition_id;
  leg->raw_offset = (uint16_t)raw_offset;
  leg->raw_count = (uint16_t)raw_count;
  leg->smooth_offset = (uint16_t)route->smooth_count;
  leg->smooth_count = (uint16_t)smooth_count;
  leg->landing_x = landing_x;
  leg->landing_y = landing_y;
  leg->approach_x = gx;
  leg->approach_y = gy;
  leg->trigger_x = trigger_x;
  leg->trigger_y = trigger_y;
  leg->length = leg_length;
  leg->waypoint_index = waypoint_index;
  leg->ends_at_waypoint = ends_at_waypoint;
  route->raw_count += raw_count;
  route->smooth_count += smooth_count;
  route->leg_count += 1;
  return NAV_OK;
}

void nav_route_reset(IrRoute* route) {
  if (route == NULL) {
    return;
  }
  route->leg_count = 0;
  route->raw_count = 0;
  route->smooth_count = 0;
  route->blocked_count = 0;
  route->valid = false;
  route->reachable = false;
  route->result = NAV_OK;
}

static void append_blocked(IrRoute* route, uint8_t from_floor,
                           uint8_t to_floor, float x0, float y0,
                           float x1, float y1, int32_t waypoint_index,
                           IrBlockedLeg* out_blocked) {
  IrBlockedLeg bl;
  bl.valid = true;
  bl.from_floor = from_floor;
  bl.to_floor = to_floor;
  bl.waypoint_index = waypoint_index;
  bl.x0 = x0;
  bl.y0 = y0;
  bl.x1 = x1;
  bl.y1 = y1;
  if (out_blocked != NULL) {
    *out_blocked = bl;
  }
  if (route->blocked_count < IR_NAV_MAX_WAYPOINTS) {
    route->blocked[route->blocked_count] = bl;
    route->blocked_count += 1;
  }
}

NavResult nav_route_append_pair(const IrMap* map,
                                uint8_t start_floor, float start_x, float start_y,
                                uint8_t goal_floor, float goal_x, float goal_y,
                                float player_radius, int32_t waypoint_index,
                                IrRoute* route, IrBlockedLeg* out_blocked) {
  if (out_blocked != NULL) {
    memset(out_blocked, 0, sizeof(*out_blocked));
  }
  if (map == NULL || route == NULL) {
    return NAV_INVALID_POINT;
  }
  const int32_t saved_leg_count = route->leg_count;
  const int32_t saved_raw_count = route->raw_count;
  const int32_t saved_smooth_count = route->smooth_count;

  int32_t start_tri = -1;
  int32_t goal_tri = -1;
  float sx = start_x;
  float sy = start_y;
  float gx = goal_x;
  float gy = goal_y;
  if (!nav_find_triangle(map, start_floor, start_x, start_y, player_radius,
                         &start_tri, &sx, &sy) ||
      !nav_find_triangle(map, goal_floor, goal_x, goal_y, player_radius,
                         &goal_tri, &gx, &gy)) {
    const NavResult res = NAV_INVALID_POINT;
    append_blocked(route, start_floor, goal_floor, start_x, start_y,
                   goal_x, goal_y, waypoint_index, out_blocked);
    return res;
  }

  uint8_t cur_floor = start_floor;
  float cur_x = sx;
  float cur_y = sy;
  NavResult leg_res = NAV_OK;
  for (int iter = 0; iter < 32; ++iter) {
    int32_t cur_tri = -1;
    int32_t local_goal_tri = -1;
    float ctx = cur_x;
    float cty = cur_y;
    float ltx = gx;
    float lty = gy;
    if (!nav_find_triangle(map, cur_floor, cur_x, cur_y, player_radius,
                           &cur_tri, &ctx, &cty) ||
        !nav_find_triangle(map, goal_floor, gx, gy, player_radius,
                           &local_goal_tri, &ltx, &lty)) {
      leg_res = NAV_INVALID_POINT;
      break;
    }
    cur_x = ctx;
    cur_y = cty;
    NavResult qres = astar_triangles(map, cur_tri, local_goal_tri,
                                     goal_floor, ltx, lty, false);
    if (qres != NAV_OK) {
      leg_res = qres;
      break;
    }
    NavTransition tr;
    memset(&tr, 0, sizeof(tr));
    bool have_transition = false;
    for (int32_t i = 0; i + 1 < g_nav.corridor_len; ++i) {
      const int32_t tri_index = g_nav.corridor[i];
      const int edge = (int)g_nav.corridor_edge[i];
      if (edge < 0 || edge > 2) {
        continue;
      }
      const IrNavTri* tri = &map->nav_tris[tri_index];
      const uint8_t kind = tri->edge_kind[edge];
      if (kind != EDGE_STAIR_PORTAL && kind != EDGE_VERTICAL_PORTAL) {
        continue;
      }
      const IrNavTri* next = &map->nav_tris[g_nav.corridor[i + 1]];
      tr.kind = kind;
      tr.src_floor = tri->floor_id;
      tr.dst_floor = next->floor_id;
      tr.ref = tri->edge_ref[edge];
      have_transition = true;
      break;
    }
    if (!have_transition) {
      leg_res = build_floor_leg(map, cur_floor, cur_x, cur_y, gx, gy,
                                player_radius, goal_floor,
                                IR_ROUTE_TRANS_NONE, 0xFFFFu, gx, gy, gx,
                                gy, waypoint_index, true, route);
      break;
    }
    if (tr.src_floor != cur_floor) {
      leg_res = NAV_UNREACHABLE;
      break;
    }
    uint8_t target_floor = tr.dst_floor;
    uint8_t trans_kind = IR_ROUTE_TRANS_NONE;
    uint16_t trans_id = 0xFFFFu;
    float approach_x = 0.0f;
    float approach_y = 0.0f;
    float trigger_x = 0.0f;
    float trigger_y = 0.0f;
    float landing_x = 0.0f;
    float landing_y = 0.0f;
    if (tr.kind == EDGE_STAIR_PORTAL) {
      if (tr.ref < 0 || (uint32_t)tr.ref >= map->stair_count) {
        leg_res = NAV_UNREACHABLE;
        break;
      }
      const IrStair* st = &map->stairs[tr.ref];
      if (st->floor_id != cur_floor) {
        leg_res = NAV_UNREACHABLE;
        break;
      }
      target_floor = st->target_floor_id;
      trans_kind = IR_ROUTE_TRANS_STAIR;
      trans_id = (uint16_t)tr.ref;
      if (!stair_approach_info(map, cur_floor, st, player_radius,
                               &approach_x, &approach_y,
                               &trigger_x, &trigger_y)) {
        leg_res = NAV_UNREACHABLE;
        break;
      }
      collision_find_landing(map, target_floor, cur_floor,
                             st->exit_x, st->exit_y,
                             st->exit_dir_x, st->exit_dir_y,
                             player_radius, true, &landing_x, &landing_y);
    } else if (tr.kind == EDGE_VERTICAL_PORTAL) {
      if (tr.ref < 0 || (uint32_t)tr.ref >= map->portal_count) {
        leg_res = NAV_UNREACHABLE;
        break;
      }
      const IrPortal* portal = &map->portals[tr.ref];
      if (portal->floor_id != cur_floor) {
        leg_res = NAV_UNREACHABLE;
        break;
      }
      target_floor = portal->target_floor_id;
      trans_kind = IR_ROUTE_TRANS_PORTAL;
      trans_id = (uint16_t)tr.ref;
      approach_x = portal->x;
      approach_y = portal->y;
      trigger_x = portal->x;
      trigger_y = portal->y;
      collision_find_landing(map, target_floor, cur_floor,
                             portal->exit_x, portal->exit_y,
                             portal->exit_dir_x, portal->exit_dir_y,
                             player_radius, false, &landing_x, &landing_y);
    } else {
      leg_res = NAV_UNREACHABLE;
      break;
    }
    leg_res = build_floor_leg(map, cur_floor, cur_x, cur_y,
                              approach_x, approach_y, player_radius,
                              target_floor, trans_kind, trans_id,
                              landing_x, landing_y, trigger_x, trigger_y,
                              -1, false, route);
    if (leg_res != NAV_OK) {
      break;
    }
    cur_floor = target_floor;
    if (!nav_find_triangle(map, target_floor, landing_x, landing_y,
                           player_radius, NULL, &cur_x, &cur_y)) {
      leg_res = NAV_INVALID_POINT;
      break;
    }
    if (iter == 31) {
      leg_res = NAV_UNREACHABLE;
    }
  }
  if (leg_res != NAV_OK) {
    route->leg_count = saved_leg_count;
    route->raw_count = saved_raw_count;
    route->smooth_count = saved_smooth_count;
    append_blocked(route, start_floor, goal_floor, start_x, start_y,
                   goal_x, goal_y, waypoint_index, out_blocked);
    return leg_res;
  }
  return NAV_OK;
}

NavResult nav_route_build_single(const IrMap* map,
                                 uint8_t start_floor, float start_x, float start_y,
                                 uint8_t goal_floor, float goal_x, float goal_y,
                                 float player_radius, IrRoute* route) {
  if (route == NULL) {
    return NAV_INVALID_POINT;
  }
  nav_route_reset(route);
  IrBlockedLeg blocked;
  NavResult res = nav_route_append_pair(map, start_floor, start_x, start_y,
                                        goal_floor, goal_x, goal_y,
                                        player_radius, 0, route, &blocked);
  route->result = res;
  route->valid = (res == NAV_OK && route->leg_count > 0);
  route->reachable = route->valid && route->blocked_count == 0;
  return res;
}
