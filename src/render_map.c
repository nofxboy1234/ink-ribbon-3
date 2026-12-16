#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "sokol_time.h"
#include "fontstash.h"
#include "sokol_fontstash.h"

#include "camera.h"
#include "item_atlas.h"
#include "items.h"
#include "math2d.h"
#include "re9_assets.h"
#include "render_map.h"
#include "theme.h"

#define IR_LABEL_MIN_PX 10
#define IR_LABEL_MAX_PX 30
#define IR_LABEL_MAX_CHARS 128
#define IR_LABEL_MAX_LINES 6

typedef struct MapStroke {
  const IrMap* map;
  const IrCamera* camera;
  const AppState* app;
  uint32_t floor_id;
  float pixels_per_world;
  float wall_px;
  float door_px;
  float stair_rail_px;
  float stair_tread_px;
  float portal_px;
  float tick_px;
} MapStroke;

static void set_color(IrRgba c) {
  sgl_c4f((float)c.r / 255.0f, (float)c.g / 255.0f,
          (float)c.b / 255.0f, (float)c.a / 255.0f);
}

static void emit_quad_xy(float ax, float ay, float bx, float by,
                         float cx, float cy, float dx, float dy, IrRgba color) {
  set_color(color);
  sgl_v2f(ax, ay);
  sgl_v2f(bx, by);
  sgl_v2f(cx, cy);
  sgl_v2f(ax, ay);
  sgl_v2f(cx, cy);
  sgl_v2f(dx, dy);
}

static void emit_screen_segment_ext(const MapStroke* stroke,
                                    float x0, float y0, float x1, float y1,
                                    float thickness_px,
                                    float extend_start, float extend_end,
                                    IrRgba color) {
  (void)stroke;
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1e-6f || thickness_px <= 0.0f) {
    return;
  }
  const float ux = dx / len;
  const float uy = dy / len;
  const float nx = -uy * thickness_px * 0.5f;
  const float ny = ux * thickness_px * 0.5f;
  const float esx = ux * extend_start;
  const float esy = uy * extend_start;
  const float eex = ux * extend_end;
  const float eey = uy * extend_end;
  const float ax = x0 - esx + nx;
  const float ay = y0 - esy + ny;
  const float bx = x1 + eex + nx;
  const float by = y1 + eey + ny;
  const float cx = x1 + eex - nx;
  const float cy = y1 + eey - ny;
  const float dxx = x0 - esx - nx;
  const float dyy = y0 - esy - ny;
  emit_quad_xy(ax, ay, bx, by, cx, cy, dxx, dyy, color);
}

static void emit_screen_segment(const MapStroke* stroke,
                                float x0, float y0, float x1, float y1,
                                float thickness_px, float extend_px,
                                IrRgba color) {
  emit_screen_segment_ext(stroke, x0, y0, x1, y1, thickness_px,
                          extend_px, extend_px, color);
}

static void emit_world_segment_ext(const MapStroke* stroke,
                                   float wx0, float wy0, float wx1, float wy1,
                                   float thickness_px,
                                   float extend_start, float extend_end,
                                   IrRgba color) {
  float sx0 = 0.0f;
  float sy0 = 0.0f;
  float sx1 = 0.0f;
  float sy1 = 0.0f;
  camera_world_to_screen(stroke->camera, wx0, wy0, &sx0, &sy0);
  camera_world_to_screen(stroke->camera, wx1, wy1, &sx1, &sy1);
  emit_screen_segment_ext(stroke, sx0, sy0, sx1, sy1, thickness_px,
                          extend_start, extend_end, color);
}

static void emit_world_segment(const MapStroke* stroke,
                               float wx0, float wy0, float wx1, float wy1,
                               float thickness_px, float extend_px,
                               IrRgba color) {
  emit_world_segment_ext(stroke, wx0, wy0, wx1, wy1, thickness_px,
                         extend_px, extend_px, color);
}

static void emit_screen_disc(float cx, float cy, float radius_px,
                             IrRgba color, int segments) {
  if (radius_px <= 0.0f || segments < 3) {
    return;
  }
  set_color(color);
  for (int i = 0; i < segments; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segments);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segments);
    sgl_v2f(cx, cy);
    sgl_v2f(cx + cosf(a0) * radius_px, cy + sinf(a0) * radius_px);
    sgl_v2f(cx + cosf(a1) * radius_px, cy + sinf(a1) * radius_px);
  }
}

static void str_append(char* dst, size_t* len, size_t cap, const char* src) {
  if (dst == NULL || src == NULL || cap == 0) {
    return;
  }
  while (*src != '\0' && *len + 1 < cap) {
    dst[*len] = *src;
    *len += 1;
    ++src;
  }
  dst[*len] = '\0';
}

static void str_append_int(char* dst, size_t* len, size_t cap, int value) {
  char digits[16];
  int n = 0;
  if (value < 0) {
    str_append(dst, len, cap, "-");
    value = -value;
  }
  if (value == 0) {
    str_append(dst, len, cap, "0");
    return;
  }
  while (value > 0 && n < (int)sizeof(digits)) {
    digits[n] = (char)('0' + (value % 10));
    value /= 10;
    n += 1;
  }
  for (int i = n - 1; i >= 0; --i) {
    char one[2];
    one[0] = digits[i];
    one[1] = '\0';
    str_append(dst, len, cap, one);
  }
}

static IrRgba rgba_alpha(IrRgba c, uint8_t alpha) {
  const IrRgba out = { c.r, c.g, c.b, alpha };
  return out;
}

static bool door_inset_endpoints(const MapStroke* stroke, const IrDoor* door,
                                 float* ax, float* ay, float* bx, float* by) {
  const float wx0 = door->x0;
  const float wy0 = door->y0;
  const float wx1 = door->x1;
  const float wy1 = door->y1;
  const float dx = wx1 - wx0;
  const float dy = wy1 - wy0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1e-5f) {
    return false;
  }
  const float ux = dx / len;
  const float uy = dy / len;
  const float inset_px = 2.0f;
  const float max_inset_world = len * 0.35f;
  float inset_world = inset_px / stroke->pixels_per_world;
  if (inset_world > max_inset_world) {
    inset_world = max_inset_world;
  }
  *ax = wx0 + ux * inset_world;
  *ay = wy0 + uy * inset_world;
  *bx = wx1 - ux * inset_world;
  *by = wy1 - uy * inset_world;
  return true;
}

static void emit_doors(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  const bool has_re9 = re9_assets_has_floor(floor_id);
  const bool debug_open = stroke->app != NULL && stroke->app->debug_open;
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != floor_id) {
      continue;
    }
    if (has_re9 && door->color == DOOR_WHITE && !debug_open) {
      continue;
    }
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    if (!door_inset_endpoints(stroke, door, &ax, &ay, &bx, &by)) {
      continue;
    }
    IrRgba col = IR_COLOR_WHITE;
    if (door->color == DOOR_RED) {
      col = IR_COLOR_RED;
    } else if (door->color == DOOR_BLUE) {
      col = IR_COLOR_BLUE;
    }
    const float thick = has_re9 ? ir_minf(stroke->door_px, 4.5f) : stroke->door_px;
    emit_world_segment(stroke, ax, ay, bx, by, thick, 0.0f, col);
  }
}

static void emit_door_halos(const MapStroke* stroke, uint32_t floor_id) {
  if (stroke->app == NULL || !stroke->app->debug_open ||
      stroke->app->show_quit_modal) {
    return;
  }
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const bool selected = (int)i == stroke->app->selected_door_id;
    const bool hovered = (int)i == stroke->app->hovered_door_id;
    if (!selected && !hovered) {
      continue;
    }
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != floor_id) {
      continue;
    }
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    if (!door_inset_endpoints(stroke, door, &ax, &ay, &bx, &by)) {
      continue;
    }
    const IrRgba color = selected ? DRACULA_PINK : DRACULA_CYAN;
    const float halo_px = stroke->door_px + (selected ? 7.0f : 5.0f);
    emit_world_segment(stroke, ax, ay, bx, by, halo_px, 0.0f, color);
  }
}

static void emit_door_brackets(const MapStroke* stroke, uint32_t floor_id) {
  if (stroke->app == NULL || !stroke->app->debug_open ||
      stroke->app->show_quit_modal) {
    return;
  }
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const bool selected = (int)i == stroke->app->selected_door_id;
    const bool hovered = (int)i == stroke->app->hovered_door_id;
    if (!selected && !hovered) {
      continue;
    }
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != floor_id) {
      continue;
    }
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    if (!door_inset_endpoints(stroke, door, &ax, &ay, &bx, &by)) {
      continue;
    }
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len <= 1e-5f) {
      continue;
    }
    const float px = -dy / len;
    const float py = dx / len;
    const float half_len_world =
        (stroke->door_px + (selected ? 12.0f : 8.0f)) * 0.5f / stroke->pixels_per_world;
    const IrRgba color = selected ? DRACULA_PINK : DRACULA_CYAN;
    const float thick = selected ? 2.0f : 1.4f;
    emit_world_segment(stroke, ax - px * half_len_world, ay - py * half_len_world,
                       ax + px * half_len_world, ay + py * half_len_world,
                       thick, 0.0f, color);
    emit_world_segment(stroke, bx - px * half_len_world, by - py * half_len_world,
                       bx + px * half_len_world, by + py * half_len_world,
                       thick, 0.0f, color);
  }
}

/* Clip a convex polygon against the half-plane x >= bound or x <= bound. */
static int clip_poly_x(const IrVec2* in, int count, bool keep_greater, float bound,
                       IrVec2* out) {
  if (count <= 0) {
    return 0;
  }
  int out_count = 0;
  IrVec2 prev = in[count - 1];
  bool prev_in = keep_greater ? (prev.x >= bound) : (prev.x <= bound);
  for (int i = 0; i < count; ++i) {
    const IrVec2 cur = in[i];
    const bool cur_in = keep_greater ? (cur.x >= bound) : (cur.x <= bound);
    if (cur_in != prev_in) {
      const float denom = cur.x - prev.x;
      if (fabsf(denom) > 1e-9f) {
        const float t = (bound - prev.x) / denom;
        out[out_count].x = bound;
        out[out_count].y = prev.y + (cur.y - prev.y) * t;
        out_count += 1;
      }
    }
    if (cur_in && out_count < 8) {
      out[out_count] = cur;
      out_count += 1;
    }
    prev = cur;
    prev_in = cur_in;
  }
  return out_count;
}

static void emit_shutter_bar(const MapStroke* stroke, float ax, float ay,
                             float bx, float by, float bar_px) {
  const float dx = bx - ax;
  const float dy = by - ay;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1e-5f || bar_px <= 0.0f) {
    return;
  }
  const IrVec2 origin = ir_v2(ax, ay);
  const IrVec2 u = ir_v2(dx / len, dy / len);
  const IrVec2 n = ir_v2(-u.y, u.x);
  const float half = bar_px * 0.5f;

  /* Dark filled bar. */
  const IrVec2 p0 = ir_v2_add(origin, ir_v2_scale(n, -half));
  const IrVec2 p1 = ir_v2_add(ir_v2_add(origin, ir_v2_scale(u, len)),
                             ir_v2_scale(n, -half));
  const IrVec2 p2 = ir_v2_add(ir_v2_add(origin, ir_v2_scale(u, len)),
                             ir_v2_scale(n, half));
  const IrVec2 p3 = ir_v2_add(origin, ir_v2_scale(n, half));
  emit_quad_xy(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y,
               IR_COLOR_SHUTTER_BG);

  /* Parallel diagonal stripes clipped to the bar rectangle, in local (s,t). */
  const float period = 5.5f;
  const float band = period * 0.45f;
  const float d_lo = -half - period;
  const float d_hi = len + half + period;
  for (float c = d_lo; c <= d_hi; c += period) {
    IrVec2 poly[6];
    IrVec2 clipped[8];
    IrVec2 clipped2[8];
    poly[0] = ir_v2(c - half, -half);
    poly[1] = ir_v2(c + band - half, -half);
    poly[2] = ir_v2(c + band + half, half);
    poly[3] = ir_v2(c + half, half);
    int count = clip_poly_x(poly, 4, true, 0.0f, clipped);
    count = clip_poly_x(clipped, count, false, len, clipped2);
    if (count < 3) {
      continue;
    }
    IrVec2 pts[8];
    for (int i = 0; i < count && i < 8; ++i) {
      const IrVec2 local = clipped2[i];
      pts[i] = ir_v2_add(origin, ir_v2_add(ir_v2_scale(u, local.x),
                                           ir_v2_scale(n, local.y)));
    }
    set_color(IR_COLOR_SHUTTER_STRIPE);
    for (int i = 1; i + 1 < count; ++i) {
      sgl_v2f(pts[0].x, pts[0].y);
      sgl_v2f(pts[i].x, pts[i].y);
      sgl_v2f(pts[i + 1].x, pts[i + 1].y);
    }
  }

  /* Thin white end ticks across the bar. */
  const IrVec2 end_a = origin;
  const IrVec2 end_b = ir_v2_add(origin, ir_v2_scale(u, len));
  emit_screen_segment(stroke, end_a.x - n.x * half, end_a.y - n.y * half,
                      end_a.x + n.x * half, end_a.y + n.y * half,
                      stroke->tick_px, 0.0f, IR_COLOR_WHITE);
  emit_screen_segment(stroke, end_b.x - n.x * half, end_b.y - n.y * half,
                      end_b.x + n.x * half, end_b.y + n.y * half,
                      stroke->tick_px, 0.0f, IR_COLOR_WHITE);
}

static void emit_shutters(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id != floor_id) {
      continue;
    }
    float sx0 = 0.0f;
    float sy0 = 0.0f;
    float sx1 = 0.0f;
    float sy1 = 0.0f;
    camera_world_to_screen(stroke->camera, sh->x0, sh->y0, &sx0, &sy0);
    camera_world_to_screen(stroke->camera, sh->x1, sh->y1, &sx1, &sy1);
    float bar_px = sh->thickness * stroke->pixels_per_world;
    if (bar_px < 7.0f) {
      bar_px = 7.0f;
    }
    emit_shutter_bar(stroke, sx0, sy0, sx1, sy1, bar_px);
  }
}

static void emit_straight_stair(const MapStroke* stroke, const IrStair* st) {
  const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
  const IrVec2 q1 = ir_v2(st->quad_x[1], st->quad_y[1]);
  const IrVec2 q2 = ir_v2(st->quad_x[2], st->quad_y[2]);
  const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
  const float rail = stroke->stair_rail_px;
  const float tread = stroke->stair_tread_px;
  int n = (int)st->tread_count;
  if (n < 1) {
    n = 1;
  }
  for (int k = 0; k < n; ++k) {
    const float t = (n > 1) ? ((float)k / (float)(n - 1)) : 0.5f;
    const IrVec2 a = ir_v2_add(q0, ir_v2_scale(ir_v2_sub(q3, q0), t));
    const IrVec2 b = ir_v2_add(q1, ir_v2_scale(ir_v2_sub(q2, q1), t));
    emit_world_segment(stroke, a.x, a.y, b.x, b.y, tread, tread * 0.5f,
                       IR_COLOR_WHITE);
  }
  emit_world_segment(stroke, q0.x, q0.y, q3.x, q3.y, rail, rail * 0.5f,
                     IR_COLOR_WHITE);
  emit_world_segment(stroke, q1.x, q1.y, q2.x, q2.y, rail, rail * 0.5f,
                     IR_COLOR_WHITE);
}

static void emit_curved_stair(const MapStroke* stroke, const IrStair* st) {
  const float cx = st->arc_cx;
  const float cy = st->arc_cy;
  const float ri = st->arc_inner_r;
  const float ro = st->arc_outer_r;
  const float a0 = st->arc_angle_start;
  const float a1 = st->arc_angle_end;
  const float span = fabsf(a1 - a0);
  int steps = (int)ceilf(span / (IR_PI / 36.0f));
  if (steps < 24) {
    steps = 24;
  }
  if (steps > 128) {
    steps = 128;
  }
  const float rail = stroke->stair_rail_px;
  const float tread = stroke->stair_tread_px;

  int n = (int)st->tread_count;
  if (n < 1) {
    n = 1;
  }
  for (int k = 0; k < n; ++k) {
    const float t = (n > 1) ? ((float)k / (float)(n - 1)) : 0.5f;
    const float angle = a0 + (a1 - a0) * t;
    const float ca = cosf(angle);
    const float sa = sinf(angle);
    emit_world_segment(stroke, cx + ri * ca, cy + ri * sa,
                       cx + ro * ca, cy + ro * sa, tread, tread * 0.5f,
                       IR_COLOR_WHITE);
  }

  for (int i = 0; i < steps; ++i) {
    const float t0 = (float)i / (float)steps;
    const float t1 = (float)(i + 1) / (float)steps;
    const float b0 = a0 + (a1 - a0) * t0;
    const float b1 = a0 + (a1 - a0) * t1;
    const float c0 = cosf(b0);
    const float s0 = sinf(b0);
    const float c1 = cosf(b1);
    const float s1 = sinf(b1);
    emit_world_segment(stroke, cx + ri * c0, cy + ri * s0,
                       cx + ri * c1, cy + ri * s1, rail, rail * 0.5f,
                       IR_COLOR_WHITE);
    emit_world_segment(stroke, cx + ro * c0, cy + ro * s0,
                       cx + ro * c1, cy + ro * s1, rail, rail * 0.5f,
                       IR_COLOR_WHITE);
  }
}

static void emit_stairs(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->stair_count; ++i) {
    const IrStair* st = &map->stairs[i];
    if (st->floor_id != floor_id) {
      continue;
    }
    if (st->shape == STAIR_CURVED_ARC) {
      emit_curved_stair(stroke, st);
    } else {
      emit_straight_stair(stroke, st);
    }
  }
}

static void emit_portals(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->portal_count; ++i) {
    const IrPortal* p = &map->portals[i];
    if (p->floor_id != floor_id) {
      continue;
    }
    if (p->portal_kind != PORTAL_LADDER) {
      continue;
    }
    const float r = p->radius > 1.0f ? p->radius : 18.0f;
    const float ang = p->icon_angle;
    const IrVec2 axis = ir_v2(-sinf(ang), cosf(ang));
    const IrVec2 side = ir_v2(cosf(ang), sinf(ang));
    const IrVec2 center = ir_v2(p->x, p->y);
    const IrVec2 rail_a = ir_v2_add(center, ir_v2_scale(side, -0.28f * r));
    const IrVec2 rail_b = ir_v2_add(center, ir_v2_scale(side, 0.28f * r));
    const IrVec2 dir = ir_v2_scale(axis, 0.78f * r);
    const IrVec2 a0 = ir_v2_sub(rail_a, dir);
    const IrVec2 a1 = ir_v2_add(rail_a, dir);
    const IrVec2 b0 = ir_v2_sub(rail_b, dir);
    const IrVec2 b1 = ir_v2_add(rail_b, dir);
    emit_world_segment(stroke, a0.x, a0.y, a1.x, a1.y, stroke->portal_px,
                       stroke->portal_px * 0.5f, IR_COLOR_WHITE);
    emit_world_segment(stroke, b0.x, b0.y, b1.x, b1.y, stroke->portal_px,
                       stroke->portal_px * 0.5f, IR_COLOR_WHITE);
    const float rung_t[4] = { -0.48f, -0.16f, 0.16f, 0.48f };
    for (int k = 0; k < 4; ++k) {
      const IrVec2 base = ir_v2_add(center, ir_v2_scale(axis, rung_t[k] * r));
      const IrVec2 p0 = ir_v2_add(base, ir_v2_scale(side, -0.34f * r));
      const IrVec2 p1 = ir_v2_add(base, ir_v2_scale(side, 0.34f * r));
      emit_world_segment(stroke, p0.x, p0.y, p1.x, p1.y,
                         stroke->portal_px * 0.82f,
                         stroke->portal_px * 0.35f, IR_COLOR_WHITE);
    }
  }
}

static bool near_door_endpoint(const MapStroke* stroke, float wx, float wy) {
  const IrMap* map = stroke->map;
  const float rad2 = 0.35f * 0.35f;
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != stroke->floor_id) {
      continue;
    }
    float dx = wx - d->x0;
    float dy = wy - d->y0;
    if (dx * dx + dy * dy <= rad2) {
      return true;
    }
    dx = wx - d->x1;
    dy = wy - d->y1;
    if (dx * dx + dy * dy <= rad2) {
      return true;
    }
  }
  return false;
}

static void emit_debug_circle(const MapStroke* stroke, float wx, float wy,
                              float radius_world, float thickness, IrRgba color,
                              int segments) {
  float sx = 0.0f;
  float sy = 0.0f;
  camera_world_to_screen(stroke->camera, wx, wy, &sx, &sy);
  const float r_px = radius_world * stroke->pixels_per_world;
  if (r_px <= 0.5f || segments < 3) {
    return;
  }
  for (int i = 0; i < segments; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segments);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segments);
    emit_screen_segment(stroke, sx + cosf(a0) * r_px, sy + sinf(a0) * r_px,
                        sx + cosf(a1) * r_px, sy + sinf(a1) * r_px,
                        thickness, 0.5f, color);
  }
}

static void emit_debug_overlays(const MapStroke* stroke, uint32_t floor_id) {
  if (stroke->app == NULL || !stroke->app->debug_open) {
    return;
  }
  const IrMap* map = stroke->map;
  if (stroke->app->overlay_collision) {
    const float wall_overlay_px = stroke->wall_px * 1.35f;
    for (uint32_t i = 0; i < map->wall_count; ++i) {
      const IrWall* w = &map->walls[i];
      if (w->floor_id != floor_id) {
        continue;
      }
      const bool railing = w->wall_kind == STAIR_RAILING;
      const IrRgba col = railing ? rgba_alpha(DRACULA_PINK, 190)
                                 : rgba_alpha(DRACULA_CYAN, 180);
      emit_world_segment(stroke, w->x0, w->y0, w->x1, w->y1,
                         wall_overlay_px, wall_overlay_px * 0.5f, col);
    }
    for (uint32_t i = 0; i < map->shutter_count; ++i) {
      const IrShutter* sh = &map->shutters[i];
      if (sh->floor_id != floor_id) {
        continue;
      }
      float bar_px = sh->thickness * stroke->pixels_per_world;
      if (bar_px < 7.0f) {
        bar_px = 7.0f;
      }
      emit_world_segment(stroke, sh->x0, sh->y0, sh->x1, sh->y1,
                         bar_px + 3.0f, 0.0f,
                         rgba_alpha(DRACULA_ORANGE, 150));
    }
  }
  if (stroke->app->overlay_navmesh) {
    for (uint32_t ti = 0; ti < map->nav_tri_count; ++ti) {
      const IrNavTri* tri = &map->nav_tris[ti];
      if (tri->floor_id != floor_id) {
        continue;
      }
      for (int k = 0; k < 3; ++k) {
        const int nb = (int)tri->neighbor[k];
        if (nb >= 0 && (uint32_t)nb < ti) {
          continue;
        }
        const IrNavVert* va = &map->nav_verts[tri->v[k]];
        const IrNavVert* vb = &map->nav_verts[tri->v[(k + 1) % 3]];
        const uint8_t kind = tri->edge_kind[k];
        IrRgba col = rgba_alpha(DRACULA_PURPLE, 105);
        float thick = 1.0f;
        float ext = 0.0f;
        if (kind == EDGE_DOOR) {
          col = rgba_alpha(DRACULA_GREEN, 230);
          thick = 1.9f;
          ext = 0.5f;
        } else if (kind == EDGE_STAIR_PORTAL) {
          col = rgba_alpha(DRACULA_YELLOW, 235);
          thick = 2.2f;
          ext = 0.5f;
        } else if (kind == EDGE_VERTICAL_PORTAL) {
          col = rgba_alpha(DRACULA_ORANGE, 235);
          thick = 2.2f;
          ext = 0.5f;
        }
        emit_world_segment(stroke, va->x, va->y, vb->x, vb->y, thick, ext, col);
      }
    }
    for (uint32_t i = 0; i < map->portal_count; ++i) {
      const IrPortal* p = &map->portals[i];
      if (p->floor_id != floor_id) {
        continue;
      }
      const IrRgba col = p->portal_kind == PORTAL_LADDER ? DRACULA_CYAN
                                                          : DRACULA_ORANGE;
      emit_debug_circle(stroke, p->x, p->y, p->radius, 1.8f, col, 28);
      emit_debug_circle(stroke, p->x, p->y,
                        3.0f / stroke->pixels_per_world, 1.6f, col, 12);
    }
    for (uint32_t i = 0; i < map->stair_count; ++i) {
      const IrStair* st = &map->stairs[i];
      if (st->floor_id != floor_id) {
        continue;
      }
      float cx = 0.0f;
      float cy = 0.0f;
      if (st->shape == STAIR_CURVED_ARC) {
        const float am = (st->arc_angle_start + st->arc_angle_end) * 0.5f;
        const float rm = (st->arc_inner_r + st->arc_outer_r) * 0.5f;
        cx = st->arc_cx + cosf(am) * rm;
        cy = st->arc_cy + sinf(am) * rm;
      } else {
        cx = (st->quad_x[0] + st->quad_x[1] + st->quad_x[2] + st->quad_x[3]) * 0.25f;
        cy = (st->quad_y[0] + st->quad_y[1] + st->quad_y[2] + st->quad_y[3]) * 0.25f;
      }
      emit_debug_circle(stroke, cx, cy, 5.0f / stroke->pixels_per_world,
                        1.8f, DRACULA_YELLOW, 16);
    }
  }
}

static void emit_walls(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  const float cap = stroke->wall_px * 0.5f;
  for (uint32_t i = 0; i < map->wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->floor_id != floor_id) {
      continue;
    }
    const float e0 = near_door_endpoint(stroke, w->x0, w->y0) ? 0.0f : cap;
    const float e1 = near_door_endpoint(stroke, w->x1, w->y1) ? 0.0f : cap;
    emit_world_segment_ext(stroke, w->x0, w->y0, w->x1, w->y1,
                           stroke->wall_px, e0, e1, IR_COLOR_WHITE);
  }
}

static float measure_line(FONScontext* fons, const char* text) {
  if (text == NULL || text[0] == '\0') {
    return 0.0f;
  }
  return fonsTextBounds(fons, 0.0f, 0.0f, text, NULL, NULL);
}

static int wrap_label(FONScontext* fons, const char* text, float max_width,
                      char lines[][IR_LABEL_MAX_CHARS], int max_lines) {
  int count = 0;
  const char* p = text;
  while (p != NULL && *p != '\0' && count < max_lines) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
      ++p;
    }
    if (*p == '\0') {
      break;
    }
    char line[IR_LABEL_MAX_CHARS];
    line[0] = '\0';
    size_t line_len = 0;
    const char* scan = p;
    bool first_word = true;
    while (*scan != '\0' && *scan != '\n' && *scan != '\r') {
      while (*scan == ' ' || *scan == '\t') {
        ++scan;
      }
      if (*scan == '\0' || *scan == '\n' || *scan == '\r') {
        break;
      }
      const char* word_start = scan;
      while (*scan != '\0' && *scan != ' ' && *scan != '\t' &&
             *scan != '\n' && *scan != '\r') {
        ++scan;
      }
      const size_t word_len = (size_t)(scan - word_start);
      char candidate[IR_LABEL_MAX_CHARS];
      size_t cand_len = 0;
      for (size_t i = 0; i < line_len && cand_len + 1 < sizeof(candidate); ++i) {
        candidate[cand_len++] = line[i];
      }
      if (!first_word) {
        if (cand_len + 1 < sizeof(candidate)) {
          candidate[cand_len++] = ' ';
        }
      }
      for (size_t i = 0; i < word_len && cand_len + 1 < sizeof(candidate); ++i) {
        candidate[cand_len++] = word_start[i];
      }
      candidate[cand_len] = '\0';
      const float cand_width = measure_line(fons, candidate);
      if (!first_word && cand_width > max_width) {
        scan = word_start;
        break;
      }
      memcpy(line, candidate, cand_len + 1);
      line_len = cand_len;
      first_word = false;
    }
    memcpy(lines[count], line, line_len + 1);
    lines[count][line_len] = '\0';
    if (line_len > 0) {
      count += 1;
    }
    if (*scan == '\n' || *scan == '\r') {
      ++scan;
      while (*scan == '\n' || *scan == '\r') {
        ++scan;
      }
    }
    p = scan;
  }
  return count;
}

static float label_base_px(uint8_t size_class) {
  if (size_class == LABEL_SMALL) {
    return 13.0f;
  }
  if (size_class == LABEL_MAJOR) {
    return 20.0f;
  }
  return 16.0f;
}

static int label_integer_px(const IrCamera* camera, uint8_t size_class) {
  const float factor = ir_clampf(camera->zoom_factor, 0.72f, 1.55f);
  float px = label_base_px(size_class) * factor;
  if (px < (float)IR_LABEL_MIN_PX) {
    px = (float)IR_LABEL_MIN_PX;
  }
  if (px > (float)IR_LABEL_MAX_PX) {
    px = (float)IR_LABEL_MAX_PX;
  }
  return (int)floorf(px + 0.5f);
}

static void emit_labels(const MapStroke* stroke, uint32_t floor_id,
                        FONScontext* fons, int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  const IrMap* map = stroke->map;
  const float wrap_min_px = 72.0f;
  for (uint32_t i = 0; i < map->label_count; ++i) {
    const IrLabel* label = &map->labels[i];
    if (label->floor_id != floor_id) {
      continue;
    }
    const char* text = map->string_table + label->text_offset;
    if (text[0] == '\0') {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, label->x, label->y, &sx, &sy);
    if (sx < -400.0f || sy < -400.0f ||
        sx > stroke->camera->viewport_w + 400.0f ||
        sy > stroke->camera->viewport_h + 400.0f) {
      continue;
    }
    const int size_i = label_integer_px(stroke->camera, label->size_class);
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, (float)size_i);
    fonsSetColor(fons, sfons_rgba(IR_COLOR_LABEL.r, IR_COLOR_LABEL.g,
                                  IR_COLOR_LABEL.b, IR_COLOR_LABEL.a));
    float wrap_px = label->max_width * stroke->pixels_per_world;
    if (wrap_px < wrap_min_px) {
      wrap_px = wrap_min_px;
    }
    char lines[IR_LABEL_MAX_LINES][IR_LABEL_MAX_CHARS];
    const int line_count = wrap_label(fons, text, wrap_px, lines,
                                      IR_LABEL_MAX_LINES);
    if (line_count <= 0) {
      continue;
    }
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    const float line_h = (float)size_i * 1.18f;
    for (int li = 0; li < line_count; ++li) {
      const float ly = sy + ((float)li - (float)(line_count - 1) * 0.5f) * line_h;
      fonsDrawText(fons, sx, ly, lines[li], NULL);
    }
  }
}

void render_map_prewarm_font(FONScontext* fons, int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  static const char* const printable =
      " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
      "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~\xE2\x80\x94";
  fonsSetFont(fons, font_id);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  for (int size = IR_LABEL_MIN_PX; size <= IR_LABEL_MAX_PX; ++size) {
    fonsSetSize(fons, (float)size);
    float bounds[4];
    fonsTextBounds(fons, 0.0f, 0.0f, printable, NULL, bounds);
  }
}

static void emit_screen_triangle(float ax, float ay, float bx, float by,
                                 float cx, float cy, IrRgba color) {
  set_color(color);
  sgl_v2f(ax, ay);
  sgl_v2f(bx, by);
  sgl_v2f(cx, cy);
}

static float re9_lerp_key(float frame, float f0, float v0, float f1, float v1) {
  if (frame <= f0) {
    return v0;
  }
  if (frame >= f1) {
    return v1;
  }
  return v0 + (v1 - v0) * ((frame - f0) / (f1 - f0));
}

/* Exact RE Engine binary32 Newton-solved cubic Hermite (ui2500.gui.900043 CLIP v90). */
static float re9_hermite_param(float x0, float x1, float frame,
                               float out_x, float in_x) {
  if (frame <= x0) {
    return 0.0f;
  }
  if (frame >= x1) {
    return 1.0f;
  }
  const float t0 = out_x;
  const float t1 = -in_x;
  float p = (frame - x0) / (x1 - x0);
  const float a = (x0 * 2.0f - x1 * 2.0f) + t0 + t1;
  if (fabsf(a) < 1.0e-7f) {
    return p;
  }
  const float b = (x1 * 3.0f - x0 * 3.0f) - (t0 * 2.0f) - t1;
  const float b_over_a = b / a;
  const float c_over_a = t0 / a;
  const float constant = (x0 - frame) / a;
  for (int i = 0; i < 64; ++i) {
    const float prev = p;
    const float denom = 3.0f * p * p + 2.0f * b_over_a * p + c_over_a;
    if (fabsf(denom) < 1.0e-7f) {
      break;
    }
    const float num = 2.0f * p * p * p + b_over_a * p * p - constant;
    p = num / denom;
    if (fabsf(p - prev) < 1.0e-5f) {
      break;
    }
  }
  return ir_clampf(p, 0.0f, 1.0f);
}

static float re9_hermite_eval(float frame, float x0, float y0,
                              float out_x, float out_y,
                              float x1, float y1,
                              float in_x, float in_y) {
  const float p = re9_hermite_param(x0, x1, frame, out_x, in_x);
  const float p2 = p * p;
  const float p3 = p2 * p;
  const float t0 = out_y;
  const float t1 = -in_y;
  const float a = (y0 * 2.0f - y1 * 2.0f) + t0 + t1;
  const float b = (y1 * 3.0f - y0 * 3.0f) - (t0 * 2.0f) - t1;
  return a * p3 + b * p2 + t0 * p + y0;
}

static void emit_re9_floor_map(const MapStroke* stroke, uint32_t floor_id) {
  if (!re9_assets_has_floor(floor_id)) {
    return;
  }
  float sx0 = 0.0f;
  float sy0 = 0.0f;
  float sx1 = 0.0f;
  float sy1 = 0.0f;
  camera_world_to_screen(stroke->camera, 0.0f, 0.0f, &sx0, &sy0);
  camera_world_to_screen(stroke->camera, IR_RE9_MAP_WORLD_W, IR_RE9_MAP_WORLD_H,
                         &sx1, &sy1);

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_enable_texture();
  sgl_texture(re9_assets_floor_view(floor_id), re9_assets_sampler());
  sgl_begin_triangles();
  sgl_c4f(1.0f, 1.0f, 1.0f, 1.0f);

  sgl_v2f_t2f(sx0, sy0, 0.0f, 0.0f);
  sgl_v2f_t2f(sx1, sy0, 1.0f, 0.0f);
  sgl_v2f_t2f(sx1, sy1, 1.0f, 1.0f);

  sgl_v2f_t2f(sx0, sy0, 0.0f, 0.0f);
  sgl_v2f_t2f(sx1, sy1, 1.0f, 1.0f);
  sgl_v2f_t2f(sx0, sy1, 0.0f, 1.0f);

  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

static void emit_textured_rotated_quad(sg_view view, float cx, float cy,
                                       float half_w, float half_h,
                                       float angle_rad,
                                       float r, float g, float b, float a) {
  const float ca = cosf(angle_rad);
  const float sa = sinf(angle_rad);
  const float lx[4] = { -half_w, half_w, half_w, -half_w };
  const float ly[4] = { -half_h, -half_h, half_h, half_h };
  const float u[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
  const float v[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
  float sx[4];
  float sy[4];
  for (int i = 0; i < 4; ++i) {
    sx[i] = cx + lx[i] * ca - ly[i] * sa;
    sy[i] = cy + lx[i] * sa + ly[i] * ca;
  }

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_enable_texture();
  sgl_texture(view, re9_assets_sampler());
  sgl_begin_triangles();
  sgl_c4f(r, g, b, a);

  sgl_v2f_t2f(sx[0], sy[0], u[0], v[0]);
  sgl_v2f_t2f(sx[1], sy[1], u[1], v[1]);
  sgl_v2f_t2f(sx[2], sy[2], u[2], v[2]);

  sgl_v2f_t2f(sx[0], sy[0], u[0], v[0]);
  sgl_v2f_t2f(sx[2], sy[2], u[2], v[2]);
  sgl_v2f_t2f(sx[3], sy[3], u[3], v[3]);

  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

static void emit_player_ring(float cx, float cy, float inner_r, float outer_r,
                             float r, float g, float b, float a) {
  if (outer_r <= 0.25f || outer_r <= inner_r || a <= 0.001f) {
    return;
  }
  const int segs = 48;
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();
  sgl_c4f(r, g, b, a);
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    const float c0 = cosf(a0);
    const float s0 = sinf(a0);
    const float c1 = cosf(a1);
    const float s1 = sinf(a1);
    const float ix0 = cx + c0 * inner_r;
    const float iy0 = cy + s0 * inner_r;
    const float ox0 = cx + c0 * outer_r;
    const float oy0 = cy + s0 * outer_r;
    const float ix1 = cx + c1 * inner_r;
    const float iy1 = cy + s1 * inner_r;
    const float ox1 = cx + c1 * outer_r;
    const float oy1 = cy + s1 * outer_r;
    sgl_v2f(ix0, iy0);
    sgl_v2f(ox0, oy0);
    sgl_v2f(ox1, oy1);
    sgl_v2f(ix0, iy0);
    sgl_v2f(ox1, oy1);
    sgl_v2f(ix1, iy1);
  }
  sgl_end();
  sgl_pop_pipeline();
}

static void emit_player_arrow(const MapStroke* stroke, const AppState* state) {
  if (state->active_floor != state->player.floor_id) {
    return;
  }
  if (re9_assets_has_player_arrow()) {
    /* Handled in emit_player_glow_and_arrow using the authentic RE9 sprite. */
    return;
  }
  const IrPlayer* player = &state->player;
  float px = 0.0f;
  float py = 0.0f;
  camera_world_to_screen(stroke->camera, player->x, player->y, &px, &py);
  const float zoom = stroke->camera->zoom_factor;
  const float size = 19.0f * ir_clampf(0.75f + 0.25f * zoom, 0.78f, 1.35f);
  const float heading = player->heading;
  const float fx = cosf(heading);
  const float fy = sinf(heading);
  const float rx = -fy;
  const float ry = fx;

  /* Fallback vector dart when RE9 sprite assets are unavailable. */
  const float local_x[4] = { 1.05f, -0.58f, -0.22f, -0.58f };
  const float local_y[4] = { 0.0f, -0.82f, 0.0f, 0.82f };
  float sx[4];
  float sy[4];
  for (int i = 0; i < 4; ++i) {
    const float lx = local_x[i] * size;
    const float ly = local_y[i] * size;
    sx[i] = px + fx * lx + rx * ly;
    sy[i] = py + fy * lx + ry * ly;
  }

  emit_screen_triangle(sx[0], sy[0], sx[1], sy[1], sx[2], sy[2],
                       IR_COLOR_RE9_CURSOR_FILL);
  emit_screen_triangle(sx[0], sy[0], sx[2], sy[2], sx[3], sy[3],
                       IR_COLOR_RE9_CURSOR_FILL);

  const float outline_px = 1.1f;
  for (int i = 0; i < 4; ++i) {
    const int j = (i + 1) % 4;
    emit_screen_segment(stroke, sx[i], sy[i], sx[j], sy[j], outline_px, 0.0f,
                        IR_COLOR_RE9_CURSOR_DISC);
  }
}

/* Authentic RE9 ui2500.gui.900043 layout_player.SELECT animation (140f @ 60fps). */
static void emit_player_glow(const MapStroke* stroke, const AppState* state) {
  if (state->active_floor != state->player.floor_id) {
    return;
  }
  float px = 0.0f;
  float py = 0.0f;
  camera_world_to_screen(stroke->camera, state->player.x, state->player.y,
                         &px, &py);
  const float zoom = stroke->camera->zoom_factor;

  if (re9_assets_has_player_arrow()) {
    const double t_sec = stm_sec(stm_now());
    const float frame = (float)fmod(t_sec * 60.0, 140.0);
    /* Native RE9 tex_player is 80x80 GUI px; scale all tracks proportionally. */
    const float arrow_px = 46.0f * ir_clampf(0.75f + 0.25f * zoom, 0.78f, 1.35f);
    const float gui_scale = arrow_px / 80.0f;

    /* Layer 1: point_player (player_point_glow.png, 160x160 radial red halo). */
    if (re9_assets_has_player_glow()) {
      const float pt_scale =
          (frame <= 12.0f) ? 0.25f
                           : ((frame <= 97.0f)
                                  ? re9_lerp_key(frame, 12.0f, 0.25f, 97.0f, 1.50f)
                                  : 1.50f);
      float pt_alpha = 0.0f;
      if (frame <= 45.0f) {
        pt_alpha = re9_lerp_key(frame, 0.0f, 0.0f, 45.0f, 0.22f);
      } else if (frame <= 95.0f) {
        pt_alpha = re9_lerp_key(frame, 45.0f, 0.22f, 95.0f, 0.0f);
      }
      if (pt_alpha > 0.001f) {
        const float half = 80.0f * pt_scale * gui_scale;
        emit_textured_rotated_quad(re9_assets_player_glow_view(), px, py,
                                   half, half, 0.0f,
                                   1.0f, 1.0f, 1.0f, pt_alpha);
      }
    }

    /* Layer 2: circle_effect (expanding warm-ivory ring, Hermite Size & InnerRatio). */
    const float circ_size =
        (frame <= 109.0f)
            ? re9_hermite_eval(frame, 0.0f, 0.0f, 148.396271f, 0.130199f,
                               109.0f, 82.0f, -160.120956f, 0.260398f)
            : 82.0f;
    const float inner_ratio =
        (frame <= 40.0f)
            ? 0.7f
            : ((frame <= 109.0f)
                   ? re9_hermite_eval(frame, 40.0f, 0.7f, 0.001f, 0.331667f,
                                      109.0f, 1.0f, -147.273148f, 0.0f)
                   : 1.0f);
    float circ_a255 = 0.0f;
    if (frame <= 50.0f) {
      circ_a255 = re9_lerp_key(frame, 0.0f, 98.0f, 50.0f, 97.0f);
    } else if (frame <= 95.0f) {
      circ_a255 = re9_lerp_key(frame, 50.0f, 97.0f, 95.0f, 0.0f);
    }
    const float outer_r = ir_maxf(0.0f, circ_size * 0.5f * gui_scale);
    const float inner_r = outer_r * ir_clampf(inner_ratio, 0.0f, 1.0f);
    const IrRgba tint = IR_COLOR_RE9_PLAYER_TINT;
    emit_player_ring(px, py, inner_r, outer_r,
                     (float)tint.r / 255.0f, (float)tint.g / 255.0f,
                     (float)tint.b / 255.0f, circ_a255 / 255.0f);

    /* Layer 3: tex_player (player_arrow.png, points UP -Y -> rotate heading + PI/2). */
    const float half_arrow = arrow_px * 0.5f;
    emit_textured_rotated_quad(re9_assets_player_arrow_view(), px, py,
                               half_arrow, half_arrow,
                               state->player.heading + IR_PI * 0.5f,
                               (float)tint.r / 255.0f, (float)tint.g / 255.0f,
                               (float)tint.b / 255.0f, 1.0f);
    return;
  }

  if (!item_atlas_ready()) {
    return;
  }
  sgl_push_pipeline();
  sgl_load_pipeline(item_atlas_sgl_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();
  const float size = 19.0f * ir_clampf(0.75f + 0.25f * zoom, 0.78f, 1.35f);
  const float glow_r = size * 1.65f;
  const int segs = 24;
  const float gr = (float)IR_COLOR_RE9_CURSOR_GLOW.r / 255.0f;
  const float gg = (float)IR_COLOR_RE9_CURSOR_GLOW.g / 255.0f;
  const float gb = (float)IR_COLOR_RE9_CURSOR_GLOW.b / 255.0f;
  const float ga = (float)IR_COLOR_RE9_CURSOR_GLOW.a / 255.0f;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_c4f(gr, gg, gb, ga);
    sgl_v2f(px, py);
    sgl_c4f(gr, gg, gb, 0.0f);
    sgl_v2f(px + cosf(a0) * glow_r, py + sinf(a0) * glow_r);
    sgl_v2f(px + cosf(a1) * glow_r, py + sinf(a1) * glow_r);
  }
  sgl_end();
  sgl_pop_pipeline();
}

static void emit_map_reticle_cursor(const MapStroke* stroke,
                                    const AppState* state) {
  if (!state->map_cursor_active || !state->mouse_seen) {
    return;
  }
  const float mx = state->mouse_x;
  const float my = state->mouse_y;
  const bool over_target =
      state->hovered_item_id >= 0 || state->hovered_door_id >= 0;

  /* Authentic RE9 in-game map cursor sprite (ui2500.gui.900043 texset_cursor). */
  if (re9_assets_has_map_cursor()) {
    const float scale = over_target ? 0.78f : 0.88f;
    const float half_w = 79.0f * scale;
    const float half_h = 74.0f * scale;
    const IrRgba col =
        over_target ? IR_COLOR_RE9_MAP_CURSOR_HI : IR_COLOR_RE9_MAP_CURSOR;
    emit_textured_rotated_quad(re9_assets_map_cursor_view(), mx, my,
                               half_w, half_h, 0.0f,
                               (float)col.r / 255.0f, (float)col.g / 255.0f,
                               (float)col.b / 255.0f, (float)col.a / 255.0f);
    return;
  }

  if (!item_atlas_ready()) {
    return;
  }
  sgl_push_pipeline();
  sgl_load_pipeline(item_atlas_sgl_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();
  {
    const IrRgba rcol =
        over_target ? IR_COLOR_RE9_CURSOR_FILL : IR_COLOR_RE9_CURSOR_RING;
    const float ring_r = over_target ? 25.0f : 28.0f;
    const float ring_thick = over_target ? 1.8f : 1.5f;
    const int ring_segs = 48;
    for (int i = 0; i < ring_segs; ++i) {
      const float a0 = (float)i * (2.0f * IR_PI / (float)ring_segs);
      const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)ring_segs);
      emit_screen_segment(stroke,
                          mx + cosf(a0) * ring_r, my + sinf(a0) * ring_r,
                          mx + cosf(a1) * ring_r, my + sinf(a1) * ring_r,
                          ring_thick, 0.35f, rcol);
    }
  }
  sgl_end();
  sgl_pop_pipeline();
}

static void emit_player_debug_overlay(const MapStroke* stroke,
                                      const AppState* state) {
  if (!state->debug_open || !state->overlay_player) {
    return;
  }
  if (state->active_floor != state->player.floor_id) {
    return;
  }
  const IrPlayer* player = &state->player;
  emit_debug_circle(stroke, player->x, player->y, player->radius, 1.8f,
                    DRACULA_CYAN, 28);
  float hx = player->x + cosf(player->heading) * ir_maxf(player->radius * 7.5f, 34.0f);
  float hy = player->y + sinf(player->heading) * ir_maxf(player->radius * 7.5f, 34.0f);
  if (player->lookahead_valid) {
    hx = player->lookahead_x;
    hy = player->lookahead_y;
  }
  emit_world_segment(stroke, player->x, player->y, hx, hy, 1.8f, 0.0f,
                     player->lookahead_valid ? DRACULA_ORANGE : DRACULA_YELLOW);
  emit_debug_circle(stroke, hx, hy,
                    (player->lookahead_valid ? 4.5f : 3.0f) /
                        stroke->pixels_per_world,
                    1.8f, DRACULA_CYAN, 14);
  if (player->lookahead_valid) {
    emit_debug_circle(stroke, hx, hy,
                      3.0f / stroke->pixels_per_world, 1.2f,
                      DRACULA_YELLOW, 10);
  }
}

int render_map_pick_door(const AppState* state, float logical_x, float logical_y) {
  if (state == NULL || !state->map_loaded) {
    return -1;
  }
  const IrMap* map = &state->map;
  const IrCamera* camera = &state->camera;
  const float radius = 12.0f;
  const float best_d2 = radius * radius;
  int best_id = -1;
  float nearest = best_d2;
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != state->active_floor) {
      continue;
    }
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    camera_world_to_screen(camera, door->x0, door->y0, &ax, &ay);
    camera_world_to_screen(camera, door->x1, door->y1, &bx, &by);
    const float d2 = ir_point_segment_dist2(ir_v2(logical_x, logical_y),
                                            ir_v2(ax, ay), ir_v2(bx, by));
    if (d2 <= nearest && (best_id < 0 || d2 < nearest)) {
      nearest = d2;
      best_id = (int)i;
    }
  }
  return best_id;
}

static IrRgba waypoint_color(int32_t index) {
  switch (index % 5) {
    case 0:
      return DRACULA_CYAN;
    case 1:
      return DRACULA_GREEN;
    case 2:
      return DRACULA_ORANGE;
    case 3:
      return DRACULA_PINK;
    default:
      return DRACULA_PURPLE;
  }
}

static bool route_curves_visible(const AppState* state) {
  if (state == NULL || state->plan.waypoint_count <= 0 ||
      state->route.leg_count <= 0) {
    return false;
  }
  if (state->mode == IR_MODE_PLAN) {
    return true;
  }
  if (state->debug_open && state->overlay_path) {
    return true;
  }
  return false;
}

static bool waypoints_visible(const AppState* state) {
  if (state == NULL || state->plan.waypoint_count <= 0) {
    return false;
  }
  if (state->mode == IR_MODE_PLAN) {
    return true;
  }
  return state->debug_open && state->overlay_path;
}

static const char* floor_short_name(const AppState* state, uint8_t floor_id,
                                    char* buffer, size_t cap) {
  static const char* const fallback[4] = { "B", "1F", "2F", "3F" };
  if (state != NULL && state->map_loaded && floor_id < state->map.floor_count) {
    size_t len = 0;
    if (buffer != NULL && cap > 0) {
      buffer[0] = '\0';
      str_append(buffer, &len, cap, state->map.floors[floor_id].short_name);
      return buffer;
    }
    return state->map.floors[floor_id].short_name;
  }
  return floor_id < 4 ? fallback[floor_id] : "?";
}

static void route_badge_text(const AppState* state, const IrRouteLeg* leg,
                             char* out, size_t cap) {
  char fbuf[8];
  const char* fname = floor_short_name(state, leg->target_floor_id, fbuf,
                                       sizeof(fbuf));
  size_t len = 0;
  out[0] = '\0';
  str_append(out, &len, cap, "-> ");
  str_append(out, &len, cap, fname);
}

static void badge_anchor_screen(const MapStroke* stroke,
                                const IrRouteLeg* leg, float* out_x,
                                float* out_y) {
  float wx = leg->approach_x;
  float wy = leg->approach_y;
  if (leg->smooth_count > 0) {
    const IrRoutePoint* p =
        &stroke->app->route.smooth[leg->smooth_offset + leg->smooth_count - 1];
    wx = p->x;
    wy = p->y;
  }
  camera_world_to_screen(stroke->camera, wx, wy, out_x, out_y);
}

static void emit_dashed_screen_segment(const MapStroke* stroke,
                                       float x0, float y0, float x1, float y1,
                                       float thickness, IrRgba color) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1.0e-4f) {
    return;
  }
  const float ux = dx / len;
  const float uy = dy / len;
  const float dash = 10.0f;
  const float gap = 6.0f;
  float pos = 0.0f;
  while (pos < len) {
    float end = pos + dash;
    if (end > len) {
      end = len;
    }
    emit_screen_segment(stroke, x0 + ux * pos, y0 + uy * pos,
                        x0 + ux * end, y0 + uy * end, thickness, 0.0f, color);
    pos = end + gap;
  }
}

static void emit_route_curves(const MapStroke* stroke, const AppState* state,
                              uint32_t floor_id) {
  if (!route_curves_visible(state)) {
    return;
  }
  const IrRoute* route = &state->route;
  for (int32_t li = 0; li < route->leg_count; ++li) {
    const IrRouteLeg* leg = &route->legs[li];
    if (leg->floor_id != floor_id) {
      continue;
    }
    if (leg->smooth_count >= 2) {
      for (int32_t i = 1; i < leg->smooth_count; ++i) {
        const IrRoutePoint a = route->smooth[leg->smooth_offset + i - 1];
        const IrRoutePoint b = route->smooth[leg->smooth_offset + i];
        emit_world_segment(stroke, a.x, a.y, b.x, b.y, 3.1f, 0.6f,
                           DRACULA_CYAN);
      }
    }
    if (state->debug_open && state->overlay_path &&
        leg->raw_count >= 2) {
      for (int32_t i = 1; i < leg->raw_count; ++i) {
        const IrRoutePoint a = route->raw[leg->raw_offset + i - 1];
        const IrRoutePoint b = route->raw[leg->raw_offset + i];
        emit_world_segment(stroke, a.x, a.y, b.x, b.y, 2.2f, 0.4f,
                           DRACULA_ORANGE);
      }
      for (int32_t i = 0; i < leg->raw_count; ++i) {
        const IrRoutePoint p = route->raw[leg->raw_offset + i];
        float sx = 0.0f;
        float sy = 0.0f;
        camera_world_to_screen(stroke->camera, p.x, p.y, &sx, &sy);
        emit_screen_disc(sx, sy, 3.6f, DRACULA_PINK, 12);
      }
    }
  }
  for (int32_t bi = 0; bi < route->blocked_count; ++bi) {
    const IrBlockedLeg* bl = &route->blocked[bi];
    if (!bl->valid || bl->from_floor != floor_id || bl->to_floor != floor_id) {
      continue;
    }
    float ax = 0.0f;
    float ay = 0.0f;
    float bx = 0.0f;
    float by = 0.0f;
    camera_world_to_screen(stroke->camera, bl->x0, bl->y0, &ax, &ay);
    camera_world_to_screen(stroke->camera, bl->x1, bl->y1, &bx, &by);
    emit_dashed_screen_segment(stroke, ax, ay, bx, by, 2.4f, DRACULA_RED);
  }
}

static void emit_waypoint_visuals(const MapStroke* stroke,
                                  const AppState* state, uint32_t floor_id) {
  if (!waypoints_visible(state)) {
    return;
  }
  const IrRoute* route = &state->route;
  if (route_curves_visible(state)) {
    for (int32_t li = 0; li < route->leg_count; ++li) {
      const IrRouteLeg* leg = &route->legs[li];
      if (leg->floor_id != floor_id ||
          leg->transition_kind == IR_ROUTE_TRANS_NONE) {
        continue;
      }
      float sx = 0.0f;
      float sy = 0.0f;
      badge_anchor_screen(stroke, leg, &sx, &sy);
      const float bw = 58.0f;
      const float bh = 21.0f;
      const float bx = sx - bw * 0.5f;
      const float by = sy - 34.0f;
      emit_quad_xy(bx, by, bx + bw, by, bx + bw, by + bh, bx, by + bh,
                   DRACULA_BG);
      emit_quad_xy(bx, by, bx + bw, by, bx + bw, by + 1.6f, bx, by + 1.6f,
                   DRACULA_ORANGE);
      emit_quad_xy(bx, by + bh - 1.6f, bx + bw, by + bh - 1.6f, bx + bw,
                   by + bh, bx, by + bh, DRACULA_ORANGE);
      emit_quad_xy(bx, by, bx + 1.6f, by, bx + 1.6f, by + bh, bx, by + bh,
                   DRACULA_ORANGE);
      emit_quad_xy(bx + bw - 1.6f, by, bx + bw, by, bx + bw, by + bh,
                   bx + bw - 1.6f, by + bh, DRACULA_ORANGE);
    }
  }
  if (!waypoints_visible(state)) {
    return;
  }
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    const IrWaypoint* wp = &state->plan.waypoints[i];
    if (wp->floor_id != floor_id) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, wp->x, wp->y, &sx, &sy);
    const bool hovered = (int32_t)i == state->plan.hover_index &&
                         (state->mode == IR_MODE_PLAN);
    emit_screen_disc(sx, sy, hovered ? 15.5f : 14.0f, IR_COLOR_BG, 24);
    emit_screen_disc(sx, sy, 11.0f, waypoint_color(i), 24);
    if (hovered) {
      emit_debug_circle(stroke, wp->x, wp->y,
                        17.0f / stroke->pixels_per_world, 2.0f, DRACULA_FG, 24);
    }
  }
}

static void emit_route_text(const MapStroke* stroke, const AppState* state,
                            uint32_t floor_id, FONScontext* fons,
                            int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  if (route_curves_visible(state)) {
    const IrRoute* route = &state->route;
    for (int32_t li = 0; li < route->leg_count; ++li) {
      const IrRouteLeg* leg = &route->legs[li];
      if (leg->floor_id != floor_id ||
          leg->transition_kind == IR_ROUTE_TRANS_NONE) {
        continue;
      }
      float sx = 0.0f;
      float sy = 0.0f;
      badge_anchor_screen(stroke, leg, &sx, &sy);
      char text[24];
      route_badge_text(state, leg, text, sizeof(text));
      fonsSetFont(fons, font_id);
      fonsSetSize(fons, 13.0f);
      fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
      fonsSetColor(fons, sfons_rgba(DRACULA_ORANGE.r, DRACULA_ORANGE.g,
                                    DRACULA_ORANGE.b, DRACULA_ORANGE.a));
      fonsDrawText(fons, sx, sy - 23.5f, text, NULL);
    }
  }
  if (!waypoints_visible(state)) {
    return;
  }
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    const IrWaypoint* wp = &state->plan.waypoints[i];
    if (wp->floor_id != floor_id) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, wp->x, wp->y, &sx, &sy);
    char numbuf[8];
    size_t len = 0;
    numbuf[0] = '\0';
    str_append_int(numbuf, &len, sizeof(numbuf), (int)i + 1);
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, 16.0f);
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    fonsSetColor(fons, sfons_rgba(IR_COLOR_BG.r, IR_COLOR_BG.g,
                                  IR_COLOR_BG.b, IR_COLOR_BG.a));
    /* Pseudo-bold by drawing four half-pixel offsets. */
    fonsDrawText(fons, sx - 0.5f, sy, numbuf, NULL);
    fonsDrawText(fons, sx + 0.5f, sy, numbuf, NULL);
    fonsDrawText(fons, sx, sy - 0.5f, numbuf, NULL);
    fonsDrawText(fons, sx, sy + 0.5f, numbuf, NULL);
    fonsDrawText(fons, sx, sy, numbuf, NULL);
  }
}

static float map_item_icon_px(const IrCamera* camera) {
  const float ppw = camera_pixels_per_world(camera);
  return ir_clampf(11.5f * ppw, 16.0f, 44.0f);
}

int32_t render_map_pick_item(const AppState* state, float logical_x,
                             float logical_y) {
  if (state == NULL || !state->map_loaded) {
    return -1;
  }
  const float icon_px = map_item_icon_px(&state->camera);
  const float hit_r = ir_maxf(12.0f, icon_px * 0.62f);
  const float hit_r2 = hit_r * hit_r;
  int32_t best = -1;
  float best_d2 = hit_r2;
  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (it->collected || (uint32_t)it->floor_id != state->active_floor) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(&state->camera, it->x, it->y, &sx, &sy);
    const float dx = logical_x - sx;
    const float dy = logical_y - sy;
    const float d2 = dx * dx + dy * dy;
    if (d2 <= best_d2) {
      best_d2 = d2;
      best = (int32_t)i;
    }
  }
  return best;
}

static void emit_item_backings(const MapStroke* stroke, const AppState* state,
                               uint32_t floor_id) {
  const float icon_px = map_item_icon_px(stroke->camera);
  const float half = icon_px * 0.5f;
  const float ring_r = half * 0.96f;
  const float vw = stroke->camera->viewport_w;
  const float vh = stroke->camera->viewport_h;
  const IrRgba backing = IR_COLOR_ITEM_BACKING;

  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (it->collected || (uint32_t)it->floor_id != floor_id) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, it->x, it->y, &sx, &sy);
    if (sx < -48.0f || sy < -48.0f || sx > vw + 48.0f || sy > vh + 48.0f) {
      continue;
    }
    const bool hovered = (int32_t)i == state->hovered_item_id;
    const bool nearby = (int32_t)i == state->nearby_item_id;
    const float disc_r = hovered ? ring_r * 1.18f : ring_r;
    const int segs = 14;
    set_color(backing);
    for (int s = 0; s < segs; ++s) {
      const float a0 = (float)s * (2.0f * IR_PI / (float)segs);
      const float a1 = (float)(s + 1) * (2.0f * IR_PI / (float)segs);
      sgl_v2f(sx, sy);
      sgl_v2f(sx + cosf(a0) * disc_r, sy + sinf(a0) * disc_r);
      sgl_v2f(sx + cosf(a1) * disc_r, sy + sinf(a1) * disc_r);
    }
    if (hovered || nearby) {
      const IrRgba rcol = hovered ? DRACULA_CYAN : DRACULA_GREEN;
      const float rr = hovered ? disc_r + 1.8f : disc_r + 1.2f;
      const float thick = hovered ? 2.0f : 1.6f;
      for (int s = 0; s < segs; ++s) {
        const float a0 = (float)s * (2.0f * IR_PI / (float)segs);
        const float a1 = (float)(s + 1) * (2.0f * IR_PI / (float)segs);
        emit_screen_segment(stroke,
                            sx + cosf(a0) * rr, sy + sinf(a0) * rr,
                            sx + cosf(a1) * rr, sy + sinf(a1) * rr,
                            thick, 0.3f, rcol);
      }
    }
  }
}

static void emit_item_icons(const MapStroke* stroke, const AppState* state,
                            uint32_t floor_id) {
  if (!item_atlas_ready()) {
    return;
  }
  const float icon_px = map_item_icon_px(stroke->camera);
  const float vw = stroke->camera->viewport_w;
  const float vh = stroke->camera->viewport_h;

  sgl_push_pipeline();
  sgl_load_pipeline(item_atlas_sgl_pipeline());
  sgl_enable_texture();
  sgl_texture(item_atlas_view(), item_atlas_sampler());
  sgl_begin_triangles();
  sgl_c4f(1.0f, 1.0f, 1.0f, 1.0f);

  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (it->collected || (uint32_t)it->floor_id != floor_id) {
      continue;
    }
    const IrItemDef* def = items_get_def(it->def_id);
    if (def == NULL) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, it->x, it->y, &sx, &sy);
    if (sx < -48.0f || sy < -48.0f || sx > vw + 48.0f || sy > vh + 48.0f) {
      continue;
    }
    const bool hovered = (int32_t)i == state->hovered_item_id;
    const float half = hovered ? icon_px * 0.58f : icon_px * 0.50f;
    const float x0 = sx - half;
    const float y0 = sy - half;
    const float x1 = sx + half;
    const float y1 = sy + half;

    sgl_v2f_t2f(x0, y0, def->u0, def->v0);
    sgl_v2f_t2f(x1, y0, def->u1, def->v0);
    sgl_v2f_t2f(x1, y1, def->u1, def->v1);

    sgl_v2f_t2f(x0, y0, def->u0, def->v0);
    sgl_v2f_t2f(x1, y1, def->u1, def->v1);
    sgl_v2f_t2f(x0, y1, def->u0, def->v1);
  }

  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

static void emit_item_hover_tooltip(const MapStroke* stroke,
                                    const AppState* state, FONScontext* fons,
                                    int font_id) {
  if (state->inventory_open || state->show_quit_modal ||
      state->hovered_item_id < 0 ||
      (uint32_t)state->hovered_item_id >= state->item_world.count) {
    return;
  }
  const IrMapItem* it = &state->item_world.items[state->hovered_item_id];
  if (it->collected || (uint32_t)it->floor_id != state->active_floor) {
    return;
  }
  const IrItemDef* def = items_get_def(it->def_id);
  if (def == NULL) {
    return;
  }

  char title[96];
  if (it->quantity > 1u) {
    snprintf(title, sizeof(title), "%s (x%u)", def->name,
             (unsigned)it->quantity);
  } else {
    snprintf(title, sizeof(title), "%s", def->name);
  }

  const bool can_pick =
      state->player.floor_id == it->floor_id &&
      hypotf(state->player.x - it->x, state->player.y - it->y) <=
          IR_ITEM_PICKUP_RADIUS + 8.0f;
  const char* sub = can_pick ? "[E] or Click to Pick Up" : it->room_name;

  float title_w = (float)strlen(title) * 8.5f;
  float sub_w = sub != NULL ? (float)strlen(sub) * 7.0f : 0.0f;
  if (fons != NULL && font_id != FONS_INVALID) {
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, 14.0f);
    title_w = fonsTextBounds(fons, 0.0f, 0.0f, title, NULL, NULL);
    if (sub != NULL && sub[0] != '\0') {
      fonsSetSize(fons, 12.0f);
      sub_w = fonsTextBounds(fons, 0.0f, 0.0f, sub, NULL, NULL);
    }
  }
  const float box_w = ir_maxf(title_w, sub_w) + 20.0f;
  const float box_h = (sub != NULL && sub[0] != '\0') ? 44.0f : 28.0f;

  float bx = state->mouse_x + 16.0f;
  float by = state->mouse_y - box_h - 10.0f;
  if (bx + box_w > stroke->camera->viewport_w - 10.0f) {
    bx = state->mouse_x - box_w - 16.0f;
  }
  if (bx < 10.0f) {
    bx = 10.0f;
  }
  if (by < 10.0f) {
    by = state->mouse_y + 18.0f;
  }

  sgl_begin_triangles();
  emit_quad_xy(bx, by, bx + box_w, by, bx + box_w, by + box_h, bx, by + box_h,
               DRACULA_BG);
  const IrRgba bcol = can_pick ? DRACULA_GREEN : DRACULA_PURPLE;
  emit_screen_segment(stroke, bx, by, bx + box_w, by, 1.4f, 0.5f, bcol);
  emit_screen_segment(stroke, bx + box_w, by, bx + box_w, by + box_h, 1.4f,
                      0.5f, bcol);
  emit_screen_segment(stroke, bx + box_w, by + box_h, bx, by + box_h, 1.4f,
                      0.5f, bcol);
  emit_screen_segment(stroke, bx, by + box_h, bx, by, 1.4f, 0.5f, bcol);
  sgl_end();

  if (fons != NULL && font_id != FONS_INVALID) {
    fonsSetFont(fons, font_id);
    fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_MIDDLE);
    fonsSetSize(fons, 14.0f);
    fonsSetColor(fons, sfons_rgba(DRACULA_FG.r, DRACULA_FG.g, DRACULA_FG.b,
                                  DRACULA_FG.a));
    fonsDrawText(fons, bx + 10.0f, by + 14.0f, title, NULL);
    if (sub != NULL && sub[0] != '\0') {
      const IrRgba scol = can_pick ? DRACULA_GREEN : DRACULA_COMMENT;
      fonsSetSize(fons, 12.0f);
      fonsSetColor(fons, sfons_rgba(scol.r, scol.g, scol.b, scol.a));
      fonsDrawText(fons, bx + 10.0f, by + 31.0f, sub, NULL);
    }
  }
}

void render_map_draw(const AppState* state, FONScontext* fons, int font_id) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  const IrMap* map = &state->map;
  const IrCamera* camera = &state->camera;
  const uint32_t floor_id = state->active_floor;
  const float ppw = camera_pixels_per_world(camera);
  MapStroke stroke;
  stroke.map = map;
  stroke.camera = camera;
  stroke.app = state;
  stroke.floor_id = floor_id;
  stroke.pixels_per_world = ppw;
  stroke.wall_px = ir_clampf(2.2f * sqrtf(camera->zoom_factor), 1.5f, 3.5f);
  stroke.door_px = ir_clampf(3.6f * ppw, stroke.wall_px * 2.0f, 18.0f);
  stroke.stair_rail_px = stroke.wall_px * 0.92f;
  stroke.stair_tread_px = stroke.wall_px * 0.72f;
  stroke.portal_px = ir_maxf(1.25f, stroke.wall_px * 0.75f);
  stroke.tick_px = ir_maxf(1.2f, stroke.wall_px * 0.65f);

  const bool has_re9_floor = re9_assets_has_floor(floor_id);
  if (has_re9_floor) {
    emit_re9_floor_map(&stroke, floor_id);
  }

  sgl_begin_triangles();
  if (!has_re9_floor) {
    emit_walls(&stroke, floor_id);
    emit_stairs(&stroke, floor_id);
  }
  emit_portals(&stroke, floor_id);
  emit_shutters(&stroke, floor_id);
  emit_door_halos(&stroke, floor_id);
  emit_doors(&stroke, floor_id);
  emit_door_brackets(&stroke, floor_id);
  emit_debug_overlays(&stroke, floor_id);
  emit_route_curves(&stroke, state, floor_id);
  emit_item_backings(&stroke, state, floor_id);
  sgl_end();

  emit_item_icons(&stroke, state, floor_id);

  emit_labels(&stroke, floor_id, fons, font_id);

  sgl_begin_triangles();
  emit_waypoint_visuals(&stroke, state, floor_id);
  sgl_end();

  emit_route_text(&stroke, state, floor_id, fons, font_id);

  emit_player_glow(&stroke, state);

  sgl_begin_triangles();
  emit_player_arrow(&stroke, state);
  emit_player_debug_overlay(&stroke, state);
  sgl_end();

  emit_map_reticle_cursor(&stroke, state);
  emit_item_hover_tooltip(&stroke, state, fons, font_id);
}
