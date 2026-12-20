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
#include "custom_stairs.h"
#include "item_atlas.h"
#include "items.h"
#include "math2d.h"
#include "re9_assets.h"
#include "render_map.h"
#include "theme.h"

#define IR_LABEL_MIN_PX 9
#define IR_LABEL_MAX_PX 40
#define IR_LABEL_ATLAS_PX 24
#define IR_LABEL_MAX_CHARS 128
#define IR_LABEL_MAX_LINES 6

static float map_vh_scale(const IrCamera* camera) {
  if (camera == NULL || !(camera->viewport_h > 1.0f)) {
    return 1.0f;
  }
  return ir_maxf(camera->viewport_h / 1080.0f, 0.55f);
}

static float map_cursor_radius_px(const IrCamera* camera) {
  return 45.0f * map_vh_scale(camera);
}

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

static IrRgba rgba_scale_rgb(IrRgba c, float factor) {
  const IrRgba out = {
    (uint8_t)ir_clampf((float)c.r * factor + 0.5f, 0.0f, 255.0f),
    (uint8_t)ir_clampf((float)c.g * factor + 0.5f, 0.0f, 255.0f),
    (uint8_t)ir_clampf((float)c.b * factor + 0.5f, 0.0f, 255.0f),
    c.a
  };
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
  if (re9_assets_has_door_bar()) {
    /* Handled in emit_re9_doors using the authentic RE9 door bar sprites. */
    return;
  }
  for (uint32_t i = 0; i < map->door_count; ++i) {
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
    IrRgba col = IR_COLOR_WHITE;
    if (door->color == DOOR_RED) {
      col = IR_COLOR_RE9_DOOR_LOCKED;
    } else if (door->color == DOOR_BLUE) {
      col = IR_COLOR_RE9_DOOR_OPEN;
    }
    emit_world_segment(stroke, ax, ay, bx, by, stroke->door_px, 0.0f, col);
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

  /* 1. Thick solid medium-light grey outer frame casing (matches shutter_1F_h.png
        and shutter_2F_v.png from reference/in-game-map.mp4). */
  const IrVec2 p0 = ir_v2_add(origin, ir_v2_scale(n, -half));
  const IrVec2 p1 = ir_v2_add(ir_v2_add(origin, ir_v2_scale(u, len)),
                              ir_v2_scale(n, -half));
  const IrVec2 p2 = ir_v2_add(ir_v2_add(origin, ir_v2_scale(u, len)),
                              ir_v2_scale(n, half));
  const IrVec2 p3 = ir_v2_add(origin, ir_v2_scale(n, half));
  emit_quad_xy(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y,
               IR_COLOR_SHUTTER_BORDER);

  /* 2. Inset dark hollow channel inside the thick grey casing. */
  const float frame = ir_clampf(bar_px * 0.24f, 1.0f, ir_minf(half * 0.72f, len * 0.22f));
  const float inner_half = ir_maxf(half - frame, 0.5f);
  const float x_lo = frame;
  const float x_hi = ir_maxf(len - frame, x_lo + 0.5f);
  const IrVec2 i0 = ir_v2_add(origin, ir_v2_add(ir_v2_scale(u, x_lo), ir_v2_scale(n, -inner_half)));
  const IrVec2 i1 = ir_v2_add(origin, ir_v2_add(ir_v2_scale(u, x_hi), ir_v2_scale(n, -inner_half)));
  const IrVec2 i2 = ir_v2_add(origin, ir_v2_add(ir_v2_scale(u, x_hi), ir_v2_scale(n, inner_half)));
  const IrVec2 i3 = ir_v2_add(origin, ir_v2_add(ir_v2_scale(u, x_lo), ir_v2_scale(n, inner_half)));
  emit_quad_xy(i0.x, i0.y, i1.x, i1.y, i2.x, i2.y, i3.x, i3.y,
               IR_COLOR_SHUTTER_BG);

  /* 3. Subtle thin center rail line lengthwise down the middle of the dark channel. */
  const IrVec2 r0 = ir_v2_add(origin, ir_v2_scale(u, x_lo));
  const IrVec2 r1 = ir_v2_add(origin, ir_v2_scale(u, x_hi));
  emit_screen_segment(stroke, r0.x, r0.y, r1.x, r1.y,
                      ir_maxf(bar_px * 0.08f, 0.9f), 0.0f,
                      IR_COLOR_SHUTTER_RAIL);

  /* 4. Bold crimson diagonal stripes clipped strictly inside the inner dark channel
        (matching the exact slant direction in shutter_1F_h.png & shutter_2F_v.png). */
  const float period = ir_clampf(bar_px * 1.12f, 5.0f, 24.0f);
  const float band = period * 0.24f;
  const float slant = inner_half * 0.72f;
  const float d_lo = x_lo - slant - period;
  const float d_hi = x_hi + slant + period;
  for (float c = d_lo; c <= d_hi; c += period) {
    IrVec2 poly[6];
    IrVec2 clipped[8];
    IrVec2 clipped2[8];
    poly[0] = ir_v2(c - slant, -inner_half);
    poly[1] = ir_v2(c + band - slant, -inner_half);
    poly[2] = ir_v2(c + band + slant, inner_half);
    poly[3] = ir_v2(c + slant, inner_half);
    int count = clip_poly_x(poly, 4, true, x_lo, clipped);
    count = clip_poly_x(clipped, count, false, x_hi, clipped2);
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
}

static bool stroke_reveal_bypass(const MapStroke* stroke) {
  if (stroke == NULL || stroke->app == NULL) {
    return true;
  }
  return stroke->app->debug_open || stroke->app->map_reveal.reveal_all;
}

static IrMapSectionStatus stroke_point_reveal_status(const MapStroke* stroke,
                                                     uint32_t floor_id,
                                                     float wx, float wy,
                                                     float margin) {
  if (stroke_reveal_bypass(stroke)) {
    return IR_MAP_SEC_ENTERED;
  }
  return map_reveal_point_status(&stroke->app->map_reveal, floor_id,
                                 wx, wy, margin);
}

static void emit_shutters(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id != floor_id) {
      continue;
    }
    const float mx = (sh->x0 + sh->x1) * 0.5f;
    const float my = (sh->y0 + sh->y1) * 0.5f;
    if (stroke_point_reveal_status(stroke, floor_id, mx, my, 12.0f) ==
        IR_MAP_SEC_LOCKED) {
      continue;
    }
    float sx0 = 0.0f;
    float sy0 = 0.0f;
    float sx1 = 0.0f;
    float sy1 = 0.0f;
    camera_world_to_screen(stroke->camera, sh->x0, sh->y0, &sx0, &sy0);
    camera_world_to_screen(stroke->camera, sh->x1, sh->y1, &sx1, &sy1);
    const float bar_px = ir_clampf(6.6f * stroke->pixels_per_world, 4.5f, 30.0f);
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

static int split_label_lines(const char* text, char lines[][IR_LABEL_MAX_CHARS],
                             int max_lines) {
  int count = 0;
  const char* p = text;
  while (p != NULL && *p != '\0' && count < max_lines) {
    size_t len = 0;
    while (*p != '\0' && *p != '\n' && *p != '\r') {
      if (len + 1 < IR_LABEL_MAX_CHARS) {
        lines[count][len++] = *p;
      }
      ++p;
    }
    lines[count][len] = '\0';
    if (len > 0) {
      count += 1;
    }
    if (*p == '\r') {
      ++p;
    }
    if (*p == '\n') {
      ++p;
    }
  }
  return count;
}

static float label_base_world(uint8_t size_class) {
  if (size_class == LABEL_SMALL) {
    return 7.6f;
  }
  if (size_class == LABEL_MAJOR) {
    return 9.6f;
  }
  return 8.6f;
}

static float label_smooth_px(const IrCamera* camera, uint8_t size_class) {
  const float ppw = camera_pixels_per_world(camera);
  const float vh_scale = map_vh_scale(camera);
  const float min_px = (float)IR_LABEL_MIN_PX * vh_scale;
  const float max_px = (float)IR_LABEL_MAX_PX * vh_scale;
  return ir_clampf(label_base_world(size_class) * ppw, min_px, max_px);
}

/* Render room labels at a fixed crisp high-res atlas size and GPU-scale
   smoothly around each label's center so zooming has zero integer-px stutter
   and preserves RE9's exact official line breaks. */
static void emit_labels(const MapStroke* stroke, uint32_t floor_id,
                        FONScontext* fons, int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  const IrMap* map = stroke->map;
  const float atlas_px = (float)IR_LABEL_ATLAS_PX;
  const float line_h = atlas_px * 1.12f;
  fonsSetFont(fons, font_id);
  fonsSetSize(fons, atlas_px);
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
  for (uint32_t i = 0; i < map->label_count; ++i) {
    const IrLabel* label = &map->labels[i];
    if (label->floor_id != floor_id) {
      continue;
    }
    const char* text = map->string_table + label->text_offset;
    if (text[0] == '\0') {
      continue;
    }
    const IrMapSectionStatus rev_st =
        stroke_point_reveal_status(stroke, floor_id, label->x, label->y, 14.0f);
    if (rev_st == IR_MAP_SEC_LOCKED) {
      continue;
    }
    const IrRgba lbl_col =
        (rev_st == IR_MAP_SEC_UNLOCKED) ? IR_COLOR_RE9_LABEL_MAPPED
                                        : IR_COLOR_LABEL;
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, label->x, label->y, &sx, &sy);
    if (sx < -400.0f || sy < -400.0f ||
        sx > stroke->camera->viewport_w + 400.0f ||
        sy > stroke->camera->viewport_h + 400.0f) {
      continue;
    }
    char lines[IR_LABEL_MAX_LINES][IR_LABEL_MAX_CHARS];
    const int line_count = split_label_lines(text, lines, IR_LABEL_MAX_LINES);
    if (line_count <= 0) {
      continue;
    }
    const float desired_px = label_smooth_px(stroke->camera, label->size_class);
    const float scale = desired_px / atlas_px;
    sgl_matrix_mode_modelview();
    sgl_push_matrix();
    sgl_translate(sx, sy, 0.0f);
    sgl_scale(scale, scale, 1.0f);
    for (int li = 0; li < line_count; ++li) {
      const float ly =
          ((float)li - (float)(line_count - 1) * 0.5f) * line_h;
      fonsSetColor(fons, sfons_rgba(IR_COLOR_LABEL_SHADOW.r,
                                    IR_COLOR_LABEL_SHADOW.g,
                                    IR_COLOR_LABEL_SHADOW.b,
                                    IR_COLOR_LABEL_SHADOW.a));
      fonsDrawText(fons, 1.4f, ly + 1.4f, lines[li], NULL);
      fonsSetColor(fons, sfons_rgba(lbl_col.r, lbl_col.g, lbl_col.b, lbl_col.a));
      fonsDrawText(fons, 0.0f, ly, lines[li], NULL);
    }
    sgl_pop_matrix();
  }
}

void render_map_prewarm_font(FONScontext* fons, int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  static const char* const printable =
      " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
      "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~\xE2\x80\x94\xE2\x80\xA2";
  static const float kPrewarmSizes[] = {
    10.0f, 12.0f, 13.5f, 14.0f, 15.0f, 16.0f, 18.0f, 20.0f, 22.0f,
    (float)IR_LABEL_ATLAS_PX
  };
  fonsSetFont(fons, font_id);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  for (size_t i = 0; i < sizeof(kPrewarmSizes) / sizeof(kPrewarmSizes[0]); ++i) {
    fonsSetSize(fons, kPrewarmSizes[i]);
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

static void emit_re9_section_piece(const MapStroke* stroke,
                                   const IrRe9MapPiece* pc,
                                   sg_view view,
                                   float r, float g, float b, float a) {
  if (a <= 0.002f) {
    return;
  }
  float sx0 = 0.0f;
  float sy0 = 0.0f;
  float sx1 = 0.0f;
  float sy1 = 0.0f;
  camera_world_to_screen(stroke->camera, pc->wx0, pc->wy0, &sx0, &sy0);
  camera_world_to_screen(stroke->camera, pc->wx1, pc->wy1, &sx1, &sy1);
  if (sx1 < -20.0f || sy1 < -20.0f ||
      sx0 > stroke->camera->viewport_w + 20.0f ||
      sy0 > stroke->camera->viewport_h + 20.0f) {
    return;
  }

  float tu0 = pc->u0;
  float tv0 = pc->v0;
  float tu1 = pc->u1;
  float tv1 = pc->v0;
  float tu2 = pc->u1;
  float tv2 = pc->v1;
  float tu3 = pc->u0;
  float tv3 = pc->v1;
  if (pc->uv_flags == 1u) {
    /* 90-degree clockwise UV rotation for vertical atlas strips (M030_001_060). */
    tu0 = pc->u0; tv0 = pc->v1;
    tu1 = pc->u0; tv1 = pc->v0;
    tu2 = pc->u1; tv2 = pc->v0;
    tu3 = pc->u1; tv3 = pc->v1;
  }

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_enable_texture();
  sgl_texture(view, re9_assets_sampler());
  sgl_begin_triangles();
  sgl_c4f(r, g, b, a);
  sgl_v2f_t2f(sx0, sy0, tu0, tv0);
  sgl_v2f_t2f(sx1, sy0, tu1, tv1);
  sgl_v2f_t2f(sx1, sy1, tu2, tv2);
  sgl_v2f_t2f(sx0, sy0, tu0, tv0);
  sgl_v2f_t2f(sx1, sy1, tu2, tv2);
  sgl_v2f_t2f(sx0, sy1, tu3, tv3);
  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

static void emit_re9_floor_map(const MapStroke* stroke, uint32_t floor_id) {
  if (re9_assets_has_section_atlases()) {
    const bool bypass = stroke_reveal_bypass(stroke);
    const IrMapRevealState* rev =
        stroke->app != NULL ? &stroke->app->map_reveal : NULL;

    const float mr = (float)IR_COLOR_RE9_ROOM_MAPPED_FILL.r / 255.0f;
    const float mg = (float)IR_COLOR_RE9_ROOM_MAPPED_FILL.g / 255.0f;
    const float mb = (float)IR_COLOR_RE9_ROOM_MAPPED_FILL.b / 255.0f;
    const float ma = (float)IR_COLOR_RE9_ROOM_MAPPED_FILL.a / 255.0f;

    const float mwr = (float)IR_COLOR_RE9_ROOM_MAPPED_WALL.r / 255.0f;
    const float mwg = (float)IR_COLOR_RE9_ROOM_MAPPED_WALL.g / 255.0f;
    const float mwb = (float)IR_COLOR_RE9_ROOM_MAPPED_WALL.b / 255.0f;
    const float mwa = (float)IR_COLOR_RE9_ROOM_MAPPED_WALL.a / 255.0f;

    const float er = (float)IR_COLOR_RE9_ROOM_ENTERED_TINT.r / 255.0f;
    const float eg = (float)IR_COLOR_RE9_ROOM_ENTERED_TINT.g / 255.0f;
    const float eb = (float)IR_COLOR_RE9_ROOM_ENTERED_TINT.b / 255.0f;
    const float ea = (float)IR_COLOR_RE9_ROOM_ENTERED_TINT.a / 255.0f;

    /* Pass 1: Room interiors (blank flat color when UNLOCKED, detailed texture when ENTERED). */
    for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
      const IrRe9MapSectionDef* sec = map_reveal_get_section(i);
      if (sec == NULL || sec->floor_id != floor_id) {
        continue;
      }
      const IrMapSectionStatus st =
          bypass ? IR_MAP_SEC_ENTERED : map_reveal_section_status(rev, i);
      if (st == IR_MAP_SEC_LOCKED) {
        continue;
      }
      const float u_a = bypass ? 1.0f : (rev != NULL ? rev->unlock_alpha[i] : 1.0f);
      const float e_a = bypass ? 1.0f : (rev != NULL ? rev->enter_alpha[i] : 1.0f);
      const float blank_a = ma * u_a * (1.0f - e_a);
      const float detail_a = ea * e_a;

      for (uint32_t p = 0u; p < sec->fill_count; ++p) {
        const IrRe9MapPiece* pc = &sec->fill_pieces[p];
        if (blank_a > 0.004f) {
          emit_re9_section_piece(stroke, pc,
                                 re9_assets_section_mask_view(pc->atlas_id),
                                 mr, mg, mb, blank_a);
        }
        if (st == IR_MAP_SEC_ENTERED && detail_a > 0.004f) {
          emit_re9_section_piece(stroke, pc,
                                 re9_assets_section_fill_view(pc->atlas_id),
                                 er, eg, eb, detail_a);
        }
      }
    }

    /* Pass 2: Room wall outlines drawn crisply over all interiors. */
    for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
      const IrRe9MapSectionDef* sec = map_reveal_get_section(i);
      if (sec == NULL || sec->floor_id != floor_id) {
        continue;
      }
      const IrMapSectionStatus st =
          bypass ? IR_MAP_SEC_ENTERED : map_reveal_section_status(rev, i);
      if (st == IR_MAP_SEC_LOCKED) {
        continue;
      }
      const float u_a = bypass ? 1.0f : (rev != NULL ? rev->unlock_alpha[i] : 1.0f);
      const float e_a = bypass ? 1.0f : (rev != NULL ? rev->enter_alpha[i] : 1.0f);
      const float wr = mwr + (er - mwr) * e_a;
      const float wg = mwg + (eg - mwg) * e_a;
      const float wb = mwb + (eb - mwb) * e_a;
      const float wa = (mwa + (ea - mwa) * e_a) * u_a;

      for (uint32_t p = 0u; p < sec->line_count; ++p) {
        const IrRe9MapPiece* pc = &sec->line_pieces[p];
        emit_re9_section_piece(stroke, pc,
                               re9_assets_section_line_view(pc->atlas_id),
                               wr, wg, wb, wa);
      }
    }
    return;
  }

  /* Fallback to single composite floor texture if per-room atlases are absent. */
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
  sgl_c4f(0.56f, 0.56f, 0.54f, 0.96f);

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

/* Official RE9 door bar sprites from ui2500_0_iam.png (door_bar / door_bar_long).
   Measured from reference/in-game-map.mp4: visual bar is ~3.9 x 11.75 world units
   (~12x36 px at default zoom, ~15.5x47 px at max zoom, ~4x11.7 px at min zoom).
   Because door_bar.png has 1px transparent padding on each edge (10/12 width, 26/28
   height), quad dimensions compensate for the transparent border. */
static void emit_re9_doors(const MapStroke* stroke, uint32_t floor_id) {
  if (!re9_assets_has_door_bar()) {
    return;
  }
  const IrMap* map = stroke->map;
  const float ppw = stroke->pixels_per_world;
  const float bar_thick_px = ir_maxf(4.65f * ppw, 3.6f);
  for (uint32_t i = 0; i < map->door_count; ++i) {
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != floor_id) {
      continue;
    }
    const float dmx = (door->x0 + door->x1) * 0.5f;
    const float dmy = (door->y0 + door->y1) * 0.5f;
    if (stroke_point_reveal_status(stroke, floor_id, dmx, dmy, 12.0f) ==
        IR_MAP_SEC_LOCKED) {
      continue;
    }
    const float wdx = door->x1 - door->x0;
    const float wdy = door->y1 - door->y0;
    const float world_len = sqrtf(wdx * wdx + wdy * wdy);
    if (world_len <= 1e-4f) {
      continue;
    }
    float sx0 = 0.0f;
    float sy0 = 0.0f;
    float sx1 = 0.0f;
    float sy1 = 0.0f;
    camera_world_to_screen(stroke->camera, door->x0, door->y0, &sx0, &sy0);
    camera_world_to_screen(stroke->camera, door->x1, door->y1, &sx1, &sy1);
    const float cx = (sx0 + sx1) * 0.5f;
    const float cy = (sy0 + sy1) * 0.5f;
    const float sdx = sx1 - sx0;
    const float sdy = sy1 - sy0;
    /* door_bar.png is vertical (tall along Y), so rotate by atan2(dy, dx) - PI/2. */
    const float angle = atan2f(sdy, sdx) - IR_PI * 0.5f;
    IrRgba col = IR_COLOR_WHITE;
    if (door->color == DOOR_RED) {
      col = IR_COLOR_RE9_DOOR_LOCKED;
    } else if (door->color == DOOR_BLUE) {
      col = IR_COLOR_RE9_DOOR_OPEN;
    }
    /* Span the full collision doorway between both wall jambs; compensate for
       door_bar.png's 1px transparent border (26 opaque rows out of 28) so the
       opaque bar edges meet the collision wall endpoints cleanly on every door. */
    const float quad_len_px = ir_maxf(world_len * (28.0f / 26.0f) * ppw, 8.0f);
    const sg_view view = re9_assets_door_bar_view();
    const float half_w = bar_thick_px * 0.5f;
    const float half_h = quad_len_px * 0.5f;
    emit_textured_rotated_quad(view, cx, cy, half_w, half_h, angle,
                               (float)col.r / 255.0f, (float)col.g / 255.0f,
                               (float)col.b / 255.0f, (float)col.a / 255.0f);
  }
}

/* Official RE9 ladder sprite from ui2500_0_iam.png (constant screen size). */
static void emit_re9_portals(const MapStroke* stroke, uint32_t floor_id) {
  if (!re9_assets_has_ladder()) {
    return;
  }
  const IrMap* map = stroke->map;
  for (uint32_t i = 0; i < map->portal_count; ++i) {
    const IrPortal* p = &map->portals[i];
    if (p->floor_id != floor_id || p->portal_kind != PORTAL_LADDER) {
      continue;
    }
    if (stroke_point_reveal_status(stroke, floor_id, p->x, p->y, 12.0f) ==
        IR_MAP_SEC_LOCKED) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, p->x, p->y, &sx, &sy);
    emit_textured_rotated_quad(re9_assets_ladder_view(), sx, sy,
                               12.5f, 15.5f, p->icon_angle,
                               0.92f, 0.92f, 0.88f, 0.95f);
  }
}

/* Multi-band soft outward-feathered radial pulse with crisp dark eclipse core,
   matching the measured RE9 pulse profile in reference/in-game-map.mp4 (49.5s-50.7s). */
static void emit_player_feathered_pulse(float cx, float cy,
                                        float inner_r, float outer_r,
                                        float r, float g, float b,
                                        float peak_alpha, float core_dark_alpha) {
  if (outer_r <= inner_r + 0.25f || peak_alpha <= 0.002f) {
    return;
  }
  const int segs = 64;
  const int bands = 8;
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Crisp dark interior disc inside inner_r giving RE9's signature high-contrast
     eclipse ring behind the player arrow. */
  if (inner_r > 2.0f && core_dark_alpha > 0.005f) {
    const IrRgba dc = IR_COLOR_RE9_PULSE_CORE;
    const float dr = (float)dc.r / 255.0f;
    const float dg = (float)dc.g / 255.0f;
    const float db = (float)dc.b / 255.0f;
    sgl_c4f(dr, dg, db, core_dark_alpha);
    for (int i = 0; i < segs; ++i) {
      const float th0 = (float)i * (2.0f * IR_PI / (float)segs);
      const float th1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
      sgl_v2f(cx, cy);
      sgl_v2f(cx + cosf(th0) * inner_r, cy + sinf(th0) * inner_r);
      sgl_v2f(cx + cosf(th1) * inner_r, cy + sinf(th1) * inner_r);
    }
  }

  /* Smooth outward Gaussian glow from sharp inner_r edge to soft outer_r tail. */
  for (int bi = 0; bi < bands; ++bi) {
    const float u0 = (float)bi / (float)bands;
    const float u1 = (float)(bi + 1) / (float)bands;
    const float r0 = inner_r + (outer_r - inner_r) * u0;
    const float r1 = inner_r + (outer_r - inner_r) * u1;
    const float a0 = peak_alpha * expf(-3.4f * powf(u0, 1.45f)) * (1.0f - u0 * u0);
    const float a1 = peak_alpha * expf(-3.4f * powf(u1, 1.45f)) * (1.0f - u1 * u1);
    for (int i = 0; i < segs; ++i) {
      const float th0 = (float)i * (2.0f * IR_PI / (float)segs);
      const float th1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
      const float c0 = cosf(th0);
      const float s0 = sinf(th0);
      const float c1 = cosf(th1);
      const float s1 = sinf(th1);
      sgl_c4f(r, g, b, a0);
      sgl_v2f(cx + c0 * r0, cy + s0 * r0);
      sgl_c4f(r, g, b, a1);
      sgl_v2f(cx + c0 * r1, cy + s0 * r1);
      sgl_v2f(cx + c1 * r1, cy + s1 * r1);
      sgl_c4f(r, g, b, a0);
      sgl_v2f(cx + c0 * r0, cy + s0 * r0);
      sgl_c4f(r, g, b, a1);
      sgl_v2f(cx + c1 * r1, cy + s1 * r1);
      sgl_c4f(r, g, b, a0);
      sgl_v2f(cx + c1 * r0, cy + s1 * r0);
    }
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
  const float heading = player->heading + state->aim.recoil_rot_offset;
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

/* Authentic RE9 player arrow (+25% size: 92.5px quad -> ~27x40px dart at 1080p)
   and longer, wider radial pulse (1.75s active / 2.80s cycle) so the crisp inner
   edge reaches the 45px cursor circle around Grace and the soft outer blur sweeps
   well past it. */
static void emit_player_glow(const MapStroke* stroke, const AppState* state) {
  if (state->active_floor != state->player.floor_id) {
    return;
  }
  float px = 0.0f;
  float py = 0.0f;
  camera_world_to_screen(stroke->camera, state->player.x, state->player.y,
                         &px, &py);
  const float vh_scale = map_vh_scale(stroke->camera);

  if (re9_assets_has_player_arrow()) {
    const double t_sec = stm_sec(stm_now());
    const float cycle = (float)fmod(t_sec, 2.80);
    const float active_dur = 1.75f;
    const float arrow_px = 92.5f * vh_scale;

    if (cycle < active_dur) {
      const float u = cycle / active_dur;
      const float inner_r = (6.0f + 43.0f * powf(u, 0.90f)) * vh_scale;
      const float glow_band = (26.0f + 12.0f * u) * vh_scale;
      const float outer_r = inner_r + glow_band;
      float env = 1.0f;
      if (u < 0.18f) {
        env = u / 0.18f;
        env = env * (2.0f - env);
      } else if (u > 0.52f) {
        const float f = (1.0f - u) / (1.0f - 0.52f);
        env = f * f;
      }
      const IrRgba pcol = IR_COLOR_RE9_PLAYER_PULSE;
      const float pr = (float)pcol.r / 255.0f;
      const float pg = (float)pcol.g / 255.0f;
      const float pb = (float)pcol.b / 255.0f;
      const float core_dark = 0.58f * env * ir_clampf((u - 0.05f) / 0.14f, 0.0f, 1.0f);
      emit_player_feathered_pulse(px, py, inner_r, outer_r,
                                  pr, pg, pb, 0.46f * env, core_dark);
    }

    /* Layer 2: tex_player (player_arrow.png, points UP -Y -> rotate heading + PI/2). */
    const IrRgba tint = IR_COLOR_RE9_PLAYER_TINT;
    const float half_arrow = arrow_px * 0.5f;
    emit_textured_rotated_quad(re9_assets_player_arrow_view(), px, py,
                               half_arrow, half_arrow,
                               state->player.heading +
                                   state->aim.recoil_rot_offset + IR_PI * 0.5f,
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
  const float glow_r = 32.0f * vh_scale;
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

static void emit_gradient_segment(float x0, float y0, float x1, float y1,
                                  float thickness,
                                  float r, float g, float b,
                                  float a0, float a1) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1e-6f) {
    return;
  }
  const float nx = (-dy / len) * thickness * 0.5f;
  const float ny = (dx / len) * thickness * 0.5f;
  sgl_c4f(r, g, b, a0);
  sgl_v2f(x0 + nx, y0 + ny);
  sgl_c4f(r, g, b, a1);
  sgl_v2f(x1 + nx, y1 + ny);
  sgl_v2f(x1 - nx, y1 - ny);
  sgl_c4f(r, g, b, a0);
  sgl_v2f(x0 + nx, y0 + ny);
  sgl_c4f(r, g, b, a1);
  sgl_v2f(x1 - nx, y1 - ny);
  sgl_c4f(r, g, b, a0);
  sgl_v2f(x0 - nx, y0 - ny);
}

/* Vector-crisp RE9 map reticle cursor (+25% size: 45px radius circle, 2.3px
   outline, 4 short inward cardinal ticks, 4 fading outward cardinal rays).
   Appearance stays constant regardless of item hover. */
static void emit_map_reticle_cursor(const MapStroke* stroke,
                                    const AppState* state) {
  if (!state->map_cursor_active || !state->mouse_seen) {
    return;
  }
  const float mx = state->mouse_x;
  const float my = state->mouse_y;
  const float vh_scale = map_vh_scale(stroke->camera);
  const float ring_r = map_cursor_radius_px(stroke->camera);
  const float ring_thick = 2.3f * vh_scale;
  const float ray_thick = 2.0f * vh_scale;
  const float tick_in = 7.0f * vh_scale;
  const float ray_mid = ring_r + 22.0f * vh_scale;
  const float ray_end = ring_r + 52.0f * vh_scale;
  const IrRgba col = IR_COLOR_RE9_MAP_CURSOR;
  const float cr = (float)col.r / 255.0f;
  const float cg = (float)col.g / 255.0f;
  const float cb = (float)col.b / 255.0f;
  const float ca = (float)col.a / 255.0f;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Crisp circle ring (smooth annulus quads). */
  const int segs = 64;
  const float r_in = ring_r - ring_thick * 0.5f;
  const float r_out = ring_r + ring_thick * 0.5f;
  sgl_c4f(cr, cg, cb, ca);
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    const float c0 = cosf(a0);
    const float s0 = sinf(a0);
    const float c1 = cosf(a1);
    const float s1 = sinf(a1);
    sgl_v2f(mx + c0 * r_in, my + s0 * r_in);
    sgl_v2f(mx + c0 * r_out, my + s0 * r_out);
    sgl_v2f(mx + c1 * r_out, my + s1 * r_out);
    sgl_v2f(mx + c0 * r_in, my + s0 * r_in);
    sgl_v2f(mx + c1 * r_out, my + s1 * r_out);
    sgl_v2f(mx + c1 * r_in, my + s1 * r_in);
  }

  /* 4 cardinal inward ticks + 4 outward opacity-fading cardinal lines. */
  static const float kDirX[4] = { 0.0f, 1.0f, 0.0f, -1.0f };
  static const float kDirY[4] = { -1.0f, 0.0f, 1.0f, 0.0f };
  for (int d = 0; d < 4; ++d) {
    const float dx = kDirX[d];
    const float dy = kDirY[d];
    /* Short inward tick inside ring edge */
    emit_gradient_segment(mx + dx * (ring_r - tick_in),
                          my + dy * (ring_r - tick_in),
                          mx + dx * ring_r, my + dy * ring_r,
                          ray_thick, cr, cg, cb, ca * 0.72f, ca);
    /* Outward cardinal ray fading smoothly from ring edge to transparent tip */
    emit_gradient_segment(mx + dx * ring_r, my + dy * ring_r,
                          mx + dx * ray_mid, my + dy * ray_mid,
                          ray_thick, cr, cg, cb, ca * 0.92f, ca * 0.36f);
    emit_gradient_segment(mx + dx * ray_mid, my + dy * ray_mid,
                          mx + dx * ray_end, my + dy * ray_end,
                          ray_thick, cr, cg, cb, ca * 0.36f, 0.0f);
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
  static const char* const fallback[3] = { "1F", "2F", "3F" };
  if (state != NULL && state->map_loaded && floor_id < state->map.floor_count) {
    size_t len = 0;
    if (buffer != NULL && cap > 0) {
      buffer[0] = '\0';
      str_append(buffer, &len, cap, state->map.floors[floor_id].short_name);
      return buffer;
    }
    return state->map.floors[floor_id].short_name;
  }
  return floor_id < 3 ? fallback[floor_id] : "?";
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

/* Item icons stay constant screen size across all zoom levels (RE9 behavior). */
static float map_item_icon_px(const AppState* state, const IrCamera* camera) {
  if (state != NULL && state->custom_map_mode) {
    return 1.8f * 23.8f * map_vh_scale(camera);
  }
  return 23.8f * map_vh_scale(camera);
}

/* Trigger item hover as soon as ANY part of the cursor circle touches the item icon
   (circle-circle intersection: cursor_radius + item_icon_radius). */
int32_t render_map_pick_item(const AppState* state, float logical_x,
                             float logical_y) {
  if (state == NULL || !state->map_loaded) {
    return -1;
  }
  const float icon_px = map_item_icon_px(state, &state->camera);
  const float cursor_r = map_cursor_radius_px(&state->camera);
  const float hit_r = cursor_r + icon_px * 0.50f;
  const float hit_r2 = hit_r * hit_r;
  int32_t best = -1;
  float best_d2 = hit_r2;
  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (!items_is_visible(&state->item_world, it) ||
        (uint32_t)it->floor_id != state->active_floor) {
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

/* No dark disc or yellow hover circle border around item icons (RE9 clean look). */
static void emit_item_backings(const MapStroke* stroke, const AppState* state,
                               uint32_t floor_id) {
  (void)stroke;
  (void)state;
  (void)floor_id;
}

static void emit_item_icons(const MapStroke* stroke, const AppState* state,
                            uint32_t floor_id) {
  if (!item_atlas_ready()) {
    return;
  }
  const float icon_px = map_item_icon_px(state, stroke->camera);
  const float vw = stroke->camera->viewport_w;
  const float vh = stroke->camera->viewport_h;

  sgl_push_pipeline();
  sgl_load_pipeline(item_atlas_sgl_pipeline());
  sgl_enable_texture();
  sgl_texture(item_atlas_view(), item_atlas_sampler());
  sgl_begin_triangles();
  sgl_c4f(1.0f, 1.0f, 1.0f, 0.98f);

  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (!items_is_visible(&state->item_world, it) ||
        (uint32_t)it->floor_id != floor_id) {
      continue;
    }
    const IrItemDef* def = items_get_def(it->def_id);
    if (def == NULL) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, it->x, it->y, &sx, &sy);
    const float margin = ir_maxf(48.0f, icon_px);
    if (sx < -margin || sy < -margin || sx > vw + margin || sy > vh + margin) {
      continue;
    }
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    if (!item_atlas_get_uv(it->def_id, def, &u0, &v0, &u1, &v1)) {
      continue;
    }
    const float half = icon_px * 0.50f;
    const float x0 = sx - half;
    const float y0 = sy - half;
    const float x1 = sx + half;
    const float y1 = sy + half;

    sgl_v2f_t2f(x0, y0, u0, v0);
    sgl_v2f_t2f(x1, y0, u1, v0);
    sgl_v2f_t2f(x1, y1, u1, v1);

    sgl_v2f_t2f(x0, y0, u0, v0);
    sgl_v2f_t2f(x1, y1, u1, v1);
    sgl_v2f_t2f(x0, y1, u0, v1);
  }

  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

/* Crisp white circle outline + single expanding white glow pulse when Grace is
   within reveal distance (but not yet within pickup distance, where it switches
   to the [X] pickup prompt). */
static void emit_item_reveal_rings(const MapStroke* stroke, const AppState* state,
                                   uint32_t floor_id) {
  if (state->inventory_open || state->show_quit_modal ||
      state->mode != IR_MODE_PLAY) {
    return;
  }
  const float vh_scale = map_vh_scale(stroke->camera);
  const float icon_px = map_item_icon_px(state, stroke->camera);
  const float ring_r = icon_px * 0.56f;
  const float ring_thick = 1.8f * vh_scale;
  const float r_in = ring_r - ring_thick * 0.5f;
  const float r_out = ring_r + ring_thick * 0.5f;
  const IrRgba white = IR_COLOR_RE9_MENU_WHITE;
  const float wr = (float)white.r / 255.0f;
  const float wg = (float)white.g / 255.0f;
  const float wb = (float)white.b / 255.0f;

  bool any = false;
  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (!it->collected && it->revealed && it->reveal_in_range &&
        (uint32_t)it->floor_id == floor_id &&
        (int32_t)i != state->nearby_item_id) {
      any = true;
      break;
    }
  }
  if (!any) {
    return;
  }

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  const int segs = 40;
  for (uint32_t i = 0; i < state->item_world.count; ++i) {
    const IrMapItem* it = &state->item_world.items[i];
    if (it->collected || !it->revealed || !it->reveal_in_range ||
        (uint32_t)it->floor_id != floor_id ||
        (int32_t)i == state->nearby_item_id) {
      continue;
    }
    float sx = 0.0f;
    float sy = 0.0f;
    camera_world_to_screen(stroke->camera, it->x, it->y, &sx, &sy);

    /* Single expanding soft white glow pulse when first entering reveal distance. */
    if (it->reveal_pulse_timer > 0.0f) {
      const float u = 1.0f - ir_clampf(it->reveal_pulse_timer / 0.55f, 0.0f, 1.0f);
      const float pulse_outer = ring_r + (6.0f + 16.0f * u) * vh_scale;
      const float fade = (1.0f - u) * (1.0f - u);
      const float peak_a = 0.62f * fade;
      const int bands = 4;
      for (int bi = 0; bi < bands; ++bi) {
        const float b0 = (float)bi / (float)bands;
        const float b1 = (float)(bi + 1) / (float)bands;
        const float pr0 = ring_r + (pulse_outer - ring_r) * b0;
        const float pr1 = ring_r + (pulse_outer - ring_r) * b1;
        const float a0 = peak_a * powf(1.0f - b0, 1.8f);
        const float a1 = peak_a * powf(1.0f - b1, 1.8f);
        for (int s = 0; s < segs; ++s) {
          const float th0 = (float)s * (2.0f * IR_PI / (float)segs);
          const float th1 = (float)(s + 1) * (2.0f * IR_PI / (float)segs);
          const float c0 = cosf(th0), s0 = sinf(th0);
          const float c1 = cosf(th1), s1 = sinf(th1);
          sgl_c4f(wr, wg, wb, a0); sgl_v2f(sx + c0 * pr0, sy + s0 * pr0);
          sgl_c4f(wr, wg, wb, a1); sgl_v2f(sx + c0 * pr1, sy + s0 * pr1);
          sgl_v2f(sx + c1 * pr1, sy + s1 * pr1);
          sgl_c4f(wr, wg, wb, a0); sgl_v2f(sx + c0 * pr0, sy + s0 * pr0);
          sgl_c4f(wr, wg, wb, a1); sgl_v2f(sx + c1 * pr1, sy + s1 * pr1);
          sgl_c4f(wr, wg, wb, a0); sgl_v2f(sx + c1 * pr0, sy + s1 * pr0);
        }
      }
    }

    /* Persistent crisp white circle outline while in reveal range. */
    sgl_c4f(wr, wg, wb, 0.92f);
    for (int s = 0; s < segs; ++s) {
      const float th0 = (float)s * (2.0f * IR_PI / (float)segs);
      const float th1 = (float)(s + 1) * (2.0f * IR_PI / (float)segs);
      const float c0 = cosf(th0), s0 = sinf(th0);
      const float c1 = cosf(th1), s1 = sinf(th1);
      sgl_v2f(sx + c0 * r_in, sy + s0 * r_in);
      sgl_v2f(sx + c0 * r_out, sy + s0 * r_out);
      sgl_v2f(sx + c1 * r_out, sy + s1 * r_out);
      sgl_v2f(sx + c0 * r_in, sy + s0 * r_in);
      sgl_v2f(sx + c1 * r_out, sy + s1 * r_out);
      sgl_v2f(sx + c1 * r_in, sy + s1 * r_in);
    }
  }

  sgl_end();
  sgl_pop_pipeline();
}

/* Shared feathered horizontal dark gradient ribbon + crisp centered label used
   by both the item hover tooltip and the in-world [X] pickup prompt. */
static void emit_feathered_ribbon_label(float cx, float cy, const char* title,
                                        float ease, float vh_scale,
                                        FONScontext* fons, int font_id) {
  if (title == NULL || title[0] == '\0' || ease <= 0.004f) {
    return;
  }
  const float font_px = 16.0f * vh_scale;
  float title_w = (float)strlen(title) * 8.5f * vh_scale;
  if (fons != NULL && font_id != FONS_INVALID) {
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, font_px);
    title_w = fonsTextBounds(fons, 0.0f, 0.0f, title, NULL, NULL);
  }
  const float core_half_w = title_w * 0.5f + 20.0f * vh_scale;
  const float feather_w = 44.0f * vh_scale;
  const float ribbon_h = 28.0f * vh_scale;
  const float top_y = cy - ribbon_h * 0.5f;
  const float bot_y = cy + ribbon_h * 0.5f;

  const IrRgba bg = IR_COLOR_RE9_TOOLTIP_BG;
  const float br = (float)bg.r / 255.0f;
  const float bg_g = (float)bg.g / 255.0f;
  const float bb = (float)bg.b / 255.0f;
  const float ba = ((float)bg.a / 255.0f) * ease;

  const float lx0 = cx - core_half_w - feather_w;
  const float lx1 = cx - core_half_w;
  const float rx0 = cx + core_half_w;
  const float rx1 = cx + core_half_w + feather_w;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Left fade wing */
  sgl_c4f(br, bg_g, bb, 0.0f); sgl_v2f(lx0, top_y);
  sgl_c4f(br, bg_g, bb, ba);   sgl_v2f(lx1, top_y);
  sgl_v2f(lx1, bot_y);
  sgl_c4f(br, bg_g, bb, 0.0f); sgl_v2f(lx0, top_y);
  sgl_c4f(br, bg_g, bb, ba);   sgl_v2f(lx1, bot_y);
  sgl_c4f(br, bg_g, bb, 0.0f); sgl_v2f(lx0, bot_y);

  /* Center solid band */
  sgl_c4f(br, bg_g, bb, ba);
  sgl_v2f(lx1, top_y); sgl_v2f(rx0, top_y); sgl_v2f(rx0, bot_y);
  sgl_v2f(lx1, top_y); sgl_v2f(rx0, bot_y); sgl_v2f(lx1, bot_y);

  /* Right fade wing */
  sgl_c4f(br, bg_g, bb, ba);   sgl_v2f(rx0, top_y);
  sgl_c4f(br, bg_g, bb, 0.0f); sgl_v2f(rx1, top_y);
  sgl_v2f(rx1, bot_y);
  sgl_c4f(br, bg_g, bb, ba);   sgl_v2f(rx0, top_y);
  sgl_c4f(br, bg_g, bb, 0.0f); sgl_v2f(rx1, bot_y);
  sgl_c4f(br, bg_g, bb, ba);   sgl_v2f(rx0, bot_y);

  sgl_end();
  sgl_pop_pipeline();

  if (fons != NULL && font_id != FONS_INVALID) {
    const uint8_t ta = (uint8_t)floorf(242.0f * ease + 0.5f);
    fonsSetFont(fons, font_id);
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    fonsSetSize(fons, font_px);
    fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_TEXT.r, IR_COLOR_RE9_TEXT.g,
                                  IR_COLOR_RE9_TEXT.b, ta));
    fonsDrawText(fons, cx, cy, title, NULL);
  }
}

/* In-world pickup prompt above the nearest item within pickup range:
   small white filled circle (~ink ribbon size) with black 'X', small white downward
   arrowhead pointing to the item, 0.5s pulsing soft outer white glow (shrinking to
   50% max opacity), and item name ribbon to the right. */
static void emit_nearby_pickup_prompt(const MapStroke* stroke,
                                      const AppState* state, FONScontext* fons,
                                      int font_id) {
  if (state->inventory_open || state->show_quit_modal ||
      state->mode != IR_MODE_PLAY || state->nearby_item_id < 0 ||
      (uint32_t)state->nearby_item_id >= state->item_world.count) {
    return;
  }
  const IrMapItem* it = &state->item_world.items[state->nearby_item_id];
  if (!items_is_visible(&state->item_world, it) ||
      (uint32_t)it->floor_id != state->active_floor) {
    return;
  }
  const IrItemDef* def = items_get_def(it->def_id);
  if (def == NULL) {
    return;
  }

  float sx = 0.0f;
  float sy = 0.0f;
  camera_world_to_screen(stroke->camera, it->x, it->y, &sx, &sy);
  const float vh_scale = map_vh_scale(stroke->camera);
  const float icon_px = map_item_icon_px(state, stroke->camera);
  const float r = 11.5f * vh_scale;
  const float cx = sx;
  const float cy = sy - icon_px * 0.55f - r - 8.5f * vh_scale;

  /* 0.5s pulsing soft outer glow (max radius -> shrinks back to 50% max opacity). */
  const double t_sec = stm_sec(stm_now());
  const float phase = 0.5f + 0.5f * sinf((float)t_sec * (2.0f * IR_PI / 0.50f));
  const float glow_r = r + (4.5f + 9.0f * phase) * vh_scale;
  const float glow_max_a = 0.54f;
  const float glow_a = glow_max_a * (0.50f + 0.50f * phase);

  const IrRgba white = IR_COLOR_RE9_MENU_WHITE;
  const float wr = (float)white.r / 255.0f;
  const float wg = (float)white.g / 255.0f;
  const float wb = (float)white.b / 255.0f;

  /* 1. Item name ribbon to the right of the white X circle (drawn first so its
        left feather never dims the crisp white X circle). */
  char title[96];
  if (it->quantity > 1u) {
    snprintf(title, sizeof(title), "%s (x%u)", def->name, (unsigned)it->quantity);
  } else {
    snprintf(title, sizeof(title), "%s", def->name);
  }
  const float font_px = 16.0f * vh_scale;
  float title_w = (float)strlen(title) * 8.5f * vh_scale;
  if (fons != NULL && font_id != FONS_INVALID) {
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, font_px);
    title_w = fonsTextBounds(fons, 0.0f, 0.0f, title, NULL, NULL);
  }
  const float ribbon_cx = cx + r + 26.0f * vh_scale + title_w * 0.5f;
  emit_feathered_ribbon_label(ribbon_cx, cy, title, 1.0f, vh_scale, fons, font_id);

  /* 2. Soft pulsing outer white glow annulus (4 smooth falloff bands). */
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  const int segs = 40;
  const int bands = 4;
  for (int bi = 0; bi < bands; ++bi) {
    const float u0 = (float)bi / (float)bands;
    const float u1 = (float)(bi + 1) / (float)bands;
    const float r0 = r + (glow_r - r) * u0;
    const float r1 = r + (glow_r - r) * u1;
    const float a0 = glow_a * powf(1.0f - u0, 1.8f);
    const float a1 = glow_a * powf(1.0f - u1, 1.8f);
    for (int i = 0; i < segs; ++i) {
      const float th0 = (float)i * (2.0f * IR_PI / (float)segs);
      const float th1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
      const float c0 = cosf(th0), s0 = sinf(th0);
      const float c1 = cosf(th1), s1 = sinf(th1);
      sgl_c4f(wr, wg, wb, a0); sgl_v2f(cx + c0 * r0, cy + s0 * r0);
      sgl_c4f(wr, wg, wb, a1); sgl_v2f(cx + c0 * r1, cy + s0 * r1);
      sgl_v2f(cx + c1 * r1, cy + s1 * r1);
      sgl_c4f(wr, wg, wb, a0); sgl_v2f(cx + c0 * r0, cy + s0 * r0);
      sgl_c4f(wr, wg, wb, a1); sgl_v2f(cx + c1 * r1, cy + s1 * r1);
      sgl_c4f(wr, wg, wb, a0); sgl_v2f(cx + c1 * r0, cy + s1 * r0);
    }
  }

  /* 3. Small white downward arrowhead pointing from the circle to the item. */
  const float aw = 4.6f * vh_scale;
  const float ay_top = cy + r - 1.2f * vh_scale;
  const float ay_tip = cy + r + 6.5f * vh_scale;
  sgl_c4f(wr, wg, wb, 1.0f);
  sgl_v2f(cx - aw, ay_top);
  sgl_v2f(cx + aw, ay_top);
  sgl_v2f(cx, ay_tip);

  /* 4. Crisp pure-white filled circle. */
  for (int i = 0; i < segs; ++i) {
    const float th0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float th1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_v2f(cx, cy);
    sgl_v2f(cx + cosf(th0) * r, cy + sinf(th0) * r);
    sgl_v2f(cx + cosf(th1) * r, cy + sinf(th1) * r);
  }

  /* 5. Crisp black 'X' centered inside the white circle. */
  const float arm = r * 0.43f;
  const float x_thick = 2.3f * vh_scale;
  const IrRgba blk = IR_COLOR_BG;
  const float kr = (float)blk.r / 255.0f;
  const float kg = (float)blk.g / 255.0f;
  const float kb = (float)blk.b / 255.0f;
  emit_gradient_segment(cx - arm, cy - arm, cx + arm, cy + arm,
                        x_thick, kr, kg, kb, 1.0f, 1.0f);
  emit_gradient_segment(cx + arm, cy - arm, cx - arm, cy + arm,
                        x_thick, kr, kg, kb, 1.0f, 1.0f);

  sgl_end();
  sgl_pop_pipeline();
}

/* Authentic RE9 hover label (sec_083.png / ref_hover_anim_sheet.png):
   centered below the map cursor with a feathered horizontal dark gradient ribbon
   and smooth fade + subtle upward slide animation. */
static void emit_item_hover_tooltip(const MapStroke* stroke,
                                    const AppState* state, FONScontext* fons,
                                    int font_id) {
  if (state->inventory_open || state->show_quit_modal ||
      state->hover_label_alpha <= 0.005f ||
      state->hover_label_item_id < 0 ||
      (uint32_t)state->hover_label_item_id >= state->item_world.count) {
    return;
  }
  /* Avoid duplicating the name when the in-world [X] pickup prompt is already showing
     for this exact item. */
  if (state->mode == IR_MODE_PLAY &&
      state->nearby_item_id == state->hover_label_item_id) {
    return;
  }
  const IrMapItem* it = &state->item_world.items[state->hover_label_item_id];
  if (!items_is_visible(&state->item_world, it) ||
      (uint32_t)it->floor_id != state->active_floor) {
    return;
  }
  const IrItemDef* def = items_get_def(it->def_id);
  if (def == NULL) {
    return;
  }

  const float vh_scale = map_vh_scale(stroke->camera);
  const float alpha = ir_clampf(state->hover_label_alpha, 0.0f, 1.0f);
  const float ease = alpha * alpha * (3.0f - 2.0f * alpha);
  const float slide_y = (1.0f - ease) * 6.0f * vh_scale;

  char title[96];
  if (it->quantity > 1u) {
    snprintf(title, sizeof(title), "%s (x%u)", def->name,
             (unsigned)it->quantity);
  } else {
    snprintf(title, sizeof(title), "%s", def->name);
  }
  const float ring_r = map_cursor_radius_px(stroke->camera);
  const float cx = ir_clampf(state->mouse_x, 96.0f * vh_scale,
                             stroke->camera->viewport_w - 96.0f * vh_scale);
  const float cy = state->mouse_y + ring_r + 24.0f * vh_scale + slide_y;
  emit_feathered_ribbon_label(cx, cy, title, ease, vh_scale, fons, font_id);
}

/* Smooth inner edge opacity fade along all 4 sides inside the map viewport
   (left/right stronger, top/bottom subtle) matching reference/in-game-map.mp4. */
static void emit_map_inner_edge_fade(const IrCamera* camera,
                                     float fx0, float fy0,
                                     float fx1, float fy1) {
  const float s = map_vh_scale(camera);
  const float fade_x = ir_minf(68.0f * s, (fx1 - fx0) * 0.14f);
  const float fade_y = ir_minf(34.0f * s, (fy1 - fy0) * 0.12f);
  const IrRgba bg = IR_COLOR_RE9_EDGE_FADE;
  const float r = (float)bg.r / 255.0f;
  const float g = (float)bg.g / 255.0f;
  const float b = (float)bg.b / 255.0f;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Left inner edge fade (2-band smooth falloff) */
  {
    const float xm = fx0 + fade_x * 0.42f;
    const float x2 = fx0 + fade_x;
    sgl_c4f(r, g, b, 0.88f); sgl_v2f(fx0, fy0);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_v2f(xm, fy1);
    sgl_c4f(r, g, b, 0.88f); sgl_v2f(fx0, fy0);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy1);
    sgl_c4f(r, g, b, 0.88f); sgl_v2f(fx0, fy1);

    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_c4f(r, g, b, 0.0f);  sgl_v2f(x2, fy0);
    sgl_v2f(x2, fy1);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_c4f(r, g, b, 0.0f);  sgl_v2f(x2, fy1);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy1);
  }

  /* Right inner edge fade (2-band smooth falloff) */
  {
    const float xm = fx1 - fade_x * 0.42f;
    const float x2 = fx1 - fade_x;
    sgl_c4f(r, g, b, 0.0f);  sgl_v2f(x2, fy0);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_v2f(xm, fy1);
    sgl_c4f(r, g, b, 0.0f);  sgl_v2f(x2, fy0);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy1);
    sgl_c4f(r, g, b, 0.0f);  sgl_v2f(x2, fy1);

    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_c4f(r, g, b, 0.88f); sgl_v2f(fx1, fy0);
    sgl_v2f(fx1, fy1);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy0);
    sgl_c4f(r, g, b, 0.88f); sgl_v2f(fx1, fy1);
    sgl_c4f(r, g, b, 0.34f); sgl_v2f(xm, fy1);
  }

  /* Top inner edge fade */
  sgl_c4f(r, g, b, 0.62f); sgl_v2f(fx0, fy0);
  sgl_v2f(fx1, fy0);
  sgl_c4f(r, g, b, 0.0f);  sgl_v2f(fx1, fy0 + fade_y);
  sgl_c4f(r, g, b, 0.62f); sgl_v2f(fx0, fy0);
  sgl_c4f(r, g, b, 0.0f);  sgl_v2f(fx1, fy0 + fade_y);
  sgl_v2f(fx0, fy0 + fade_y);

  /* Bottom inner edge fade */
  sgl_c4f(r, g, b, 0.0f);  sgl_v2f(fx0, fy1 - fade_y);
  sgl_v2f(fx1, fy1 - fade_y);
  sgl_c4f(r, g, b, 0.62f); sgl_v2f(fx1, fy1);
  sgl_c4f(r, g, b, 0.0f);  sgl_v2f(fx0, fy1 - fade_y);
  sgl_c4f(r, g, b, 0.62f); sgl_v2f(fx1, fy1);
  sgl_v2f(fx0, fy1);

  sgl_end();
  sgl_pop_pipeline();
}

/* Bright right-hand muzzle flash drawn over Grace's arrow when firing Requiem. */
static void emit_muzzle_flash(const MapStroke* stroke, const AppState* state) {
  if (state->aim.flash_timer <= 0.0f ||
      state->active_floor != state->player.floor_id) {
    return;
  }
  const float max_t = state->aim.flash_max > 0.001f ? state->aim.flash_max : 0.14f;
  const float u = 1.0f - ir_clampf(state->aim.flash_timer / max_t, 0.0f, 1.0f);
  float env = 1.0f;
  if (u > 0.18f) {
    const float f = (1.0f - u) / (1.0f - 0.18f);
    env = powf(ir_clampf(f, 0.0f, 1.0f), 1.55f);
  }
  if (env <= 0.005f) {
    return;
  }

  float px = 0.0f;
  float py = 0.0f;
  camera_world_to_screen(stroke->camera, state->player.x, state->player.y,
                         &px, &py);
  const float s = map_vh_scale(stroke->camera);
  const float h = state->aim.flash_heading;
  const float fx_dir = cosf(h);
  const float fy_dir = sinf(h);
  /* Screen-Y-down right-hand perpendicular to Grace's facing direction. */
  const float rx_dir = -fy_dir;
  const float ry_dir = fx_dir;

  /* Positioned near the middle of the arrow and slightly to the arrow's right
     (as if firing from Grace's right hand). */
  const float cx = px + fx_dir * (3.5f * s) + rx_dir * (14.5f * s);
  const float cy = py + fy_dir * (3.5f * s) + ry_dir * (14.5f * s);

  const float pop = u < 0.22f ? (0.72f + 0.38f * (u / 0.22f))
                              : (1.10f - 0.35f * ((u - 0.22f) / 0.78f));

  const float or_ = (float)IR_COLOR_FLASH_OUTER.r / 255.0f;
  const float og_ = (float)IR_COLOR_FLASH_OUTER.g / 255.0f;
  const float ob_ = (float)IR_COLOR_FLASH_OUTER.b / 255.0f;
  const float mr_ = (float)IR_COLOR_FLASH_MID.r / 255.0f;
  const float mg_ = (float)IR_COLOR_FLASH_MID.g / 255.0f;
  const float mb_ = (float)IR_COLOR_FLASH_MID.b / 255.0f;
  const float cr_ = (float)IR_COLOR_FLASH_CORE.r / 255.0f;
  const float cg_ = (float)IR_COLOR_FLASH_CORE.g / 255.0f;
  const float cb_ = (float)IR_COLOR_FLASH_CORE.b / 255.0f;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  const int segs = 32;
  /* 1. Soft outer amber-orange bloom (2x scale) */
  const float outer_r = 92.0f * s * pop;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_c4f(or_, og_, ob_, 0.68f * env);
    sgl_v2f(cx, cy);
    sgl_c4f(or_, og_, ob_, 0.0f);
    sgl_v2f(cx + cosf(a0) * outer_r, cy + sinf(a0) * outer_r);
    sgl_v2f(cx + cosf(a1) * outer_r, cy + sinf(a1) * outer_r);
  }

  /* 2. Bright yellow-white inner halo (2x scale) */
  const float mid_r = 48.0f * s * pop;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_c4f(mr_, mg_, mb_, 0.92f * env);
    sgl_v2f(cx, cy);
    sgl_c4f(mr_, mg_, mb_, 0.0f);
    sgl_v2f(cx + cosf(a0) * mid_r, cy + sinf(a0) * mid_r);
    sgl_v2f(cx + cosf(a1) * mid_r, cy + sinf(a1) * mid_r);
  }

  /* 3. Sharp directional star spikes (2x scale; longest forward along Grace's aim) */
  static const float kSpikeAng[6] = {
    0.0f, 0.85f, -0.85f, 1.95f, -1.95f, 3.14159f
  };
  static const float kSpikeLen[6] = {
    76.0f, 46.0f, 46.0f, 34.0f, 34.0f, 24.0f
  };
  static const float kSpikeHalfW[6] = {
    13.0f, 9.2f, 9.2f, 7.6f, 7.6f, 6.8f
  };
  for (int k = 0; k < 6; ++k) {
    const float ang = h + kSpikeAng[k];
    const float dx = cosf(ang);
    const float dy = sinf(ang);
    const float px_ = -dy;
    const float py_ = dx;
    const float slen = kSpikeLen[k] * s * pop;
    const float sw = kSpikeHalfW[k] * s * pop;
    const float tx = cx + dx * slen;
    const float ty = cy + dy * slen;
    const float bx0 = cx + px_ * sw;
    const float by0 = cy + py_ * sw;
    const float bx1 = cx - px_ * sw;
    const float by1 = cy - py_ * sw;
    sgl_c4f(cr_, cg_, cb_, 0.96f * env);
    sgl_v2f(bx0, by0);
    sgl_v2f(bx1, by1);
    sgl_c4f(or_, og_, ob_, 0.0f);
    sgl_v2f(tx, ty);
  }

  /* 4. Blazing pure-white core disc (2x scale) */
  const float core_r = 18.0f * s * pop;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_c4f(cr_, cg_, cb_, 1.0f * env);
    sgl_v2f(cx, cy);
    sgl_c4f(mr_, mg_, mb_, 0.85f * env);
    sgl_v2f(cx + cosf(a0) * core_r, cy + sinf(a0) * core_r);
    sgl_v2f(cx + cosf(a1) * core_r, cy + sinf(a1) * core_r);
  }

  sgl_end();
  sgl_pop_pipeline();
}

static void emit_reticle_quad(float cx, float cy, float dx, float dy,
                              float r0, float r1, float half_w,
                              float r, float g, float b, float a) {
  const float px = -dy * half_w;
  const float py = dx * half_w;
  const float x0 = cx + dx * r0;
  const float y0 = cy + dy * r0;
  const float x1 = cx + dx * r1;
  const float y1 = cy + dy * r1;
  sgl_c4f(r, g, b, a);
  sgl_v2f(x0 - px, y0 - py);
  sgl_v2f(x0 + px, y0 + py);
  sgl_v2f(x1 + px, y1 + py);
  sgl_v2f(x0 - px, y0 - py);
  sgl_v2f(x1 + px, y1 + py);
  sgl_v2f(x1 - px, y1 - py);
}

/* Official RE9 Requiem green aiming reticle (measured from reference/aiming.mp4):
   4 diagonal 45-degree emerald-green dashes that start loose (104x104 at 1080p)
   and snap inward to a tight 32x32 X around a filled green center dot when focused. */
static void emit_aim_reticle(const MapStroke* stroke, const AppState* state) {
  const IrAimState* aim = &state->aim;
  if (aim->alpha <= 0.005f) {
    return;
  }
  const float cx = aim->reticle_x;
  const float cy = aim->reticle_y;
  const float s = map_vh_scale(stroke->camera);
  const float fb = ir_clampf(aim->focus_blend, 0.0f, 1.0f);
  const float sp = ir_clampf(aim->spread, 0.0f, 1.0f);
  const float al = ir_clampf(aim->alpha, 0.0f, 1.0f);

  const float loose_t = ir_clampf((sp - 0.12f) / 0.88f, 0.0f, 1.0f);
  const float loose_half = 29.0f + 23.0f * loose_t;
  const float focus_half = 16.0f;
  const float outer_r =
      (loose_half + (focus_half - loose_half) * fb) * 1.41421356f * s;
  const float dash_len = (13.0f + (8.8f - 13.0f) * fb) * s;
  const float inner_r = ir_maxf(4.0f * s, outer_r - dash_len);
  const float half_w = (3.0f + (2.3f - 3.0f) * fb) * 0.5f * s;

  const float gr = (float)IR_COLOR_AIM_RETICLE.r / 255.0f;
  const float gg = (float)IR_COLOR_AIM_RETICLE.g / 255.0f;
  const float gb = (float)IR_COLOR_AIM_RETICLE.b / 255.0f;
  const float dr = (float)IR_COLOR_AIM_RETICLE_DARK.r / 255.0f;
  const float dg = (float)IR_COLOR_AIM_RETICLE_DARK.g / 255.0f;
  const float db = (float)IR_COLOR_AIM_RETICLE_DARK.b / 255.0f;
  const float da = ((float)IR_COLOR_AIM_RETICLE_DARK.a / 255.0f) * al;

  static const float kDiag[4][2] = {
    {  0.70710678f,  0.70710678f },
    { -0.70710678f,  0.70710678f },
    { -0.70710678f, -0.70710678f },
    {  0.70710678f, -0.70710678f },
  };

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* 1. Dark contrast outline behind each of the 4 diagonal dashes */
  const float pad = 1.25f * s;
  for (int i = 0; i < 4; ++i) {
    emit_reticle_quad(cx, cy, kDiag[i][0], kDiag[i][1],
                      inner_r - pad, outer_r + pad, half_w + pad,
                      dr, dg, db, da * 0.85f);
  }

  /* 2. Subtle phosphor green outer glow */
  const float gpad = 1.8f * s;
  for (int i = 0; i < 4; ++i) {
    emit_reticle_quad(cx, cy, kDiag[i][0], kDiag[i][1],
                      inner_r - gpad, outer_r + gpad, half_w + gpad,
                      gr, gg, gb, 0.22f * al);
  }

  /* 3. Crisp bright emerald-green diagonal dashes */
  for (int i = 0; i < 4; ++i) {
    emit_reticle_quad(cx, cy, kDiag[i][0], kDiag[i][1],
                      inner_r, outer_r, half_w,
                      gr, gg, gb, al);
  }

  /* 4. Center green dot when focused */
  if (fb > 0.02f) {
    const float dot_a = fb * al;
    const float dot_r = 3.4f * s * (0.65f + 0.35f * fb);
    const float dark_r = dot_r + 1.25f * s;
    const float glow_r = dot_r + 2.8f * s;
    const int segs = 24;
    for (int i = 0; i < segs; ++i) {
      const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
      const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
      const float c0 = cosf(a0);
      const float s0 = sinf(a0);
      const float c1 = cosf(a1);
      const float s1 = sinf(a1);
      /* Soft glow */
      sgl_c4f(gr, gg, gb, 0.28f * dot_a);
      sgl_v2f(cx, cy);
      sgl_c4f(gr, gg, gb, 0.0f);
      sgl_v2f(cx + c0 * glow_r, cy + s0 * glow_r);
      sgl_v2f(cx + c1 * glow_r, cy + s1 * glow_r);
      /* Dark outline */
      sgl_c4f(dr, dg, db, da * 0.85f * fb);
      sgl_v2f(cx, cy);
      sgl_v2f(cx + c0 * dark_r, cy + s0 * dark_r);
      sgl_v2f(cx + c1 * dark_r, cy + s1 * dark_r);
      /* Crisp green dot core */
      sgl_c4f(gr, gg, gb, dot_a);
      sgl_v2f(cx, cy);
      sgl_v2f(cx + c0 * dot_r, cy + s0 * dot_r);
      sgl_v2f(cx + c1 * dot_r, cy + s1 * dot_r);
    }
  }

  sgl_end();
  sgl_pop_pipeline();
}

/* ---------------------------------------------------------------------------
   Procedural custom-map geometry cache.
   The custom map replaces the original RE9 floor/line textures with cached
   Sokol geometry derived from the collision walls, navmesh and RE9 section
   sensor polygons:
     - room fills: navmesh triangles clipped exactly against ear-clipped
       concave section polygons and split at doors so locked rooms never leak;
     - inner/outer double walls: map->walls (inner face) plus an outward
       companion line at the RE9 1.0u/1.0u/1.0u spacing, owned per section;
     - visual stairs: hand-measured world-space flights from custom_stairs.h.
   Everything is rebuilt once per loaded IrMap* and tagged with its owning
   IR_RE9_SECTIONS[] index so the normal progressive-reveal animation applies.
   --------------------------------------------------------------------------- */
#define IR_CUSTOM_OUTER_OFFSET        2.0f
#define IR_CUSTOM_INNER_SHIFT         0.5f
#define IR_CUSTOM_OUTER_JOIN_EPS      0.25f
#define IR_CUSTOM_OUTER_MITER_LIMIT   2.5f
#define IR_CUSTOM_OUTER_JAMB_MAX_LEN  2.1f
#define IR_CUSTOM_FILL_MAX_TRIS       16384u
#define IR_CUSTOM_POLY_MAX_VERTS      24u
#define IR_CUSTOM_FILL_MAX_PIECES     32

typedef struct CustomSectionEar {
  float ax;
  float ay;
  float bx;
  float by;
  float cx;
  float cy;
} CustomSectionEar;

typedef struct CustomFillTri {
  float ax;
  float ay;
  float bx;
  float by;
  float cx;
  float cy;
} CustomFillTri;

typedef struct CustomFillPoly {
  float xs[IR_CUSTOM_POLY_MAX_VERTS];
  float ys[IR_CUSTOM_POLY_MAX_VERTS];
  int n;
} CustomFillPoly;

typedef struct CustomWallMeta {
  uint8_t valid;
  uint8_t floor_id;
  uint8_t section_id;
  uint8_t has_outer;
  uint8_t jamb0;
  uint8_t jamb1;
  uint8_t pad[2];
  float nx;
  float ny;
  float outer_shift;
  float ix0;
  float iy0;
  float ix1;
  float iy1;
} CustomWallMeta;

typedef struct CustomOuterWall {
  uint8_t floor_id;
  uint8_t jamb0;
  uint8_t jamb1;
  uint8_t section_id;
  uint32_t parent_index;
  float x0;
  float y0;
  float x1;
  float y1;
  float nx;
  float ny;
} CustomOuterWall;

typedef struct CustomDoorOwner {
  int16_t pos_sec;
  int16_t neg_sec;
} CustomDoorOwner;

typedef struct CustomHalfplane {
  float nx;
  float ny;
  float c;
  float x0;
  float y0;
  float tx;
  float ty;
  float len;
  int16_t other_sec;
} CustomHalfplane;

typedef struct CustomNavTriBBox {
  float min_x;
  float min_y;
  float max_x;
  float max_y;
} CustomNavTriBBox;

static CustomSectionEar
    g_section_ears[IR_RE9_SECTION_COUNT][IR_RE9_SECTION_MAX_VERTS];
static uint8_t g_section_ear_count[IR_RE9_SECTION_COUNT];
static CustomFillTri g_fill_tris[IR_CUSTOM_FILL_MAX_TRIS];
static uint32_t g_fill_start[IR_RE9_SECTION_COUNT];
static uint32_t g_fill_count[IR_RE9_SECTION_COUNT];
static CustomWallMeta g_wall_meta[IR_MAX_WALLS];
static CustomOuterWall g_outer_walls[IR_MAX_WALLS];
static uint32_t g_outer_wall_count = 0u;
static CustomDoorOwner g_door_owner[IR_MAX_DOORS];
static CustomHalfplane g_build_door_clips[IR_MAX_DOORS];
static CustomNavTriBBox g_nav_tri_bbox[IR_MAX_NAV_TRIS];

static bool g_custom_cache_valid = false;
static const IrMap* g_custom_cache_map = NULL;
static const IrWall* g_custom_cache_walls = NULL;
static uint32_t g_custom_cache_wall_count = 0u;
static const IrDoor* g_custom_cache_doors = NULL;
static uint32_t g_custom_cache_door_count = 0u;
static const IrShutter* g_custom_cache_shutters = NULL;
static uint32_t g_custom_cache_shutter_count = 0u;
static const IrNavVert* g_custom_cache_verts = NULL;
static uint32_t g_custom_cache_vert_count = 0u;
static const IrNavTri* g_custom_cache_tris = NULL;
static uint32_t g_custom_cache_tri_count = 0u;

static bool custom_point_in_section_poly(const IrRe9MapSectionDef* sec,
                                         float px, float py) {
  const uint32_t n = sec->poly_count;
  if (n < 3u) {
    return false;
  }
  bool inside = false;
  uint32_t j = n - 1u;
  for (uint32_t i = 0u; i < n; ++i) {
    const float xi = sec->poly_x[i];
    const float yi = sec->poly_y[i];
    const float xj = sec->poly_x[j];
    const float yj = sec->poly_y[j];
    if (((yi > py) != (yj > py)) &&
        (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
      inside = !inside;
    }
    j = i;
  }
  return inside;
}

static float custom_point_segment_dist2(float px, float py, float ax, float ay,
                                        float bx, float by) {
  const float abx = bx - ax;
  const float aby = by - ay;
  const float apx = px - ax;
  const float apy = py - ay;
  const float ab2 = abx * abx + aby * aby;
  float t = 0.0f;
  if (ab2 > 1e-6f) {
    t = ir_clampf((apx * abx + apy * aby) / ab2, 0.0f, 1.0f);
  }
  const float cx = ax + abx * t;
  const float cy = ay + aby * t;
  const float dx = px - cx;
  const float dy = py - cy;
  return dx * dx + dy * dy;
}

static float custom_point_section_dist2(const IrRe9MapSectionDef* sec,
                                        float px, float py) {
  if (custom_point_in_section_poly(sec, px, py)) {
    return 0.0f;
  }
  if (sec->poly_count < 2u) {
    return 1e30f;
  }
  float best = 1e30f;
  uint32_t j = (uint32_t)sec->poly_count - 1u;
  for (uint32_t i = 0u; i < sec->poly_count; ++i) {
    const float d2 = custom_point_segment_dist2(
        px, py, sec->poly_x[j], sec->poly_y[j],
        sec->poly_x[i], sec->poly_y[i]);
    if (d2 < best) {
      best = d2;
    }
    j = i;
  }
  return best;
}

static bool custom_nav_point_walkable(const IrMap* map, uint32_t floor_id,
                                      float px, float py) {
  if (map == NULL || floor_id >= map->floor_count ||
      map->nav_tris == NULL || map->nav_verts == NULL) {
    return false;
  }
  const IrFloor* floor = &map->floors[floor_id];
  for (uint32_t i = 0u; i < floor->nav_tri_count; ++i) {
    const uint32_t ti = floor->first_nav_tri + i;
    if (ti >= map->nav_tri_count || ti >= IR_MAX_NAV_TRIS) {
      break;
    }
    const IrNavTri* tri = &map->nav_tris[ti];
    if (tri->floor_id != floor_id) {
      continue;
    }
    const CustomNavTriBBox* bb = &g_nav_tri_bbox[ti];
    if (px < bb->min_x || px > bb->max_x ||
        py < bb->min_y || py > bb->max_y) {
      continue;
    }
    const IrNavVert* a = &map->nav_verts[tri->v[0]];
    const IrNavVert* b = &map->nav_verts[tri->v[1]];
    const IrNavVert* c = &map->nav_verts[tri->v[2]];
    const float d1 = (b->x - a->x) * (py - a->y) -
                     (b->y - a->y) * (px - a->x);
    const float d2 = (c->x - b->x) * (py - b->y) -
                     (c->y - b->y) * (px - b->x);
    const float d3 = (a->x - c->x) * (py - c->y) -
                     (a->y - c->y) * (px - c->x);
    const bool neg = d1 < -1.0e-4f || d2 < -1.0e-4f || d3 < -1.0e-4f;
    const bool pos = d1 > 1.0e-4f || d2 > 1.0e-4f || d3 > 1.0e-4f;
    if (!(neg && pos)) {
      return true;
    }
  }
  return false;
}

static bool custom_section_reveal(const MapStroke* stroke, uint32_t sec_id,
                                  float* u_a, float* e_a) {
  if (u_a != NULL) {
    *u_a = 1.0f;
  }
  if (e_a != NULL) {
    *e_a = 1.0f;
  }
  if (sec_id >= IR_RE9_SECTION_COUNT) {
    return false;
  }
  if (stroke_reveal_bypass(stroke)) {
    return true;
  }
  const IrMapRevealState* rev =
      stroke->app != NULL ? &stroke->app->map_reveal : NULL;
  if (map_reveal_section_status(rev, sec_id) == IR_MAP_SEC_LOCKED) {
    return false;
  }
  if (u_a != NULL) {
    *u_a = rev != NULL ? rev->unlock_alpha[sec_id] : 1.0f;
  }
  if (e_a != NULL) {
    *e_a = rev != NULL ? rev->enter_alpha[sec_id] : 1.0f;
  }
  return true;
}

static float custom_cross3(float ax, float ay, float bx, float by,
                           float cx, float cy) {
  return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static bool custom_point_in_triangle_ccw(float px, float py, float ax,
                                         float ay, float bx, float by,
                                         float cx, float cy) {
  const float d1 = custom_cross3(ax, ay, bx, by, px, py);
  const float d2 = custom_cross3(bx, by, cx, cy, px, py);
  const float d3 = custom_cross3(cx, cy, ax, ay, px, py);
  return d1 >= -1e-6f && d2 >= -1e-6f && d3 >= -1e-6f;
}

static int custom_ear_clip_section(const IrRe9MapSectionDef* sec,
                                   CustomSectionEar* out, int max_out) {
  float px[IR_RE9_SECTION_MAX_VERTS];
  float py[IR_RE9_SECTION_MAX_VERTS];
  int n = 0;
  for (uint32_t i = 0u; i < sec->poly_count &&
                       i < IR_RE9_SECTION_MAX_VERTS; ++i) {
    const float x = sec->poly_x[i];
    const float y = sec->poly_y[i];
    if (n > 0) {
      const float dx = x - px[n - 1];
      const float dy = y - py[n - 1];
      if (dx * dx + dy * dy < 1e-8f) {
        continue;
      }
    }
    px[n] = x;
    py[n] = y;
    n += 1;
  }
  if (n > 1) {
    const float dx = px[n - 1] - px[0];
    const float dy = py[n - 1] - py[0];
    if (dx * dx + dy * dy < 1e-8f) {
      n -= 1;
    }
  }
  if (n < 3) {
    return 0;
  }
  float area2 = 0.0f;
  for (int i = 0; i < n; ++i) {
    const int j = (i + 1) % n;
    area2 += px[i] * py[j] - px[j] * py[i];
  }
  int order[IR_RE9_SECTION_MAX_VERTS];
  for (int i = 0; i < n; ++i) {
    order[i] = area2 >= 0.0f ? i : (n - 1 - i);
  }
  int m = n;
  int count = 0;
  int guard = 0;
  while (m > 3 && guard < 64) {
    bool found = false;
    guard += 1;
    for (int i = 0; i < m; ++i) {
      const int ia = order[(i + m - 1) % m];
      const int ib = order[i];
      const int ic = order[(i + 1) % m];
      const float ax = px[ia];
      const float ay = py[ia];
      const float bx = px[ib];
      const float by = py[ib];
      const float cx = px[ic];
      const float cy = py[ic];
      if (custom_cross3(ax, ay, bx, by, cx, cy) <= 1e-6f) {
        continue;
      }
      bool contains = false;
      for (int j = 0; j < m; ++j) {
        const int jj = order[j];
        if (jj == ia || jj == ib || jj == ic) {
          continue;
        }
        if (custom_point_in_triangle_ccw(px[jj], py[jj], ax, ay, bx, by,
                                         cx, cy)) {
          contains = true;
          break;
        }
      }
      if (contains) {
        continue;
      }
      if (count < max_out) {
        out[count].ax = ax;
        out[count].ay = ay;
        out[count].bx = bx;
        out[count].by = by;
        out[count].cx = cx;
        out[count].cy = cy;
        count += 1;
      }
      for (int k = i; k + 1 < m; ++k) {
        order[k] = order[k + 1];
      }
      m -= 1;
      found = true;
      break;
    }
    if (!found) {
      for (int i = 1; i + 1 < m && count < max_out; ++i) {
        const int ia = order[0];
        const int ib = order[i];
        const int ic = order[i + 1];
        out[count].ax = px[ia];
        out[count].ay = py[ia];
        out[count].bx = px[ib];
        out[count].by = py[ib];
        out[count].cx = px[ic];
        out[count].cy = py[ic];
        count += 1;
      }
      return count;
    }
  }
  if (m == 3 && count < max_out) {
    const int ia = order[0];
    const int ib = order[1];
    const int ic = order[2];
    out[count].ax = px[ia];
    out[count].ay = py[ia];
    out[count].bx = px[ib];
    out[count].by = py[ib];
    out[count].cx = px[ic];
    out[count].cy = py[ic];
    count += 1;
  }
  return count;
}

static int custom_clip_halfplane(float* xs, float* ys, int n,
                                 float nx, float ny, float c) {
  if (n <= 0) {
    return 0;
  }
  float tx[IR_CUSTOM_POLY_MAX_VERTS];
  float ty[IR_CUSTOM_POLY_MAX_VERTS];
  int m = 0;
  for (int i = 0; i < n; ++i) {
    const int j = (i + 1) % n;
    const float px = xs[i];
    const float py = ys[i];
    const float qx = xs[j];
    const float qy = ys[j];
    const float vp = nx * px + ny * py + c;
    const float vq = nx * qx + ny * qy + c;
    const bool pin = vp >= -1e-5f;
    const bool qin = vq >= -1e-5f;
    if (pin && m < (int)IR_CUSTOM_POLY_MAX_VERTS) {
      const bool dup = m > 0 &&
                       (tx[m - 1] - px) * (tx[m - 1] - px) +
                               (ty[m - 1] - py) * (ty[m - 1] - py) <
                           1e-10f;
      if (!dup) {
        tx[m] = px;
        ty[m] = py;
        m += 1;
      }
    }
    if (pin != qin) {
      const float denom = vp - vq;
      if (fabsf(denom) > 1e-9f &&
          m < (int)IR_CUSTOM_POLY_MAX_VERTS) {
        const float t = vp / denom;
        const float ix = px + (qx - px) * t;
        const float iy = py + (qy - py) * t;
        const bool dup = m > 0 &&
                         (tx[m - 1] - ix) * (tx[m - 1] - ix) +
                                 (ty[m - 1] - iy) * (ty[m - 1] - iy) <
                             1e-10f;
        if (!dup) {
          tx[m] = ix;
          ty[m] = iy;
          m += 1;
        }
      }
    }
  }
  if (m > 1) {
    const float dx = tx[m - 1] - tx[0];
    const float dy = ty[m - 1] - ty[0];
    if (dx * dx + dy * dy < 1e-10f) {
      m -= 1;
    }
  }
  for (int i = 0; i < m; ++i) {
    xs[i] = tx[i];
    ys[i] = ty[i];
  }
  return m;
}

static float custom_polygon_area(const float* xs, const float* ys, int n) {
  if (n < 3) {
    return 0.0f;
  }
  float a = 0.0f;
  for (int i = 0; i < n; ++i) {
    const int j = (i + 1) % n;
    a += xs[i] * ys[j] - xs[j] * ys[i];
  }
  return fabsf(a) * 0.5f;
}

static void custom_fill_poly_append(CustomFillPoly* out, int* count,
                                    int max_count, const float* xs,
                                    const float* ys, int n) {
  if (n < 3 || *count >= max_count ||
      custom_polygon_area(xs, ys, n) < 1e-4f) {
    return;
  }
  CustomFillPoly* poly = &out[*count];
  for (int i = 0; i < n; ++i) {
    poly->xs[i] = xs[i];
    poly->ys[i] = ys[i];
  }
  poly->n = n;
  *count += 1;
}

static float custom_door_section_extent(const IrRe9MapSectionDef* sec,
                                        float mx, float my, float nx, float ny,
                                        float sign) {
  bool started = false;
  float length = 0.0f;
  float gap = 0.0f;
  for (int i = 1; i <= 160; ++i) {
    const float d = 0.5f * (float)i;
    if (!started && d > 8.0f) {
      return 0.0f;
    }
    const bool inside = custom_point_in_section_poly(
        sec, mx + nx * sign * d, my + ny * sign * d);
    if (inside) {
      started = true;
      length = d;
      gap = 0.0f;
    } else if (started) {
      gap += 0.5f;
      if (gap > 1.5f) {
        break;
      }
    }
  }
  return started ? length : 0.0f;
}

static void custom_build_door_owners(const IrMap* map) {
  const uint32_t doors = map->door_count < IR_MAX_DOORS
                             ? map->door_count
                             : IR_MAX_DOORS;
  for (uint32_t di = 0u; di < IR_MAX_DOORS; ++di) {
    g_door_owner[di].pos_sec = -1;
    g_door_owner[di].neg_sec = -1;
  }
  for (uint32_t di = 0u; di < doors; ++di) {
    const IrDoor* door = &map->doors[di];
    const uint32_t fl = door->floor_id;
    const float mx = (door->x0 + door->x1) * 0.5f;
    const float my = (door->y0 + door->y1) * 0.5f;
    float nx = door->nx;
    float ny = door->ny;
    const float nlen = sqrtf(nx * nx + ny * ny);
    if (nlen <= 1e-6f) {
      continue;
    }
    nx /= nlen;
    ny /= nlen;
    int best_pos = -1;
    int best_neg = -1;
    float best_pos_len = 2.0f;
    float best_neg_len = 2.0f;
    for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
      const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[si];
      if (sec->floor_id != fl) {
        continue;
      }
      if (mx < sec->min_x - 90.0f || mx > sec->max_x + 90.0f ||
          my < sec->min_y - 90.0f || my > sec->max_y + 90.0f) {
        continue;
      }
      const float ep = custom_door_section_extent(sec, mx, my, nx, ny, 1.0f);
      const float en = custom_door_section_extent(sec, mx, my, nx, ny, -1.0f);
      if (ep > best_pos_len) {
        best_pos_len = ep;
        best_pos = (int)si;
      }
      if (en > best_neg_len) {
        best_neg_len = en;
        best_neg = (int)si;
      }
    }
    g_door_owner[di].pos_sec = (int16_t)best_pos;
    g_door_owner[di].neg_sec = (int16_t)best_neg;
  }
}

static void custom_build_fills(const IrMap* map) {
  for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
    g_fill_start[si] = 0u;
    g_fill_count[si] = 0u;
  }
  uint32_t total = 0u;
  const uint32_t doors = map->door_count < IR_MAX_DOORS
                             ? map->door_count
                             : IR_MAX_DOORS;
  for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
    const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[si];
    if (sec->floor_id >= map->floor_count) {
      continue;
    }
    g_fill_start[si] = total;
    uint32_t clip_count = 0u;
    for (uint32_t di = 0u; di < doors; ++di) {
      const IrDoor* door = &map->doors[di];
      if (door->floor_id != sec->floor_id) {
        continue;
      }
      const int16_t pos = g_door_owner[di].pos_sec;
      const int16_t neg = g_door_owner[di].neg_sec;
      bool clip = false;
      bool keep_pos = false;
      if (pos == (int16_t)si && neg != (int16_t)si) {
        clip = true;
        keep_pos = true;
      } else if (neg == (int16_t)si && pos != (int16_t)si) {
        clip = true;
        keep_pos = false;
      }
      if (!clip || clip_count >= IR_MAX_DOORS) {
        continue;
      }
      float nx = door->nx;
      float ny = door->ny;
      const float nlen = sqrtf(nx * nx + ny * ny);
      if (nlen <= 1e-6f) {
        continue;
      }
      nx /= nlen;
      ny /= nlen;
      const float mx = (door->x0 + door->x1) * 0.5f;
      const float my = (door->y0 + door->y1) * 0.5f;
      const float c = nx * mx + ny * my;
      const float dx = door->x1 - door->x0;
      const float dy = door->y1 - door->y0;
      const float len = sqrtf(dx * dx + dy * dy);
      const float tx = len > 1e-6f ? dx / len : 1.0f;
      const float ty = len > 1e-6f ? dy / len : 0.0f;
      CustomHalfplane* hp = &g_build_door_clips[clip_count++];
      if (keep_pos) {
        hp->nx = nx;
        hp->ny = ny;
        hp->c = -c;
      } else {
        hp->nx = -nx;
        hp->ny = -ny;
        hp->c = c;
      }
      hp->x0 = door->x0;
      hp->y0 = door->y0;
      hp->tx = tx;
      hp->ty = ty;
      hp->len = len;
      hp->other_sec = keep_pos ? neg : pos;
    }

    const uint32_t ear_count = g_section_ear_count[si];
    const uint32_t floors = map->floor_count;
    if (sec->floor_id >= floors || map->nav_tris == NULL ||
        map->nav_verts == NULL || ear_count == 0u) {
      g_fill_count[si] = total - g_fill_start[si];
      continue;
    }
    const uint32_t fl = sec->floor_id;
    const IrFloor* floor = &map->floors[fl];
    for (uint32_t k = 0u; k < floor->nav_tri_count; ++k) {
      const uint32_t ti = floor->first_nav_tri + k;
      if (ti >= map->nav_tri_count) {
        break;
      }
      const IrNavTri* tri = &map->nav_tris[ti];
      if (tri->floor_id != fl) {
        continue;
      }
      const IrNavVert* va = &map->nav_verts[tri->v[0]];
      const IrNavVert* vb = &map->nav_verts[tri->v[1]];
      const IrNavVert* vc = &map->nav_verts[tri->v[2]];
      const float tri_min_x =
          ir_minf(va->x, ir_minf(vb->x, vc->x));
      const float tri_max_x =
          ir_maxf(va->x, ir_maxf(vb->x, vc->x));
      const float tri_min_y =
          ir_minf(va->y, ir_minf(vb->y, vc->y));
      const float tri_max_y =
          ir_maxf(va->y, ir_maxf(vb->y, vc->y));
      const float tri_cx = (va->x + vb->x + vc->x) / 3.0f;
      const float tri_cy = (va->y + vb->y + vc->y) / 3.0f;
      if (tri_max_x < sec->min_x || tri_min_x > sec->max_x ||
          tri_max_y < sec->min_y || tri_min_y > sec->max_y) {
        continue;
      }
      for (uint32_t e = 0u; e < ear_count; ++e) {
        const CustomSectionEar* ear = &g_section_ears[si][e];
        float xs[IR_CUSTOM_POLY_MAX_VERTS];
        float ys[IR_CUSTOM_POLY_MAX_VERTS];
        xs[0] = va->x;
        ys[0] = va->y;
        xs[1] = vb->x;
        ys[1] = vb->y;
        xs[2] = vc->x;
        ys[2] = vc->y;
        int n = 3;
        for (int edge = 0; edge < 3 && n >= 3; ++edge) {
          float ax = ear->ax;
          float ay = ear->ay;
          float bx = ear->bx;
          float by = ear->by;
          if (edge == 1) {
            ax = ear->bx;
            ay = ear->by;
            bx = ear->cx;
            by = ear->cy;
          } else if (edge == 2) {
            ax = ear->cx;
            ay = ear->cy;
            bx = ear->ax;
            by = ear->ay;
          }
          const float ex = bx - ax;
          const float ey = by - ay;
          const float hnx = -ey;
          const float hny = ex;
          const float hc = ey * ax - ex * ay;
          n = custom_clip_halfplane(xs, ys, n, hnx, hny, hc);
        }
        if (n < 3 || custom_polygon_area(xs, ys, n) < 1e-4f) {
          continue;
        }
        CustomFillPoly poly_buf_a[IR_CUSTOM_FILL_MAX_PIECES];
        CustomFillPoly poly_buf_b[IR_CUSTOM_FILL_MAX_PIECES];
        CustomFillPoly* polys = poly_buf_a;
        CustomFillPoly* next_polys = poly_buf_b;
        int poly_count = 0;
        custom_fill_poly_append(polys, &poly_count,
                                IR_CUSTOM_FILL_MAX_PIECES, xs, ys, n);
        for (uint32_t ci = 0u; ci < clip_count && poly_count > 0; ++ci) {
          const CustomHalfplane* hp = &g_build_door_clips[ci];
          int next_count = 0;
          const float t0 = hp->tx * hp->x0 + hp->ty * hp->y0;
          for (int pi = 0; pi < poly_count; ++pi) {
            const CustomFillPoly* poly = &polys[pi];
            float t_min = 1e30f;
            float t_max = -1e30f;
            float d_min = 1e30f;
            float d_max = -1e30f;
            for (int vi = 0; vi < poly->n; ++vi) {
              const float t = hp->tx * poly->xs[vi] +
                              hp->ty * poly->ys[vi] - t0;
              const float d = hp->nx * poly->xs[vi] +
                              hp->ny * poly->ys[vi] + hp->c;
              if (t < t_min) {
                t_min = t;
              }
              if (t > t_max) {
                t_max = t;
              }
              if (d < d_min) {
                d_min = d;
              }
              if (d > d_max) {
                d_max = d;
              }
            }
            const bool tangent_overlap =
                t_max >= -2.0f && t_min <= hp->len + 2.0f;
            const bool normal_relevant =
                (d_min < -1e-4f && d_max > 1e-4f) ||
                (d_max <= 1e-4f && d_min >= -12.0f);
            if (!(tangent_overlap && normal_relevant)) {
              bool owned_by_other = false;
              if (d_max <= 1e-4f && hp->other_sec >= 0 && poly->n > 0) {
                float pmx = 0.0f;
                float pmy = 0.0f;
                for (int vi = 0; vi < poly->n; ++vi) {
                  pmx += poly->xs[vi];
                  pmy += poly->ys[vi];
                }
                pmx /= (float)poly->n;
                pmy /= (float)poly->n;
                owned_by_other =
                    custom_point_in_section_poly(
                        &IR_RE9_SECTIONS[hp->other_sec], pmx, pmy) ||
                    custom_point_in_section_poly(
                        &IR_RE9_SECTIONS[hp->other_sec], tri_cx, tri_cy);
              }
              if (!owned_by_other && next_count < IR_CUSTOM_FILL_MAX_PIECES) {
                next_polys[next_count++] = *poly;
              }
              continue;
            }
            float cx[IR_CUSTOM_POLY_MAX_VERTS];
            float cy[IR_CUSTOM_POLY_MAX_VERTS];
            /* Keep the correct side everywhere. */
            memcpy(cx, poly->xs, (size_t)poly->n * sizeof(float));
            memcpy(cy, poly->ys, (size_t)poly->n * sizeof(float));
            int cn = custom_clip_halfplane(cx, cy, poly->n, hp->nx, hp->ny,
                                           hp->c);
            custom_fill_poly_append(next_polys, &next_count,
                                    IR_CUSTOM_FILL_MAX_PIECES, cx, cy, cn);
            /* Preserve wrong-side geometry outside the doorway span. */
            memcpy(cx, poly->xs, (size_t)poly->n * sizeof(float));
            memcpy(cy, poly->ys, (size_t)poly->n * sizeof(float));
            cn = custom_clip_halfplane(cx, cy, poly->n, -hp->nx, -hp->ny,
                                       -hp->c);
            if (cn >= 3) {
              float lx[IR_CUSTOM_POLY_MAX_VERTS];
              float ly[IR_CUSTOM_POLY_MAX_VERTS];
              memcpy(lx, cx, (size_t)cn * sizeof(float));
              memcpy(ly, cy, (size_t)cn * sizeof(float));
              int ln = custom_clip_halfplane(lx, ly, cn, -hp->tx, -hp->ty,
                                             t0);
              if (ln >= 3) {
                float mx = 0.0f;
                float my = 0.0f;
                for (int k = 0; k < ln; ++k) {
                  mx += lx[k];
                  my += ly[k];
                }
                mx /= (float)ln;
                my /= (float)ln;
                if (hp->other_sec < 0 ||
                    (!custom_point_in_section_poly(
                         &IR_RE9_SECTIONS[hp->other_sec], mx, my) &&
                     !custom_point_in_section_poly(
                         &IR_RE9_SECTIONS[hp->other_sec], tri_cx, tri_cy))) {
                  custom_fill_poly_append(next_polys, &next_count,
                                          IR_CUSTOM_FILL_MAX_PIECES,
                                          lx, ly, ln);
                }
              }
              int rn = custom_clip_halfplane(cx, cy, cn, hp->tx, hp->ty,
                                             -t0 - hp->len);
              if (rn >= 3) {
                float mx = 0.0f;
                float my = 0.0f;
                for (int k = 0; k < rn; ++k) {
                  mx += cx[k];
                  my += cy[k];
                }
                mx /= (float)rn;
                my /= (float)rn;
                if (hp->other_sec < 0 ||
                    (!custom_point_in_section_poly(
                         &IR_RE9_SECTIONS[hp->other_sec], mx, my) &&
                     !custom_point_in_section_poly(
                         &IR_RE9_SECTIONS[hp->other_sec], tri_cx, tri_cy))) {
                  custom_fill_poly_append(next_polys, &next_count,
                                          IR_CUSTOM_FILL_MAX_PIECES,
                                          cx, cy, rn);
                }
              }
            }
          }
          CustomFillPoly* swap = polys;
          polys = next_polys;
          next_polys = swap;
          poly_count = next_count;
        }
        for (int pi = 0; pi < poly_count; ++pi) {
          const CustomFillPoly* poly = &polys[pi];
          for (int t = 1; t + 1 < poly->n; ++t) {
            const float area = fabsf(custom_cross3(
                poly->xs[0], poly->ys[0], poly->xs[t], poly->ys[t],
                poly->xs[t + 1], poly->ys[t + 1])) * 0.5f;
            if (area < 1e-5f) {
              continue;
            }
            if (total >= IR_CUSTOM_FILL_MAX_TRIS) {
              break;
            }
            CustomFillTri* out = &g_fill_tris[total++];
            out->ax = poly->xs[0];
            out->ay = poly->ys[0];
            out->bx = poly->xs[t];
            out->by = poly->ys[t];
            out->cx = poly->xs[t + 1];
            out->cy = poly->ys[t + 1];
          }
        }
      }
    }
    g_fill_count[si] = total - g_fill_start[si];
  }
}

static bool custom_wall_point_near_door_endpoint(const IrMap* map,
                                                 uint32_t floor_id,
                                                 float wx, float wy,
                                                 float radius) {
  const float r2 = radius * radius;
  for (uint32_t i = 0u; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != floor_id) {
      continue;
    }
    float dx = wx - d->x0;
    float dy = wy - d->y0;
    if (dx * dx + dy * dy <= r2) {
      return true;
    }
    dx = wx - d->x1;
    dy = wy - d->y1;
    if (dx * dx + dy * dy <= r2) {
      return true;
    }
  }
  return false;
}

static bool custom_wall_is_jamb_return(const IrMap* map, const IrWall* w,
                                       float len) {
  if (len > IR_CUSTOM_OUTER_JAMB_MAX_LEN) {
    return false;
  }
  return custom_wall_point_near_door_endpoint(map, w->floor_id,
                                              w->x0, w->y0, 0.5f) ||
         custom_wall_point_near_door_endpoint(map, w->floor_id,
                                              w->x1, w->y1, 0.5f);
}

static bool custom_endpoint_at_linear_jamb(const IrMap* map,
                                           const IrWall* w,
                                           float px, float py) {
  const float wdx = w->x1 - w->x0;
  const float wdy = w->y1 - w->y0;
  const float wlen = sqrtf(wdx * wdx + wdy * wdy);
  if (wlen <= 1e-5f) {
    return false;
  }
  const float ux = wdx / wlen;
  const float uy = wdy / wlen;
  for (uint32_t i = 0u; i < map->door_count; ++i) {
    const IrDoor* d = &map->doors[i];
    if (d->floor_id != w->floor_id) {
      continue;
    }
    const float ddx = d->x1 - d->x0;
    const float ddy = d->y1 - d->y0;
    const float dlen = sqrtf(ddx * ddx + ddy * ddy);
    if (dlen <= 1e-5f) {
      continue;
    }
    const float dux = ddx / dlen;
    const float duy = ddy / dlen;
    if (fabsf(ux * dux + uy * duy) < 0.7f) {
      continue;
    }
    const float ex[2] = { d->x0, d->x1 };
    const float ey[2] = { d->y0, d->y1 };
    for (int k = 0; k < 2; ++k) {
      const float vx = px - ex[k];
      const float vy = py - ey[k];
      const float along = vx * dux + vy * duy;
      const float perp = fabsf(vx * (-duy) + vy * dux);
      if (fabsf(along) <= 0.75f && perp >= 0.05f && perp <= 3.2f) {
        return true;
      }
    }
  }
  for (uint32_t i = 0u; i < map->shutter_count; ++i) {
    const IrShutter* sh = &map->shutters[i];
    if (sh->floor_id != w->floor_id) {
      continue;
    }
    const float sdx = sh->x1 - sh->x0;
    const float sdy = sh->y1 - sh->y0;
    const float slen = sqrtf(sdx * sdx + sdy * sdy);
    if (slen <= 1e-5f) {
      continue;
    }
    const float sux = sdx / slen;
    const float suy = sdy / slen;
    if (fabsf(ux * sux + uy * suy) < 0.7f) {
      continue;
    }
    const float ex[2] = { sh->x0, sh->x1 };
    const float ey[2] = { sh->y0, sh->y1 };
    for (int k = 0; k < 2; ++k) {
      const float vx = px - ex[k];
      const float vy = py - ey[k];
      const float along = vx * sux + vy * suy;
      const float perp = fabsf(vx * (-suy) + vy * sux);
      if (fabsf(along) <= 1.0f && perp >= 0.05f && perp <= 3.2f) {
        return true;
      }
    }
  }
  return false;
}

static float custom_section_inward_depth(const IrRe9MapSectionDef* sec,
                                         float px, float py,
                                         float ix, float iy) {
  if (!custom_point_in_section_poly(sec, px, py)) {
    return -1.0f;
  }
  float last = 0.0f;
  float gap = 0.0f;
  for (int k = 1; k <= 120; ++k) {
    const float d = 0.5f * (float)k;
    if (custom_point_in_section_poly(sec, px + ix * d, py + iy * d)) {
      last = d;
      gap = 0.0f;
    } else {
      gap += 0.5f;
      if (gap > 2.0f) {
        break;
      }
    }
  }
  return last;
}

static uint32_t custom_wall_section_owner(const IrWall* w, float mx, float my,
                                          float ox, float oy) {
  static const float kProbeDist[3] = { 1.2f, 0.6f, 0.0f };
  for (int pi = 0; pi < 3; ++pi) {
    const float px = mx - ox * kProbeDist[pi];
    const float py = my - oy * kProbeDist[pi];
    int best = -1;
    float best_depth = -1.0f;
    for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
      const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[si];
      if (sec->floor_id != w->floor_id) {
        continue;
      }
      if (px < sec->min_x - 1e-3f || px > sec->max_x + 1e-3f ||
          py < sec->min_y - 1e-3f || py > sec->max_y + 1e-3f) {
        continue;
      }
      if (!custom_point_in_section_poly(sec, px, py)) {
        continue;
      }
      const float depth =
          custom_section_inward_depth(sec, px, py, -ox, -oy);
      if (depth > best_depth + 1e-4f) {
        best_depth = depth;
        best = (int)si;
      }
    }
    if (best >= 0) {
      return (uint32_t)best;
    }
  }
  int best = -1;
  float best_d2 = 1e30f;
  for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
    const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[si];
    if (sec->floor_id != w->floor_id) {
      continue;
    }
    const float d2 = custom_point_section_dist2(sec, mx, my);
    if (d2 < best_d2) {
      best_d2 = d2;
      best = (int)si;
    }
  }
  return best >= 0 ? (uint32_t)best : IR_RE9_SECTION_COUNT;
}

static float custom_wall_outward_walk_distance(const IrMap* map,
                                               const IrWall* w,
                                               float ox, float oy) {
  static const float kSampleT[3] = { 0.25f, 0.5f, 0.75f };
  const float dx = w->x1 - w->x0;
  const float dy = w->y1 - w->y0;
  float best = 100.0f;
  for (int k = 0; k < 3; ++k) {
    const float px = w->x0 + dx * kSampleT[k];
    const float py = w->y0 + dy * kSampleT[k];
    for (int j = 1; j <= 24; ++j) {
      const float d = 0.25f * (float)j;
      if (d >= best) {
        break;
      }
      if (custom_nav_point_walkable(map, w->floor_id,
                                    px + ox * d, py + oy * d)) {
        best = d;
        break;
      }
    }
  }
  return best;
}

static float custom_wall_opposing_distance(const IrMap* map, uint32_t self_index,
                                           const IrWall* w, float ux, float uy,
                                           float ox, float oy) {
  const float len = sqrtf((w->x1 - w->x0) * (w->x1 - w->x0) +
                          (w->y1 - w->y0) * (w->y1 - w->y0));
  float best = 100.0f;
  const uint32_t count = map->wall_count < IR_MAX_WALLS
                             ? map->wall_count
                             : IR_MAX_WALLS;
  for (uint32_t j = 0u; j < count; ++j) {
    if (j == self_index) {
      continue;
    }
    const IrWall* other = &map->walls[j];
    if (other->floor_id != w->floor_id ||
        other->wall_kind != IR_WALL_OUTLINE) {
      continue;
    }
    const CustomWallMeta* om = &g_wall_meta[j];
    if (om->valid == 0u) {
      continue;
    }
    const float odx = other->x1 - other->x0;
    const float ody = other->y1 - other->y0;
    const float olen = sqrtf(odx * odx + ody * ody);
    if (olen < 0.5f || custom_wall_is_jamb_return(map, other, olen)) {
      continue;
    }
    const float oux = odx / olen;
    const float ouy = ody / olen;
    if (fabsf(ux * oux + uy * ouy) < 0.85f) {
      continue;
    }
    if (ox * om->nx + oy * om->ny > -0.5f) {
      continue;
    }
    const float t0 = (other->x0 - w->x0) * ux +
                     (other->y0 - w->y0) * uy;
    const float t1 = (other->x1 - w->x0) * ux +
                     (other->y1 - w->y0) * uy;
    const float overlap =
        ir_minf(len, ir_maxf(t0, t1)) - ir_maxf(0.0f, ir_minf(t0, t1));
    if (overlap <= 0.25f) {
      continue;
    }
    const float mx = (other->x0 + other->x1) * 0.5f;
    const float my = (other->y0 + other->y1) * 0.5f;
    const float perp = (mx - w->x0) * ox + (my - w->y0) * oy;
    if (perp > 0.15f && perp <= 8.0f && perp < best) {
      best = perp;
    }
  }
  return best;
}

static bool custom_miter_join_point(float px, float py,
                                    float d1, float n1x, float n1y,
                                    float u1x, float u1y,
                                    float d2, float n2x, float n2y,
                                    float u2x, float u2y,
                                    float* out_x, float* out_y) {
  const float denom = u1x * u2y - u1y * u2x;
  if (fabsf(denom) < 0.05f) {
    return false;
  }
  const float vx = d1 * n1x - d2 * n2x;
  const float vy = d1 * n1y - d2 * n2y;
  const float t = -(vx * u2y - vy * u2x) / denom;
  const float qx = px + d1 * n1x + t * u1x;
  const float qy = py + d1 * n1y + t * u1y;
  const float limit = ir_maxf(d1, d2) * IR_CUSTOM_OUTER_MITER_LIMIT;
  const float dx = qx - px;
  const float dy = qy - py;
  if (dx * dx + dy * dy > limit * limit) {
    return false;
  }
  *out_x = qx;
  *out_y = qy;
  return true;
}

static void custom_build_walls(const IrMap* map) {
  const uint32_t wall_count = map->wall_count < IR_MAX_WALLS
                                  ? map->wall_count
                                  : IR_MAX_WALLS;
  for (uint32_t i = 0u; i < IR_MAX_WALLS; ++i) {
    g_wall_meta[i].valid = 0u;
  }
  g_outer_wall_count = 0u;

  /* Pass 1: interior/outward side and section ownership for every wall. */
  for (uint32_t i = 0u; i < wall_count; ++i) {
    const IrWall* w = &map->walls[i];
    if (w->wall_kind != IR_WALL_OUTLINE) {
      continue;
    }
    const float dx = w->x1 - w->x0;
    const float dy = w->y1 - w->y0;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.25f) {
      continue;
    }
    const float ux = dx / len;
    const float uy = dy / len;
    const float nx = -uy;
    const float ny = ux;
    static const float kSampleT[3] = { 0.25f, 0.5f, 0.75f };
    static const float kProbeD[3] = { 0.5f, 1.0f, 1.8f };
    float left_score = 0.0f;
    float right_score = 0.0f;
    for (int k = 0; k < 3; ++k) {
      const float px = w->x0 + dx * kSampleT[k];
      const float py = w->y0 + dy * kSampleT[k];
      for (int j = 0; j < 3; ++j) {
        const float d = kProbeD[j];
        const float weight = 1.0f / d;
        if (custom_nav_point_walkable(map, w->floor_id,
                                      px + nx * d, py + ny * d)) {
          left_score += weight;
        }
        if (custom_nav_point_walkable(map, w->floor_id,
                                      px - nx * d, py - ny * d)) {
          right_score += weight;
        }
      }
    }
    float ox = -nx;
    float oy = -ny;
    if (right_score > left_score + 1e-4f) {
      ox = nx;
      oy = ny;
    }
    const float mx = (w->x0 + w->x1) * 0.5f;
    const float my = (w->y0 + w->y1) * 0.5f;
    const uint32_t sec = custom_wall_section_owner(w, mx, my, ox, oy);
    if (sec >= IR_RE9_SECTION_COUNT) {
      continue;
    }
    CustomWallMeta* meta = &g_wall_meta[i];
    meta->valid = 1u;
    meta->floor_id = w->floor_id;
    meta->section_id = (uint8_t)sec;
    meta->nx = ox;
    meta->ny = oy;
    meta->outer_shift = 0.0f;
    meta->jamb0 = custom_endpoint_at_linear_jamb(map, w, w->x0, w->y0) ? 1u : 0u;
    meta->jamb1 = custom_endpoint_at_linear_jamb(map, w, w->x1, w->y1) ? 1u : 0u;
    meta->ix0 = w->x0 + ox * IR_CUSTOM_INNER_SHIFT;
    meta->iy0 = w->y0 + oy * IR_CUSTOM_INNER_SHIFT;
    meta->ix1 = w->x1 + ox * IR_CUSTOM_INNER_SHIFT;
    meta->iy1 = w->y1 + oy * IR_CUSTOM_INNER_SHIFT;
  }

  /* Pass 2: outer companion lines with capped void/opposing-wall distance. */
  for (uint32_t i = 0u; i < wall_count; ++i) {
    CustomWallMeta* meta = &g_wall_meta[i];
    if (meta->valid == 0u) {
      continue;
    }
    const IrWall* w = &map->walls[i];
    const float dx = w->x1 - w->x0;
    const float dy = w->y1 - w->y0;
    const float len = sqrtf(dx * dx + dy * dy);
    if (custom_wall_is_jamb_return(map, w, len)) {
      continue;
    }
    const float ux = dx / len;
    const float uy = dy / len;
    const float ox = meta->nx;
    const float oy = meta->ny;
    const float d_opp =
        custom_wall_opposing_distance(map, i, w, ux, uy, ox, oy);
    const bool has_opp = d_opp < 50.0f;
    const float d_walk = custom_wall_outward_walk_distance(map, w, ox, oy);
    const float d_void = has_opp && d_opp < d_walk ? d_opp : d_walk;
    float outer_off = 0.0f;
    bool has_outer = false;
    if (d_void >= 2.4f && (!has_opp || d_opp >= 3.0f)) {
      outer_off = IR_CUSTOM_OUTER_OFFSET;
      has_outer = true;
    } else if (has_opp && d_opp >= 1.6f) {
      const float safe_off = ir_minf(d_opp * 0.5f, d_opp - 1.0f);
      outer_off = ir_minf(IR_CUSTOM_OUTER_OFFSET, safe_off);
      if (outer_off >= 0.8f) {
        has_outer = true;
      }
    } else if (!has_opp && d_walk >= 1.6f) {
      outer_off = ir_minf(IR_CUSTOM_OUTER_OFFSET, d_walk * 0.5f);
      if (outer_off >= 0.8f) {
        has_outer = true;
      }
    }
    if (!has_outer || g_outer_wall_count >= IR_MAX_WALLS) {
      continue;
    }
    const float outer_shift = IR_CUSTOM_INNER_SHIFT + outer_off;
    meta->has_outer = 1u;
    meta->outer_shift = outer_shift;
    CustomOuterWall* out = &g_outer_walls[g_outer_wall_count++];
    out->floor_id = w->floor_id;
    out->jamb0 = meta->jamb0;
    out->jamb1 = meta->jamb1;
    out->section_id = meta->section_id;
    out->parent_index = i;
    out->x0 = w->x0 + ox * outer_shift;
    out->y0 = w->y0 + oy * outer_shift;
    out->x1 = w->x1 + ox * outer_shift;
    out->y1 = w->y1 + oy * outer_shift;
    out->nx = ox;
    out->ny = oy;
  }

  /* Pass 3: miter consecutive inner-wall corners at the same vertex. */
  for (uint32_t i = 0u; i < wall_count; ++i) {
    CustomWallMeta* meta = &g_wall_meta[i];
    if (meta->valid == 0u) {
      continue;
    }
    const IrWall* w = &map->walls[i];
    const float wdx = w->x1 - w->x0;
    const float wdy = w->y1 - w->y0;
    const float wlen = sqrtf(wdx * wdx + wdy * wdy);
    if (wlen < 1e-5f) {
      continue;
    }
    const float ux = wdx / wlen;
    const float uy = wdy / wlen;
    for (int side = 0; side < 2; ++side) {
      const float px = side == 0 ? w->x0 : w->x1;
      const float py = side == 0 ? w->y0 : w->y1;
      const IrWall* match = NULL;
      int matches = 0;
      for (uint32_t j = 0u; j < wall_count; ++j) {
        if (j == i || g_wall_meta[j].valid == 0u ||
            g_wall_meta[j].floor_id != meta->floor_id) {
          continue;
        }
        const IrWall* ow = &map->walls[j];
        const bool m0 = fabsf(ow->x0 - px) <= IR_CUSTOM_OUTER_JOIN_EPS &&
                        fabsf(ow->y0 - py) <= IR_CUSTOM_OUTER_JOIN_EPS;
        const bool m1 = fabsf(ow->x1 - px) <= IR_CUSTOM_OUTER_JOIN_EPS &&
                        fabsf(ow->y1 - py) <= IR_CUSTOM_OUTER_JOIN_EPS;
        if (m0 || m1) {
          match = ow;
          matches += 1;
        }
      }
      if (matches != 1 || match == NULL) {
        continue;
      }
      const float odx = match->x1 - match->x0;
      const float ody = match->y1 - match->y0;
      const float olen = sqrtf(odx * odx + ody * ody);
      if (olen < 1e-5f) {
        continue;
      }
      float qx = 0.0f;
      float qy = 0.0f;
      if (!custom_miter_join_point(
              px, py, IR_CUSTOM_INNER_SHIFT, meta->nx, meta->ny, ux, uy,
              IR_CUSTOM_INNER_SHIFT, g_wall_meta[match - map->walls].nx,
              g_wall_meta[match - map->walls].ny, odx / olen, ody / olen,
              &qx, &qy)) {
        continue;
      }
      if (side == 0) {
        meta->ix0 = qx;
        meta->iy0 = qy;
      } else {
        meta->ix1 = qx;
        meta->iy1 = qy;
      }
    }
  }

  /* Pass 4: miter consecutive outer-wall corners at the same vertex. */
  for (uint32_t i = 0u; i < g_outer_wall_count; ++i) {
    CustomOuterWall* e = &g_outer_walls[i];
    const IrWall* parent = &map->walls[e->parent_index];
    const CustomWallMeta* pm = &g_wall_meta[e->parent_index];
    const float pdx = parent->x1 - parent->x0;
    const float pdy = parent->y1 - parent->y0;
    const float plen = sqrtf(pdx * pdx + pdy * pdy);
    if (plen < 1e-5f) {
      continue;
    }
    const float pux = pdx / plen;
    const float puy = pdy / plen;
    for (int side = 0; side < 2; ++side) {
      const float px = side == 0 ? parent->x0 : parent->x1;
      const float py = side == 0 ? parent->y0 : parent->y1;
      const CustomOuterWall* match = NULL;
      int matches = 0;
      for (uint32_t j = 0u; j < g_outer_wall_count; ++j) {
        if (j == i) {
          continue;
        }
        const CustomOuterWall* o = &g_outer_walls[j];
        if (o->floor_id != e->floor_id) {
          continue;
        }
        const IrWall* op = &map->walls[o->parent_index];
        const bool m0 = fabsf(op->x0 - px) <= IR_CUSTOM_OUTER_JOIN_EPS &&
                        fabsf(op->y0 - py) <= IR_CUSTOM_OUTER_JOIN_EPS;
        const bool m1 = fabsf(op->x1 - px) <= IR_CUSTOM_OUTER_JOIN_EPS &&
                        fabsf(op->y1 - py) <= IR_CUSTOM_OUTER_JOIN_EPS;
        if (m0 || m1) {
          match = o;
          matches += 1;
        }
      }
      if (matches != 1 || match == NULL) {
        continue;
      }
      const IrWall* op = &map->walls[match->parent_index];
      const float odx = op->x1 - op->x0;
      const float ody = op->y1 - op->y0;
      const float olen = sqrtf(odx * odx + ody * ody);
      if (olen < 1e-5f) {
        continue;
      }
      const CustomWallMeta* om2 = &g_wall_meta[match->parent_index];
      float qx = 0.0f;
      float qy = 0.0f;
      if (!custom_miter_join_point(
              px, py, pm->outer_shift, e->nx, e->ny, pux, puy,
              om2->outer_shift, match->nx, match->ny,
              odx / olen, ody / olen, &qx, &qy)) {
        continue;
      }
      if (side == 0) {
        e->x0 = qx;
        e->y0 = qy;
      } else {
        e->x1 = qx;
        e->y1 = qy;
      }
    }
  }
}

static void custom_map_cache_rebuild(const IrMap* map) {
  for (uint32_t i = 0u; i < map->nav_tri_count && i < IR_MAX_NAV_TRIS; ++i) {
    const IrNavTri* tri = &map->nav_tris[i];
    const IrNavVert* a = &map->nav_verts[tri->v[0]];
    const IrNavVert* b = &map->nav_verts[tri->v[1]];
    const IrNavVert* c = &map->nav_verts[tri->v[2]];
    CustomNavTriBBox* bb = &g_nav_tri_bbox[i];
    bb->min_x = ir_minf(a->x, ir_minf(b->x, c->x));
    bb->max_x = ir_maxf(a->x, ir_maxf(b->x, c->x));
    bb->min_y = ir_minf(a->y, ir_minf(b->y, c->y));
    bb->max_y = ir_maxf(a->y, ir_maxf(b->y, c->y));
  }
  for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
    g_section_ear_count[si] = (uint8_t)custom_ear_clip_section(
        &IR_RE9_SECTIONS[si], g_section_ears[si],
        (int)IR_RE9_SECTION_MAX_VERTS);
  }
  custom_build_door_owners(map);
  custom_build_fills(map);
  custom_build_walls(map);
}

static void custom_map_cache_prepare(const IrMap* map) {
  if (map == NULL) {
    return;
  }
  const bool same =
      g_custom_cache_valid &&
      g_custom_cache_map == map &&
      g_custom_cache_walls == map->walls &&
      g_custom_cache_wall_count == map->wall_count &&
      g_custom_cache_doors == map->doors &&
      g_custom_cache_door_count == map->door_count &&
      g_custom_cache_shutters == map->shutters &&
      g_custom_cache_shutter_count == map->shutter_count &&
      g_custom_cache_verts == map->nav_verts &&
      g_custom_cache_vert_count == map->nav_vert_count &&
      g_custom_cache_tris == map->nav_tris &&
      g_custom_cache_tri_count == map->nav_tri_count;
  if (same) {
    return;
  }
  custom_map_cache_rebuild(map);
  g_custom_cache_valid = true;
  g_custom_cache_map = map;
  g_custom_cache_walls = map->walls;
  g_custom_cache_wall_count = map->wall_count;
  g_custom_cache_doors = map->doors;
  g_custom_cache_door_count = map->door_count;
  g_custom_cache_shutters = map->shutters;
  g_custom_cache_shutter_count = map->shutter_count;
  g_custom_cache_verts = map->nav_verts;
  g_custom_cache_vert_count = map->nav_vert_count;
  g_custom_cache_tris = map->nav_tris;
  g_custom_cache_tri_count = map->nav_tri_count;
}

static IrRgba rgba_lerp(IrRgba a, IrRgba b, float t) {
  const float tt = ir_clampf(t, 0.0f, 1.0f);
  const IrRgba out = {
    (uint8_t)ir_clampf((float)a.r + ((float)b.r - (float)a.r) * tt + 0.5f,
                       0.0f, 255.0f),
    (uint8_t)ir_clampf((float)a.g + ((float)b.g - (float)a.g) * tt + 0.5f,
                       0.0f, 255.0f),
    (uint8_t)ir_clampf((float)a.b + ((float)b.b - (float)a.b) * tt + 0.5f,
                       0.0f, 255.0f),
    (uint8_t)ir_clampf((float)a.a + ((float)b.a - (float)a.a) * tt + 0.5f,
                       0.0f, 255.0f)
  };
  return out;
}

static IrRgba rgba_from_packed(uint32_t v) {
  const IrRgba out = {
    (uint8_t)(v & 0xFFu),
    (uint8_t)((v >> 8) & 0xFFu),
    (uint8_t)((v >> 16) & 0xFFu),
    (uint8_t)((v >> 24) & 0xFFu)
  };
  return out;
}

static IrRgba rgba_scale_alpha(IrRgba c, float factor) {
  const IrRgba out = {
    c.r, c.g, c.b,
    (uint8_t)ir_clampf((float)c.a * factor + 0.5f, 0.0f, 255.0f)
  };
  return out;
}

static void emit_custom_room_fills(const MapStroke* stroke, uint32_t floor_id) {
  for (uint32_t si = 0u; si < IR_RE9_SECTION_COUNT; ++si) {
    const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[si];
    if (sec->floor_id != floor_id) {
      continue;
    }
    float u_a = 1.0f;
    float e_a = 1.0f;
    if (!custom_section_reveal(stroke, si, &u_a, &e_a)) {
      continue;
    }
    const uint32_t count = g_fill_count[si];
    if (count == 0u) {
      continue;
    }
    IrRgba col = rgba_lerp(IR_COLOR_CUSTOM_ROOM_MAPPED,
                           IR_COLOR_CUSTOM_ROOM_FILL, e_a);
    col = rgba_scale_alpha(col, u_a);
    if (col.a == 0u) {
      continue;
    }
    set_color(col);
    const uint32_t start = g_fill_start[si];
    for (uint32_t i = 0u; i < count; ++i) {
      const CustomFillTri* tri = &g_fill_tris[start + i];
      float ax = 0.0f;
      float ay = 0.0f;
      float bx = 0.0f;
      float by = 0.0f;
      float cx = 0.0f;
      float cy = 0.0f;
      camera_world_to_screen(stroke->camera, tri->ax, tri->ay, &ax, &ay);
      camera_world_to_screen(stroke->camera, tri->bx, tri->by, &bx, &by);
      camera_world_to_screen(stroke->camera, tri->cx, tri->cy, &cx, &cy);
      sgl_v2f(ax, ay);
      sgl_v2f(bx, by);
      sgl_v2f(cx, cy);
    }
  }
}

static void emit_world_quad(const MapStroke* stroke,
                            const float* wx, const float* wy, IrRgba color) {
  float sx[4];
  float sy[4];
  for (int i = 0; i < 4; ++i) {
    camera_world_to_screen(stroke->camera, wx[i], wy[i], &sx[i], &sy[i]);
  }
  emit_quad_xy(sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], sx[3], sy[3], color);
}

static void emit_custom_stair_treads(const MapStroke* stroke,
                                     uint32_t floor_id) {
  const uint32_t stair_total =
      (uint32_t)(sizeof(IR_CUSTOM_STAIRS) / sizeof(IR_CUSTOM_STAIRS[0]));
  for (uint32_t si = 0u; si < stair_total; ++si) {
    const CustomVisualStair* st = &IR_CUSTOM_STAIRS[si];
    if (st->floor_id != floor_id) {
      continue;
    }
    float u_a = 1.0f;
    float e_a = 1.0f;
    if (!custom_section_reveal(stroke, st->section_id, &u_a, &e_a)) {
      continue;
    }
    (void)u_a;
    if (e_a <= 0.004f) {
      continue;
    }
    const int count = st->tread_count > 0u ? (int)st->tread_count : 1;
    if (st->shape == IR_CUSTOM_STAIR_SHAPE_CURVED) {
      const float sweep = st->arc_angle_high - st->arc_angle_low;
      const float r_mid = (st->arc_r_in + st->arc_r_out) * 0.5f;
      const float half_ang =
          r_mid > 1e-4f ? st->thickness * 0.5f / r_mid : 0.02f;
      for (int i = 0; i < count; ++i) {
        const float t = count > 1 ? (float)i / (float)(count - 1) : 0.0f;
        IrRgba col = rgba_lerp(rgba_from_packed(st->low_color),
                               rgba_from_packed(st->high_color), t);
        col = rgba_scale_alpha(col, e_a);
        if (col.a == 0u) {
          continue;
        }
        const float ang = st->arc_angle_low + sweep * t;
        const float a0 = ang - half_ang;
        const float a1 = ang + half_ang;
        const float c0 = cosf(a0);
        const float s0 = sinf(a0);
        const float c1 = cosf(a1);
        const float s1 = sinf(a1);
        float wx[4];
        float wy[4];
        wx[0] = st->arc_cx + c0 * st->arc_r_in;
        wy[0] = st->arc_cy + s0 * st->arc_r_in;
        wx[1] = st->arc_cx + c0 * st->arc_r_out;
        wy[1] = st->arc_cy + s0 * st->arc_r_out;
        wx[2] = st->arc_cx + c1 * st->arc_r_out;
        wy[2] = st->arc_cy + s1 * st->arc_r_out;
        wx[3] = st->arc_cx + c1 * st->arc_r_in;
        wy[3] = st->arc_cy + s1 * st->arc_r_in;
        emit_world_quad(stroke, wx, wy, col);
      }
      continue;
    }
    const float pdx = st->end_x - st->start_x;
    const float pdy = st->end_y - st->start_y;
    const bool stack_y = fabsf(pdy) >= fabsf(pdx);
    for (int i = 0; i < count; ++i) {
      const float t = count > 1 ? (float)i / (float)(count - 1) : 0.0f;
      IrRgba col = rgba_lerp(rgba_from_packed(st->low_color),
                               rgba_from_packed(st->high_color), t);
      col = rgba_scale_alpha(col, e_a);
      if (col.a == 0u) {
        continue;
      }
      const float cx = st->start_x + pdx * t;
      const float cy = st->start_y + pdy * t;
      const float half_t = st->thickness * 0.5f;
      float wx[4];
      float wy[4];
      if (stack_y) {
        wx[0] = st->x0;
        wy[0] = cy - half_t;
        wx[1] = st->x1;
        wy[1] = cy - half_t;
        wx[2] = st->x1;
        wy[2] = cy + half_t;
        wx[3] = st->x0;
        wy[3] = cy + half_t;
      } else {
        wx[0] = cx - half_t;
        wy[0] = st->y0;
        wx[1] = cx - half_t;
        wy[1] = st->y1;
        wx[2] = cx + half_t;
        wy[2] = st->y1;
        wx[3] = cx + half_t;
        wy[3] = st->y0;
      }
      emit_world_quad(stroke, wx, wy, col);
    }
  }
}

static void emit_custom_walls(const MapStroke* stroke, uint32_t floor_id) {
  const float wall_px =
      ir_maxf(1.0f * stroke->pixels_per_world, 1.0f);
  const float cap = wall_px * 0.5f;
  const uint32_t wall_count = stroke->map->wall_count < IR_MAX_WALLS
                                  ? stroke->map->wall_count
                                  : IR_MAX_WALLS;

  /* Outer companion lines first so inner faces win at tight shared walls. */
  for (uint32_t i = 0u; i < g_outer_wall_count; ++i) {
    const CustomOuterWall* ow = &g_outer_walls[i];
    if (ow->floor_id != floor_id) {
      continue;
    }
    float u_a = 1.0f;
    float e_a = 1.0f;
    if (!custom_section_reveal(stroke, ow->section_id, &u_a, &e_a)) {
      continue;
    }
    IrRgba col = rgba_lerp(IR_COLOR_CUSTOM_WALL_OUTER_MAPPED,
                           IR_COLOR_CUSTOM_WALL_OUTER_ENTERED, e_a);
    col = rgba_scale_alpha(col, u_a);
    if (col.a == 0u) {
      continue;
    }
    const float e0 = ow->jamb0 != 0u ? 0.0f : cap;
    const float e1 = ow->jamb1 != 0u ? 0.0f : cap;
    emit_world_segment_ext(stroke, ow->x0, ow->y0, ow->x1, ow->y1,
                           wall_px, e0, e1, col);
  }

  /* Inner collision-wall face. */
  for (uint32_t i = 0u; i < wall_count; ++i) {
    const CustomWallMeta* meta = &g_wall_meta[i];
    if (meta->valid == 0u || meta->floor_id != floor_id) {
      continue;
    }
    float u_a = 1.0f;
    float e_a = 1.0f;
    if (!custom_section_reveal(stroke, meta->section_id, &u_a, &e_a)) {
      continue;
    }
    IrRgba col = rgba_lerp(IR_COLOR_CUSTOM_WALL_INNER_MAPPED,
                           IR_COLOR_CUSTOM_WALL_INNER_ENTERED, e_a);
    col = rgba_scale_alpha(col, u_a);
    if (col.a == 0u) {
      continue;
    }
    const IrWall* w = &stroke->map->walls[i];
    const float e0 = near_door_endpoint(stroke, w->x0, w->y0) ? 0.0f : cap;
    const float e1 = near_door_endpoint(stroke, w->x1, w->y1) ? 0.0f : cap;
    emit_world_segment_ext(stroke, meta->ix0, meta->iy0,
                           meta->ix1, meta->iy1,
                           wall_px, e0, e1, col);
  }
}

static void emit_custom_map_geometry(const MapStroke* stroke,
                                     uint32_t floor_id) {
  custom_map_cache_prepare(stroke->map);
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();
  emit_custom_room_fills(stroke, floor_id);
  emit_custom_stair_treads(stroke, floor_id);
  emit_custom_walls(stroke, floor_id);
  sgl_end();
  sgl_pop_pipeline();
}

static void emit_custom_doors(const MapStroke* stroke, uint32_t floor_id) {
  const IrMap* map = stroke->map;
  const float ppw = stroke->pixels_per_world;
  const float bar_thick_px = ir_maxf(4.65f * ppw, 3.6f);
  const float outer_thick_px =
      bar_thick_px * IR_COLOR_RE9_DOOR_BAR_OPAQUE_SCALE;
  const float inner_thick_px =
      bar_thick_px * IR_COLOR_RE9_DOOR_BAR_CORE_SCALE;
  const float border_px = outer_thick_px * IR_COLOR_RE9_DOOR_BAR_BORDER_FRAC;
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();
  for (uint32_t i = 0u; i < map->door_count; ++i) {
    const IrDoor* door = &map->doors[i];
    if (door->floor_id != floor_id) {
      continue;
    }
    const float dmx = (door->x0 + door->x1) * 0.5f;
    const float dmy = (door->y0 + door->y1) * 0.5f;
    if (stroke_point_reveal_status(stroke, floor_id, dmx, dmy, 12.0f) ==
        IR_MAP_SEC_LOCKED) {
      continue;
    }
    IrRgba col = IR_COLOR_WHITE;
    if (door->color == DOOR_RED) {
      col = IR_COLOR_RE9_DOOR_LOCKED;
    } else if (door->color == DOOR_BLUE) {
      col = IR_COLOR_RE9_DOOR_OPEN;
    }
    const IrRgba border_col =
        rgba_scale_rgb(col, IR_COLOR_RE9_DOOR_BAR_BORDER_SCALE);
    /* Outer opaque dark-tinted bar spans the full door collision span. */
    emit_world_segment(stroke, door->x0, door->y0, door->x1, door->y1,
                       outer_thick_px, 0.0f, border_col);
    const float dx = door->x1 - door->x0;
    const float dy = door->y1 - door->y0;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len <= 1e-4f) {
      continue;
    }
    const float ux = dx / len;
    const float uy = dy / len;
    float inset_world = ppw > 1e-6f ? border_px / ppw : 0.0f;
    if (inset_world > len * 0.25f) {
      inset_world = len * 0.25f;
    }
    /* Bright core fill inset by one border thickness on every side. */
    emit_world_segment(stroke, door->x0 + ux * inset_world,
                       door->y0 + uy * inset_world,
                       door->x1 - ux * inset_world,
                       door->y1 - uy * inset_world,
                       inner_thick_px, 0.0f, col);
  }
  sgl_end();
  sgl_pop_pipeline();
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
  stroke.door_px = ir_clampf(3.6f * ppw, 3.0f, 16.0f);
  stroke.stair_rail_px = stroke.wall_px * 0.92f;
  stroke.stair_tread_px = stroke.wall_px * 0.72f;
  stroke.portal_px = ir_maxf(1.25f, stroke.wall_px * 0.75f);
  stroke.tick_px = ir_maxf(1.2f, stroke.wall_px * 0.65f);

  /* Clip map contents cleanly inside the framed RE9 viewport box. */
  float fx0 = 0.0f;
  float fy0 = 0.0f;
  float fx1 = 0.0f;
  float fy1 = 0.0f;
  camera_map_frame_rect(camera, &fx0, &fy0, &fx1, &fy1);
  const float dpi = camera->dpi_scale > 0.0f ? camera->dpi_scale : 1.0f;
  const int sc_x = (int)floorf(fx0 * dpi);
  const int sc_y = (int)floorf(fy0 * dpi);
  const int sc_w = (int)ceilf((fx1 - fx0) * dpi);
  const int sc_h = (int)ceilf((fy1 - fy0) * dpi);
  sgl_scissor_rect(sc_x, sc_y, sc_w > 1 ? sc_w : 1, sc_h > 1 ? sc_h : 1, true);

  if (state->custom_map_mode) {
    emit_custom_map_geometry(&stroke, floor_id);
    sgl_begin_triangles();
    if (!re9_assets_has_ladder()) {
      emit_portals(&stroke, floor_id);
    }
    emit_shutters(&stroke, floor_id);
    emit_door_halos(&stroke, floor_id);
    sgl_end();
    emit_custom_doors(&stroke, floor_id);
    sgl_begin_triangles();
    emit_door_brackets(&stroke, floor_id);
    emit_debug_overlays(&stroke, floor_id);
    emit_route_curves(&stroke, state, floor_id);
    emit_item_backings(&stroke, state, floor_id);
    sgl_end();
  } else {
    const bool has_re9_floor = re9_assets_has_floor(floor_id);
    if (has_re9_floor) {
      emit_re9_floor_map(&stroke, floor_id);
    }

    sgl_begin_triangles();
    if (!has_re9_floor) {
      emit_walls(&stroke, floor_id);
      emit_stairs(&stroke, floor_id);
    }
    if (!re9_assets_has_ladder()) {
      emit_portals(&stroke, floor_id);
    }
    emit_shutters(&stroke, floor_id);
    emit_door_halos(&stroke, floor_id);
    emit_doors(&stroke, floor_id);
    emit_door_brackets(&stroke, floor_id);
    emit_debug_overlays(&stroke, floor_id);
    emit_route_curves(&stroke, state, floor_id);
    emit_item_backings(&stroke, state, floor_id);
    sgl_end();
  }

  if (!state->custom_map_mode) {
    emit_re9_doors(&stroke, floor_id);
  }
  emit_re9_portals(&stroke, floor_id);
  emit_item_icons(&stroke, state, floor_id);
  emit_item_reveal_rings(&stroke, state, floor_id);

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

  emit_muzzle_flash(&stroke, state);

  emit_nearby_pickup_prompt(&stroke, state, fons, font_id);
  emit_map_inner_edge_fade(camera, fx0, fy0, fx1, fy1);

  /* Lift map scissor before HUD and overlay (sgl records scissor per draw;
     sfons_flush is called once per frame in main.c before sgl_draw). */
  sgl_scissor_rect(0, 0, (int)ceilf(camera->viewport_w * dpi),
                   (int)ceilf(camera->viewport_h * dpi), true);
}

void render_map_draw_overlay(const AppState* state, FONScontext* fons,
                             int font_id) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  MapStroke stroke;
  stroke.map = &state->map;
  stroke.camera = &state->camera;
  stroke.app = state;
  stroke.floor_id = state->active_floor;
  stroke.pixels_per_world = camera_pixels_per_world(&state->camera);
  stroke.wall_px = 2.0f;
  stroke.door_px = 4.0f;
  stroke.stair_rail_px = 2.0f;
  stroke.stair_tread_px = 1.5f;
  stroke.portal_px = 1.5f;
  stroke.tick_px = 1.5f;
  emit_map_reticle_cursor(&stroke, state);
  emit_aim_reticle(&stroke, state);
  emit_item_hover_tooltip(&stroke, state, fons, font_id);
}
