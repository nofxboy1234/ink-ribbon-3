#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "fontstash.h"
#include "sokol_fontstash.h"

#include "camera.h"
#include "inventory.h"
#include "items.h"
#include "math2d.h"
#include "re9_assets.h"
#include "render_hud.h"
#include "theme.h"

static const char kPlanBannerText[] =
    "PLAN MODE [PAUSED] \xE2\x80\x94 Click: Add | Drag: Move | "
    "Right-Click: Delete | Space: Go | C: Clear | P: Exit";
static const char kPlanBlockedText[] =
    "ROUTE BLOCKED / UNREACHABLE \xE2\x80\x94 Red door or shutter "
    "blocks the path";

typedef struct Re9HudLayout {
  float vw;
  float vh;
  float s;          /* responsive UI scale (1.0 at 1080p) */
  float fx0;        /* inner map frame left */
  float fy0;        /* inner map frame top */
  float fx1;        /* inner map frame right */
  float fy1;        /* inner map frame bottom */
  float rail_w;     /* left & right rail width */
  float rail_lx;    /* center X of left floor rail */
  float rail_rx;    /* center X of right zoom rail */
  float mid_y;      /* vertical center of frame */
  float up_y;       /* floor up triangle center Y */
  float down_y;     /* floor down triangle center Y */
  float diamond_y[4]; /* Y for floor_id 0=B, 1=1F, 2=2F, 3=3F */
  float diamond_r;  /* diamond half-size */
  float zoom_in_y;  /* [+] button center Y */
  float zoom_out_y; /* [-] button center Y */
  float zoom_btn_r; /* half-size of [+]/[-] button */
  float track_y0;   /* top of zoom track */
  float track_y1;   /* bottom of zoom track */
  float tab_y;      /* top of top-right tabs */
  float tab_h;      /* height of top-right tabs */
  float tab_w;      /* width of each top-right tab */
  float tab_x[4];   /* MAP, INV, PLAN, DEBUG tab left X */
} Re9HudLayout;

static Re9HudLayout hud_compute_layout(const IrCamera* camera) {
  Re9HudLayout l;
  l.vw = (camera != NULL && camera->viewport_w > 1.0f) ? camera->viewport_w : 1600.0f;
  l.vh = (camera != NULL && camera->viewport_h > 1.0f) ? camera->viewport_h : 900.0f;
  l.s = ir_maxf(l.vh / 1080.0f, 0.55f);
  camera_map_frame_rect(camera, &l.fx0, &l.fy0, &l.fx1, &l.fy1);

  l.rail_w = 46.0f * l.s;
  l.rail_lx = l.fx0 - l.rail_w * 0.5f;
  l.rail_rx = l.fx1 + l.rail_w * 0.5f;
  l.mid_y = (l.fy0 + l.fy1) * 0.5f;

  const float step = 42.0f * l.s;
  /* Top-to-bottom: 3F (id=3), 2F (id=2), 1F (id=1), B (id=0). */
  l.diamond_y[3] = l.mid_y - 1.5f * step;
  l.diamond_y[2] = l.mid_y - 0.5f * step;
  l.diamond_y[1] = l.mid_y + 0.5f * step;
  l.diamond_y[0] = l.mid_y + 1.5f * step;
  l.diamond_r = 7.0f * l.s;
  l.up_y = l.mid_y - 2.65f * step;
  l.down_y = l.mid_y + 2.65f * step;

  l.zoom_btn_r = 10.0f * l.s;
  l.zoom_in_y = l.fy0 + 168.0f * l.s;
  l.zoom_out_y = l.fy1 - 168.0f * l.s;
  if (l.zoom_out_y < l.zoom_in_y + 90.0f * l.s) {
    l.zoom_in_y = l.fy0 + (l.fy1 - l.fy0) * 0.22f;
    l.zoom_out_y = l.fy1 - (l.fy1 - l.fy0) * 0.22f;
  }
  l.track_y0 = l.zoom_in_y + 24.0f * l.s;
  l.track_y1 = l.zoom_out_y - 24.0f * l.s;

  l.tab_w = 78.0f * l.s;
  l.tab_h = 40.0f * l.s;
  l.tab_y = l.fy0 * 0.28f;
  const float tab_gap = 10.0f * l.s;
  const float total_tabs_w = 4.0f * l.tab_w + 3.0f * tab_gap;
  const float tabs_x0 = l.fx1 - total_tabs_w - 40.0f * l.s;
  for (int i = 0; i < 4; ++i) {
    l.tab_x[i] = tabs_x0 + (float)i * (l.tab_w + tab_gap);
  }
  return l;
}

static void hud_color(IrRgba c) {
  sgl_c4f((float)c.r / 255.0f, (float)c.g / 255.0f,
          (float)c.b / 255.0f, (float)c.a / 255.0f);
}

static void hud_quad(float x, float y, float w, float h, IrRgba color) {
  if (w <= 0.0f || h <= 0.0f) {
    return;
  }
  hud_color(color);
  sgl_v2f(x, y);
  sgl_v2f(x + w, y);
  sgl_v2f(x + w, y + h);
  sgl_v2f(x, y);
  sgl_v2f(x + w, y + h);
  sgl_v2f(x, y + h);
}

static void hud_line(float x0, float y0, float x1, float y1, float thickness,
                     IrRgba color) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 1e-6f) {
    return;
  }
  const float ux = dx / len;
  const float uy = dy / len;
  const float nx = -uy * thickness * 0.5f;
  const float ny = ux * thickness * 0.5f;
  hud_color(color);
  sgl_v2f(x0 + nx, y0 + ny);
  sgl_v2f(x1 + nx, y1 + ny);
  sgl_v2f(x1 - nx, y1 - ny);
  sgl_v2f(x0 + nx, y0 + ny);
  sgl_v2f(x1 - nx, y1 - ny);
  sgl_v2f(x0 - nx, y0 - ny);
}

static void hud_rect_outline(float x, float y, float w, float h, float thickness,
                             IrRgba color) {
  hud_line(x, y, x + w, y, thickness, color);
  hud_line(x + w, y, x + w, y + h, thickness, color);
  hud_line(x + w, y + h, x, y + h, thickness, color);
  hud_line(x, y + h, x, y, thickness, color);
}

static void hud_diamond_fill(float cx, float cy, float r, IrRgba color) {
  hud_color(color);
  sgl_v2f(cx, cy - r);
  sgl_v2f(cx + r, cy);
  sgl_v2f(cx, cy + r);
  sgl_v2f(cx, cy - r);
  sgl_v2f(cx, cy + r);
  sgl_v2f(cx - r, cy);
}

static void hud_diamond_outline(float cx, float cy, float r, float thick,
                                IrRgba color) {
  hud_line(cx, cy - r, cx + r, cy, thick, color);
  hud_line(cx + r, cy, cx, cy + r, thick, color);
  hud_line(cx, cy + r, cx - r, cy, thick, color);
  hud_line(cx - r, cy, cx, cy - r, thick, color);
}

static void hud_triangle_fill(float x0, float y0, float x1, float y1,
                              float x2, float y2, IrRgba color) {
  hud_color(color);
  sgl_v2f(x0, y0);
  sgl_v2f(x1, y1);
  sgl_v2f(x2, y2);
}

static void hud_disc(float cx, float cy, float radius, IrRgba color) {
  const int segments = 12;
  hud_color(color);
  for (int i = 0; i < segments; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segments);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segments);
    sgl_v2f(cx, cy);
    sgl_v2f(cx + cosf(a0) * radius, cy + sinf(a0) * radius);
    sgl_v2f(cx + cosf(a1) * radius, cy + sinf(a1) * radius);
  }
}

static void hud_ring(float cx, float cy, float r, float thick, IrRgba color) {
  const int segs = 20;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    hud_line(cx + cosf(a0) * r, cy + sinf(a0) * r,
             cx + cosf(a1) * r, cy + sinf(a1) * r, thick, color);
  }
}

static void hud_radial_glow(float cx, float cy, float rx, float ry,
                            IrRgba color, float center_alpha) {
  const int segs = 24;
  const float r = (float)color.r / 255.0f;
  const float g = (float)color.g / 255.0f;
  const float b = (float)color.b / 255.0f;
  for (int i = 0; i < segs; ++i) {
    const float a0 = (float)i * (2.0f * IR_PI / (float)segs);
    const float a1 = (float)(i + 1) * (2.0f * IR_PI / (float)segs);
    sgl_c4f(r, g, b, center_alpha);
    sgl_v2f(cx, cy);
    sgl_c4f(r, g, b, 0.0f);
    sgl_v2f(cx + cosf(a0) * rx, cy + sinf(a0) * ry);
    sgl_v2f(cx + cosf(a1) * rx, cy + sinf(a1) * ry);
  }
}

static void hud_faded_hline(float x0, float x1, float y, float thickness,
                            float fade_l, float fade_r, IrRgba color) {
  const float half = thickness * 0.5f;
  const float r = (float)color.r / 255.0f;
  const float g = (float)color.g / 255.0f;
  const float b = (float)color.b / 255.0f;
  const float a = (float)color.a / 255.0f;
  const float xm0 = x0 + fade_l;
  const float xm1 = x1 - fade_r;
  if (xm1 <= xm0) {
    return;
  }
  /* Left fade */
  sgl_c4f(r, g, b, 0.0f); sgl_v2f(x0, y - half);
  sgl_c4f(r, g, b, a);    sgl_v2f(xm0, y - half);
  sgl_v2f(xm0, y + half);
  sgl_c4f(r, g, b, 0.0f); sgl_v2f(x0, y - half);
  sgl_c4f(r, g, b, a);    sgl_v2f(xm0, y + half);
  sgl_c4f(r, g, b, 0.0f); sgl_v2f(x0, y + half);
  /* Center solid */
  sgl_c4f(r, g, b, a);
  sgl_v2f(xm0, y - half); sgl_v2f(xm1, y - half); sgl_v2f(xm1, y + half);
  sgl_v2f(xm0, y - half); sgl_v2f(xm1, y + half); sgl_v2f(xm0, y + half);
  /* Right fade */
  sgl_c4f(r, g, b, a);    sgl_v2f(xm1, y - half);
  sgl_c4f(r, g, b, 0.0f); sgl_v2f(x1, y - half);
  sgl_v2f(x1, y + half);
  sgl_c4f(r, g, b, a);    sgl_v2f(xm1, y - half);
  sgl_c4f(r, g, b, 0.0f); sgl_v2f(x1, y + half);
  sgl_c4f(r, g, b, a);    sgl_v2f(xm1, y + half);
}

/* Full-screen subtle RE9 dotted grid behind the entire UI (17px period at 1080p,
   every 2nd intersection dot brighter matching sec_050.png), smoothly fading
   opacity on the left and right edges of the screen. */
void render_hud_draw_background(const AppState* state) {
  if (state == NULL) {
    return;
  }
  const Re9HudLayout l = hud_compute_layout(&state->camera);
  const float step = 17.0f * l.s;
  const float dot_half_lo = ir_maxf(0.85f * l.s, 0.65f);
  const float dot_half_hi = ir_maxf(1.10f * l.s, 0.85f);
  const float edge_w = l.vw * 0.16f;
  const IrRgba dc_lo = IR_COLOR_RE9_GRID_DOT;
  const IrRgba dc_hi = IR_COLOR_RE9_GRID_DOT_HI;
  const float lr = (float)dc_lo.r / 255.0f;
  const float lg = (float)dc_lo.g / 255.0f;
  const float lb = (float)dc_lo.b / 255.0f;
  const float la = (float)dc_lo.a / 255.0f;
  const float hr = (float)dc_hi.r / 255.0f;
  const float hg = (float)dc_hi.g / 255.0f;
  const float hb = (float)dc_hi.b / 255.0f;
  const float ha = (float)dc_hi.a / 255.0f;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  const int cols = (int)(l.vw / step) + 1;
  const int rows = (int)(l.vh / step) + 1;
  for (int ix = 0; ix < cols; ++ix) {
    const float x = ((float)ix + 0.5f) * step;
    float fx = 1.0f;
    if (x < edge_w) {
      const float t = ir_clampf(x / edge_w, 0.0f, 1.0f);
      fx = t * t * (3.0f - 2.0f * t);
    } else if (x > l.vw - edge_w) {
      const float t = ir_clampf((l.vw - x) / edge_w, 0.0f, 1.0f);
      fx = t * t * (3.0f - 2.0f * t);
    }
    if (ha * fx < 0.008f) {
      continue;
    }
    const bool even_col = (ix & 1) == 0;
    for (int iy = 0; iy < rows; ++iy) {
      const float y = ((float)iy + 0.5f) * step;
      const bool major = even_col && ((iy & 1) == 0);
      const float h = major ? dot_half_hi : dot_half_lo;
      if (major) {
        sgl_c4f(hr, hg, hb, ha * fx);
      } else {
        sgl_c4f(lr, lg, lb, la * fx);
      }
      const float x0 = x - h;
      const float y0 = y - h;
      const float x1 = x + h;
      const float y1 = y + h;
      sgl_v2f(x0, y0); sgl_v2f(x1, y0); sgl_v2f(x1, y1);
      sgl_v2f(x0, y0); sgl_v2f(x1, y1); sgl_v2f(x0, y1);
    }
  }

  sgl_end();
  sgl_pop_pipeline();
}

int render_hud_hit_test(const IrCamera* camera, float logical_x, float logical_y) {
  if (camera == NULL) {
    return IR_HUD_HIT_NONE;
  }
  const Re9HudLayout l = hud_compute_layout(camera);

  /* Left floor rail interactive controls. */
  const float left_x0 = l.fx0 - l.rail_w;
  const float left_x1 = l.fx0;
  if (logical_x >= left_x0 && logical_x <= left_x1 &&
      logical_y >= l.fy0 && logical_y <= l.fy1) {
    if (fabsf(logical_y - l.up_y) <= 20.0f * l.s) {
      return IR_HUD_HIT_FLOOR_UP;
    }
    if (fabsf(logical_y - l.down_y) <= 20.0f * l.s) {
      return IR_HUD_HIT_FLOOR_DOWN;
    }
    for (int f = 0; f < 4; ++f) {
      if (fabsf(logical_y - l.diamond_y[f]) <= 19.0f * l.s) {
        return f;
      }
    }
    return IR_HUD_HIT_BAR;
  }

  /* Right zoom rail interactive controls. */
  const float right_x0 = l.fx1;
  const float right_x1 = l.fx1 + l.rail_w;
  if (logical_x >= right_x0 && logical_x <= right_x1 &&
      logical_y >= l.fy0 && logical_y <= l.fy1) {
    if (logical_y <= l.zoom_in_y + 18.0f * l.s &&
        logical_y >= l.zoom_in_y - 44.0f * l.s) {
      return IR_HUD_HIT_ZOOM_IN;
    }
    if (logical_y >= l.zoom_out_y - 18.0f * l.s &&
        logical_y <= l.zoom_out_y + 44.0f * l.s) {
      return IR_HUD_HIT_ZOOM_OUT;
    }
    return IR_HUD_HIT_BAR;
  }

  /* Top-right tabs: [MAP], [INV], [PLAN], [DEBUG]. */
  if (logical_y >= l.tab_y && logical_y <= l.tab_y + l.tab_h) {
    if (logical_x >= l.tab_x[0] && logical_x <= l.tab_x[0] + l.tab_w) {
      return IR_HUD_HIT_BAR;
    }
    if (logical_x >= l.tab_x[1] && logical_x <= l.tab_x[1] + l.tab_w) {
      return IR_HUD_HIT_INV;
    }
    if (logical_x >= l.tab_x[2] && logical_x <= l.tab_x[2] + l.tab_w) {
      return IR_HUD_HIT_PLAN;
    }
    if (logical_x >= l.tab_x[3] && logical_x <= l.tab_x[3] + l.tab_w) {
      return IR_HUD_HIT_DEBUG;
    }
  }

  /* Inside the framed map viewport: fully interactive map area. */
  if (logical_x >= l.fx0 && logical_x <= l.fx1 &&
      logical_y >= l.fy0 && logical_y <= l.fy1) {
    return IR_HUD_HIT_NONE;
  }
  return IR_HUD_HIT_BAR;
}

bool render_hud_is_visible(const AppState* state) {
  return state != NULL && !state->debug_open;
}

static void draw_frame_ruler_ticks(const Re9HudLayout* l) {
  const float s = l->s;
  const float minor_step = 5.0f * s;
  const float major_step = 25.0f * s;
  const float minor_len = 3.0f * s;
  const float major_len = 6.0f * s;

  /* Top & bottom edge fine ruler ticks inside the map border. */
  const float span_x = l->fx1 - l->fx0 - 12.0f * s;
  const int count_x = (int)(span_x / minor_step);
  for (int i = 1; i < count_x; ++i) {
    const float x = l->fx0 + 6.0f * s + (float)i * minor_step;
    const bool is_major = (i % 5) == 0;
    const float len = is_major ? major_len : minor_len;
    const IrRgba col = is_major ? IR_COLOR_RE9_FRAME_LINE : IR_COLOR_RE9_FRAME_DIM;
    hud_line(x, l->fy0 + 1.0f, x, l->fy0 + 1.0f + len, 1.0f, col);
    hud_line(x, l->fy1 - 1.0f - len, x, l->fy1 - 1.0f, 1.0f, col);
  }

  /* Left edge vertical ticks inside the map border (matches sec_050.png). */
  const float span_y = l->fy1 - l->fy0 - 16.0f * s;
  const int count_y = (int)(span_y / major_step);
  for (int i = 1; i < count_y; ++i) {
    const float y = l->fy0 + 8.0f * s + (float)i * major_step;
    const bool is_long = (i % 2) == 0;
    const float len = is_long ? major_len : minor_len;
    hud_line(l->fx0 + 1.0f, y, l->fx0 + 1.0f + len, y, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  }
}

void render_hud_draw(const AppState* state, FONScontext* fons, int font_id) {
  if (state == NULL) {
    return;
  }
  const Re9HudLayout l = hud_compute_layout(&state->camera);
  const float s = l.s;

  /* In Debug Mode, draw only the subtle inner map frame so ImGui has full clarity. */
  if (!render_hud_is_visible(state)) {
    sgl_push_pipeline();
    sgl_load_pipeline(re9_assets_alpha_pipeline());
    sgl_disable_texture();
    sgl_begin_triangles();
    hud_rect_outline(l.fx0, l.fy0, l.fx1 - l.fx0, l.fy1 - l.fy0, 1.2f,
                     IR_COLOR_RE9_FRAME_LINE);
    sgl_end();
    sgl_pop_pipeline();
    return;
  }

  const bool plan_mode = state->mode == IR_MODE_PLAN;
  const bool blocked = plan_mode && plan_mode_route_blocked(state);

  /* Optional floating inventory action status toast inside bottom of frame.
     (Nearby item pickup prompts are rendered in-world above the item.) */
  char toast_buf[180];
  toast_buf[0] = '\0';
  if (!state->inventory_open && !plan_mode) {
    if (state->inventory.status_timer > 0.0f &&
        state->inventory.status_msg[0] != '\0') {
      snprintf(toast_buf, sizeof(toast_buf), "%s", state->inventory.status_msg);
    }
  }

  float toast_x = 0.0f;
  float toast_y = l.fy1 - 44.0f * s;
  float toast_w = 0.0f;
  const float toast_h = 30.0f * s;
  if (toast_buf[0] != '\0') {
    float tw = 220.0f * s;
    if (fons != NULL && font_id != FONS_INVALID) {
      fonsSetFont(fons, font_id);
      fonsSetSize(fons, 14.0f * s);
      tw = fonsTextBounds(fons, 0.0f, 0.0f, toast_buf, NULL, NULL);
    }
    toast_w = tw + 30.0f * s;
    toast_x = (l.fx0 + l.fx1 - toast_w) * 0.5f;
  }

  float plan_x = l.fx0;
  float plan_y = l.fy0 - 44.0f * s;
  float plan_w = l.fx1 - l.fx0;
  float plan_h = blocked ? 50.0f * s : 30.0f * s;
  if (plan_mode) {
    plan_y = l.fy0 - plan_h - 10.0f * s;
    if (plan_y < 6.0f) {
      plan_y = 6.0f;
    }
  }

  /* 1. Geometry pass with alpha blending. */
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Framed map border & outer left/right rail brackets (matches sec_050.png). */
  hud_rect_outline(l.fx0, l.fy0, l.fx1 - l.fx0, l.fy1 - l.fy0, 1.3f,
                   IR_COLOR_RE9_FRAME_LINE);
  /* Left rail outer line & corner extensions. */
  const float outer_lx = l.fx0 - l.rail_w;
  const float outer_rx = l.fx1 + l.rail_w;
  hud_line(outer_lx, l.fy0, outer_lx, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx, l.fy0, l.fx0, l.fy0, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx, l.fy1, l.fx0, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  /* Right rail outer line & corner extensions. */
  hud_line(outer_rx, l.fy0, outer_rx, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx1, l.fy0, outer_rx, l.fy0, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx1, l.fy1, outer_rx, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  /* Bottom-left vertical tick drops framing "Care Center". */
  hud_line(l.fx0, l.fy1, l.fx0, l.fy1 + 42.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx0 + 210.0f * s, l.fy1, l.fx0 + 210.0f * s, l.fy1 + 42.0f * s,
           1.0f, IR_COLOR_RE9_FRAME_DIM);

  /* Fine ruler tick marks inside the map viewport border. */
  draw_frame_ruler_ticks(&l);

  /* Top-left RE9 objective diamond (crisp white + subtle glow) & faded underline. */
  const float hdr_x = 64.0f * s;
  const float hdr_y = l.fy0 * 0.44f;
  hud_radial_glow(hdr_x, hdr_y, 26.0f * s, 22.0f * s, IR_COLOR_RE9_MENU_GLOW, 0.24f);
  hud_radial_glow(hdr_x + 130.0f * s, hdr_y, 140.0f * s, 26.0f * s,
                  IR_COLOR_RE9_MENU_GLOW, 0.10f);
  hud_diamond_outline(hdr_x, hdr_y, 11.0f * s, 1.4f * s, IR_COLOR_RE9_MENU_WHITE);
  hud_diamond_fill(hdr_x, hdr_y, 4.8f * s, IR_COLOR_RE9_MENU_WHITE);
  hud_faded_hline(hdr_x - 36.0f * s, hdr_x + 420.0f * s, hdr_y + 20.0f * s,
                  1.1f * s, 32.0f * s, 90.0f * s, IR_COLOR_RE9_MENU_DIM);

  /* Top-right tab boxes: crisp white + luminous glow on active tab (crop_topmenu.png). */
  for (int t = 0; t < 4; ++t) {
    const bool is_active =
        (t == 0 && !plan_mode && !state->inventory_open) ||
        (t == 1 && state->inventory_open) ||
        (t == 2 && plan_mode);
    const IrRgba border = is_active ? IR_COLOR_RE9_MENU_WHITE : IR_COLOR_RE9_MENU_DIM;
    const float thick = (is_active ? 1.3f : 0.9f) * s;
    if (is_active) {
      hud_radial_glow(l.tab_x[t] + l.tab_w * 0.5f, l.tab_y + l.tab_h * 0.5f,
                      l.tab_w * 0.68f, l.tab_h * 0.82f,
                      IR_COLOR_RE9_MENU_GLOW, 0.26f);
      hud_quad(l.tab_x[t], l.tab_y, l.tab_w, l.tab_h, IR_COLOR_RE9_TAB_ACTIVE);
      /* 4 tiny crisp white corner pips matching RE9's active MAP box */
      const float pip = 2.0f * s;
      hud_quad(l.tab_x[t] - pip * 0.5f, l.tab_y - pip * 0.5f, pip, pip,
               IR_COLOR_RE9_MENU_WHITE);
      hud_quad(l.tab_x[t] + l.tab_w - pip * 0.5f, l.tab_y - pip * 0.5f, pip, pip,
               IR_COLOR_RE9_MENU_WHITE);
      hud_quad(l.tab_x[t] - pip * 0.5f, l.tab_y + l.tab_h - pip * 0.5f, pip, pip,
               IR_COLOR_RE9_MENU_WHITE);
      hud_quad(l.tab_x[t] + l.tab_w - pip * 0.5f, l.tab_y + l.tab_h - pip * 0.5f,
               pip, pip, IR_COLOR_RE9_MENU_WHITE);
    }
    hud_rect_outline(l.tab_x[t], l.tab_y, l.tab_w, l.tab_h, thick, border);
  }
  /* Small crisp white compass reticle icon on the active MAP tab. */
  const float compass_cx = l.tab_x[0] + 17.0f * s;
  const float compass_cy = l.tab_y + l.tab_h * 0.5f;
  const IrRgba compass_col =
      (!plan_mode && !state->inventory_open) ? IR_COLOR_RE9_MENU_WHITE
                                             : IR_COLOR_RE9_MENU_DIM;
  hud_ring(compass_cx, compass_cy, 6.5f * s, 1.25f * s, compass_col);
  hud_line(compass_cx - 9.5f * s, compass_cy, compass_cx + 9.5f * s, compass_cy,
           1.1f * s, compass_col);
  hud_line(compass_cx, compass_cy - 9.5f * s, compass_cx, compass_cy + 9.5f * s,
           1.1f * s, compass_col);

  /* Left floor rail: ▲, 4 diamonds (3F, 2F, 1F, B), ▼. */
  hud_line(outer_lx + 6.0f * s, l.up_y - 16.0f * s,
           l.fx0 - 6.0f * s, l.up_y - 16.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.up_y + 14.0f * s,
           l.fx0 - 6.0f * s, l.up_y + 14.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.down_y - 14.0f * s,
           l.fx0 - 6.0f * s, l.down_y - 14.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.down_y + 16.0f * s,
           l.fx0 - 6.0f * s, l.down_y + 16.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);

  /* Left floor rail: ▲, 4 diamonds (3F, 2F, 1F, B), ▼ (wraps around).
     Clicking/stepping up or down kicks the corresponding arrow outward ~7.5px
     with a crisp highlight and springs back smoothly over 0.24s (floor_anim_a/b). */
  float up_kick = 0.0f;
  float dn_kick = 0.0f;
  bool up_anim = false;
  bool dn_anim = false;
  if (state->floor_arrow_anim_t > 0.0f && state->floor_arrow_anim_dir != 0) {
    const float u = 1.0f - ir_clampf(state->floor_arrow_anim_t / 0.24f, 0.0f, 1.0f);
    const float bounce = sinf(IR_PI * powf(u, 0.55f)) * 7.5f * s;
    if (state->floor_arrow_anim_dir > 0) {
      up_kick = bounce;
      up_anim = true;
    } else {
      dn_kick = bounce;
      dn_anim = true;
    }
  }
  const IrRgba up_col = up_anim ? IR_COLOR_RE9_MENU_WHITE : IR_COLOR_RE9_GOLD;
  const IrRgba dn_col = dn_anim ? IR_COLOR_RE9_MENU_WHITE : IR_COLOR_RE9_GOLD;
  const float up_y = l.up_y - up_kick;
  const float dn_y = l.down_y + dn_kick;
  hud_triangle_fill(l.rail_lx, up_y - 5.0f * s,
                    l.rail_lx - 5.5f * s, up_y + 4.0f * s,
                    l.rail_lx + 5.5f * s, up_y + 4.0f * s, up_col);
  hud_triangle_fill(l.rail_lx, dn_y + 5.0f * s,
                    l.rail_lx - 5.5f * s, dn_y - 4.0f * s,
                    l.rail_lx + 5.5f * s, dn_y - 4.0f * s, dn_col);

  for (int f = 0; f < 4; ++f) {
    const float dy = l.diamond_y[f];
    const bool active = state->map_loaded && (uint32_t)f == state->active_floor;
    const bool has_player = state->map_loaded &&
                            (uint32_t)f == (uint32_t)state->player.floor_id;
    if (active) {
      hud_diamond_fill(l.rail_lx, dy, l.diamond_r, IR_COLOR_RE9_GOLD);
      hud_diamond_outline(l.rail_lx, dy, l.diamond_r + 3.0f * s, 1.0f,
                          IR_COLOR_RE9_GOLD_MUTED);
    } else {
      hud_diamond_outline(l.rail_lx, dy, l.diamond_r, 1.2f,
                          IR_COLOR_RE9_FRAME_LINE);
      if (has_player) {
        hud_diamond_fill(l.rail_lx, dy, l.diamond_r * 0.48f, IR_COLOR_RE9_GOLD);
      }
    }
    if (plan_mode && plan_mode_floor_waypoint_count(state, (uint8_t)f) > 0) {
      hud_disc(l.rail_lx + 14.0f * s, dy, 3.0f * s, DRACULA_CYAN);
    }
  }

  /* Right zoom rail: [+], vertical track + live zoom indicator bar, [-]. */
  hud_line(l.fx1 + 6.0f * s, l.zoom_in_y - 44.0f * s,
           outer_rx - 6.0f * s, l.zoom_in_y - 44.0f * s, 1.0f,
           IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx1 + 6.0f * s, l.zoom_out_y + 44.0f * s,
           outer_rx - 6.0f * s, l.zoom_out_y + 44.0f * s, 1.0f,
           IR_COLOR_RE9_FRAME_DIM);

  /* [+] box */
  hud_rect_outline(l.rail_rx - l.zoom_btn_r, l.zoom_in_y - l.zoom_btn_r,
                   l.zoom_btn_r * 2.0f, l.zoom_btn_r * 2.0f, 1.1f,
                   IR_COLOR_RE9_FRAME_LINE);
  hud_line(l.rail_rx - 5.0f * s, l.zoom_in_y, l.rail_rx + 5.0f * s, l.zoom_in_y,
           1.3f, IR_COLOR_RE9_GOLD_MUTED);
  hud_line(l.rail_rx, l.zoom_in_y - 5.0f * s, l.rail_rx, l.zoom_in_y + 5.0f * s,
           1.3f, IR_COLOR_RE9_GOLD_MUTED);

  /* [-] box */
  hud_rect_outline(l.rail_rx - l.zoom_btn_r, l.zoom_out_y - l.zoom_btn_r,
                   l.zoom_btn_r * 2.0f, l.zoom_btn_r * 2.0f, 1.1f,
                   IR_COLOR_RE9_FRAME_LINE);
  hud_line(l.rail_rx - 5.0f * s, l.zoom_out_y, l.rail_rx + 5.0f * s, l.zoom_out_y,
           1.3f, IR_COLOR_RE9_GOLD_MUTED);

  /* Vertical zoom track + end caps + live linear indicator bar (matches RE9 video). */
  hud_line(l.rail_rx, l.track_y0, l.rail_rx, l.track_y1, 1.1f,
           IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.rail_rx - 7.0f * s, l.track_y0, l.rail_rx + 7.0f * s, l.track_y0,
           1.1f, IR_COLOR_RE9_FRAME_LINE);
  hud_line(l.rail_rx - 7.0f * s, l.track_y1, l.rail_rx + 7.0f * s, l.track_y1,
           1.1f, IR_COLOR_RE9_FRAME_LINE);
  const float zf = ir_clampf(state->camera.zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  const float z_norm = ir_clampf((zf - IR_MIN_ZOOM) / (IR_MAX_ZOOM - IR_MIN_ZOOM),
                                 0.0f, 1.0f);
  const float ind_y = l.track_y1 - z_norm * (l.track_y1 - l.track_y0);
  hud_line(l.rail_rx - 10.5f * s, ind_y, l.rail_rx + 10.5f * s, ind_y,
           2.4f * s, IR_COLOR_RE9_GOLD);

  /* Inside-frame bottom-right transparent "AREA MAP" badge (map visible through it). */
  const float badge_w = 78.0f * s;
  const float badge_h = 20.0f * s;
  const float badge_x = l.fx1 - badge_w - 18.0f * s;
  const float badge_y = l.fy1 - badge_h - 14.0f * s;
  hud_rect_outline(badge_x, badge_y, badge_w, badge_h, 1.0f,
                   IR_COLOR_RE9_FRAME_LINE);

  /* Inside-frame top-right subtle BATTERY / MEMORY / DISC diagnostic bars. */
  const float diag_x = l.fx1 - 140.0f * s;
  const float diag_y = l.fy0 + 22.0f * s;
  for (int b = 0; b < 3; ++b) {
    const float by = diag_y + (float)b * 13.0f * s;
    const float bx0 = diag_x + 56.0f * s;
    const float bx1 = l.fx1 - 18.0f * s;
    const float fill = b == 0 ? 0.78f : (b == 1 ? 0.56f : 0.64f);
    hud_line(bx0, by, bx1, by, 1.0f, IR_COLOR_RE9_FRAME_DIM);
    hud_line(bx0, by, bx0 + (bx1 - bx0) * fill, by, 1.8f,
             IR_COLOR_RE9_FRAME_LINE);
  }

  /* Optional Plan Mode banner above the map frame. */
  if (plan_mode) {
    hud_quad(plan_x, plan_y, plan_w, plan_h, IR_COLOR_RE9_TOOLTIP_BG);
    hud_rect_outline(plan_x, plan_y, plan_w, plan_h, 1.3f,
                     blocked ? IR_COLOR_RED : IR_COLOR_RE9_GOLD);
    if (blocked) {
      hud_line(plan_x + 12.0f * s, plan_y + 26.0f * s,
               plan_x + plan_w - 12.0f * s, plan_y + 26.0f * s, 1.0f,
               IR_COLOR_RE9_FRAME_DIM);
    }
  }

  /* Optional inventory action status toast pill inside bottom of map frame. */
  if (toast_buf[0] != '\0') {
    hud_quad(toast_x, toast_y, toast_w, toast_h, IR_COLOR_RE9_TOOLTIP_BG);
    hud_rect_outline(toast_x, toast_y, toast_w, toast_h, 1.3f,
                     IR_COLOR_RE9_DOOR_OPEN);
  }

  sgl_end();
  sgl_pop_pipeline();

  /* 2. Text pass. */
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  fonsSetFont(fons, font_id);

  /* Top-left header text: "Care Center • <Floor>" + Walk/Run stance. */
  static const char* const kFloorFull[4] = {
    "Basement (B)", "1st Floor (1F)", "2nd Floor (2F)", "3rd Floor (3F)"
  };
  const char* floor_full =
      state->active_floor < 4u ? kFloorFull[state->active_floor] : "1F";
  if (state->map_loaded && state->active_floor < state->map.floor_count &&
      state->active_floor >= 4u) {
    floor_full = state->map.floors[state->active_floor].short_name;
  }
  char hdr_buf[96];
  snprintf(hdr_buf, sizeof(hdr_buf), "Care Center  \xE2\x80\xA2  %s", floor_full);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 22.0f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_MENU_WHITE.r,
                                IR_COLOR_RE9_MENU_WHITE.g,
                                IR_COLOR_RE9_MENU_WHITE.b,
                                IR_COLOR_RE9_MENU_WHITE.a));
  fonsDrawText(fons, hdr_x + 22.0f * s, hdr_y, hdr_buf, NULL);

  /* Top-right tab labels (crisp white active + dim white inactive, matching video). */
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 13.5f * s);
  char inv_tab[24];
  snprintf(inv_tab, sizeof(inv_tab), "INV %u/%u",
           (unsigned)inventory_used_slots(&state->inventory),
           (unsigned)state->inventory.capacity);
  const char* tab_labels[4] = { "MAP", inv_tab, "PLAN", "DEBUG" };
  for (int t = 0; t < 4; ++t) {
    const bool is_active =
        (t == 0 && !plan_mode && !state->inventory_open) ||
        (t == 1 && state->inventory_open) ||
        (t == 2 && plan_mode);
    const IrRgba tc = is_active ? IR_COLOR_RE9_MENU_WHITE : IR_COLOR_RE9_MENU_DIM;
    fonsSetColor(fons, sfons_rgba(tc.r, tc.g, tc.b, tc.a));
    const float tx = l.tab_x[t] + l.tab_w * 0.5f + (t == 0 ? 10.0f * s : 0.0f);
    fonsDrawText(fons, tx, l.tab_y + l.tab_h * 0.5f, tab_labels[t], NULL);
  }

  /* Subtle top-right FPS readout. */
  char fps_buf[24];
  snprintf(fps_buf, sizeof(fps_buf), "%.0f FPS",
           state->fps > 0.0 ? state->fps : 60.0);
  fonsSetAlign(fons, FONS_ALIGN_RIGHT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 11.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_FRAME_LINE.r, IR_COLOR_RE9_FRAME_LINE.g,
                                IR_COLOR_RE9_FRAME_LINE.b, 165));
  fonsDrawText(fons, l.vw - 24.0f * s, l.tab_y + l.tab_h * 0.5f, fps_buf, NULL);

  /* Right rail "In" and "Out" labels. */
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 14.0f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_GOLD_MUTED.r,
                                IR_COLOR_RE9_GOLD_MUTED.g,
                                IR_COLOR_RE9_GOLD_MUTED.b,
                                IR_COLOR_RE9_GOLD_MUTED.a));
  fonsDrawText(fons, l.rail_rx, l.zoom_in_y - 26.0f * s, "In", NULL);
  fonsDrawText(fons, l.rail_rx, l.zoom_out_y + 26.0f * s, "Out", NULL);

  /* Inside-frame "AREA MAP" & diagnostic mini-labels. */
  fonsSetSize(fons, 10.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_TEXT.r, IR_COLOR_RE9_TEXT.g,
                                IR_COLOR_RE9_TEXT.b, 215));
  fonsDrawText(fons, badge_x + badge_w * 0.5f, badge_y + badge_h * 0.5f,
               "AREA MAP", NULL);

  static const char* const kDiagLabels[3] = { "BATTERY", "MEMORY", "DISC" };
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 8.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_FRAME_LINE.r,
                                IR_COLOR_RE9_FRAME_LINE.g,
                                IR_COLOR_RE9_FRAME_LINE.b, 185));
  for (int b = 0; b < 3; ++b) {
    fonsDrawText(fons, diag_x, diag_y + (float)b * 13.0f * s,
                 kDiagLabels[b], NULL);
  }

  /* Bottom-left "Care Center" area title under map frame (matches sec_050.png). */
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 21.0f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_GOLD.r, IR_COLOR_RE9_GOLD.g,
                                IR_COLOR_RE9_GOLD.b, IR_COLOR_RE9_GOLD.a));
  fonsDrawText(fons, l.fx0 + 28.0f * s, l.fy1 + 26.0f * s, "Care Center", NULL);

  /* Bottom-center keybind legend matching sec_050.png. */
  static const char kLegend[] =
      "[R] Current Location     [WASD] Move     [Shift] Run     "
      "[Scroll / +-] Zoom Out/In     [Up/Down] Change Floor     [I] Inventory";
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 14.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_TEXT.r, IR_COLOR_RE9_TEXT.g,
                                IR_COLOR_RE9_TEXT.b, 225));
  fonsDrawText(fons, l.vw * 0.5f, l.vh - 30.0f * s, kLegend, NULL);

  /* Optional Plan Mode text. */
  if (plan_mode) {
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    fonsSetSize(fons, 13.5f * s);
    fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_GOLD.r, IR_COLOR_RE9_GOLD.g,
                                  IR_COLOR_RE9_GOLD.b, 255));
    fonsDrawText(fons, plan_x + plan_w * 0.5f, plan_y + 15.0f * s,
                 kPlanBannerText, NULL);
    if (blocked) {
      fonsSetSize(fons, 12.5f * s);
      fonsSetColor(fons, sfons_rgba(IR_COLOR_RED.r, IR_COLOR_RED.g,
                                    IR_COLOR_RED.b, 255));
      fonsDrawText(fons, plan_x + plan_w * 0.5f, plan_y + 38.0f * s,
                   kPlanBlockedText, NULL);
    }
  }

  /* Optional inventory action status toast text. */
  if (toast_buf[0] != '\0') {
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    fonsSetSize(fons, 14.0f * s);
    fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_TEXT.r, IR_COLOR_RE9_TEXT.g,
                                  IR_COLOR_RE9_TEXT.b, 255));
    fonsDrawText(fons, toast_x + toast_w * 0.5f, toast_y + toast_h * 0.5f,
                 toast_buf, NULL);
  }
}
