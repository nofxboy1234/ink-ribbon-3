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
  float diamond_y[3]; /* Y for floor_id 0=1F, 1=2F, 2=3F */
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
  /* Top-to-bottom: 3F (id=2), 2F (id=1), 1F (id=0). Basement removed. */
  l.diamond_y[2] = l.mid_y - 1.0f * step;
  l.diamond_y[1] = l.mid_y;
  l.diamond_y[0] = l.mid_y + 1.0f * step;
  l.diamond_r = 7.0f * l.s;
  l.up_y = l.mid_y - 2.65f * step;
  l.down_y = l.mid_y + 2.65f * step;

  l.zoom_btn_r = 10.0f * l.s;
  l.zoom_in_y = l.fy0 + 240.0f * l.s;
  l.zoom_out_y = l.fy1 - 240.0f * l.s;
  if (l.zoom_out_y < l.zoom_in_y + 90.0f * l.s) {
    l.zoom_in_y = l.fy0 + (l.fy1 - l.fy0) * 0.22f;
    l.zoom_out_y = l.fy1 - (l.fy1 - l.fy0) * 0.22f;
  }
  l.track_y0 = l.zoom_in_y + 24.0f * l.s;
  l.track_y1 = l.zoom_out_y - 24.0f * l.s;

  l.tab_w = 78.0f * l.s;
  l.tab_h = 40.0f * l.s;
  l.tab_y = l.fy0 + 22.0f * l.s;
  const float tab_gap = 10.0f * l.s;
  const float total_tabs_w = 4.0f * l.tab_w + 3.0f * tab_gap;
  const float tabs_x0 = l.fx1 - total_tabs_w - 86.0f * l.s;
  for (int i = 0; i < 4; ++i) {
    l.tab_x[i] = tabs_x0 + (float)i * (l.tab_w + tab_gap);
  }
  return l;
}

static void hud_color(IrRgba c) {
  sgl_c4f((float)c.r / 255.0f, (float)c.g / 255.0f,
          (float)c.b / 255.0f, (float)c.a / 255.0f);
}

static IrRgba hud_rgba_scale(IrRgba c, float alpha_mul) {
  float a = (float)c.a * alpha_mul;
  if (a < 0.0f) {
    a = 0.0f;
  } else if (a > 255.0f) {
    a = 255.0f;
  }
  c.a = (uint8_t)(a + 0.5f);
  return c;
}

static IrRgba hud_rgba_with_alpha(IrRgba c, float alpha01) {
  float a = alpha01 * 255.0f;
  if (a < 0.0f) {
    a = 0.0f;
  } else if (a > 255.0f) {
    a = 255.0f;
  }
  c.a = (uint8_t)(a + 0.5f);
  return c;
}

static void fons_set_rgba_scaled(FONScontext* fons, IrRgba c,
                                  float alpha_mul) {
  const IrRgba scaled = hud_rgba_scale(c, alpha_mul);
  fonsSetColor(fons, sfons_rgba(scaled.r, scaled.g, scaled.b, scaled.a));
}

static void hud_textured_quad(sg_view view, float x, float y, float w, float h,
                              float u0, float v0, float u1, float v1,
                              IrRgba tint) {
  if (w <= 0.0f || h <= 0.0f || tint.a == 0u) {
    return;
  }
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_enable_texture();
  sgl_texture(view, re9_assets_sampler());
  sgl_begin_triangles();
  hud_color(tint);
  sgl_v2f_t2f(x, y, u0, v0);
  sgl_v2f_t2f(x + w, y, u1, v0);
  sgl_v2f_t2f(x + w, y + h, u1, v1);
  sgl_v2f_t2f(x, y, u0, v0);
  sgl_v2f_t2f(x + w, y + h, u1, v1);
  sgl_v2f_t2f(x, y + h, u0, v1);
  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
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
  const IrRgba dc_lo = state->custom_map_mode ? IR_COLOR_CUSTOM_GRID_DOT
                                              : IR_COLOR_RE9_GRID_DOT;
  const IrRgba dc_hi = state->custom_map_mode ? IR_COLOR_CUSTOM_GRID_DOT_HI
                                              : IR_COLOR_RE9_GRID_DOT_HI;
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
    for (int f = 0; f < 3; ++f) {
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
  float toast_y = l.fy1 - 80.0f * s;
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

  float plan_w = ir_minf((l.fx1 - l.fx0) - 320.0f * s, 920.0f * s);
  if (plan_w < 260.0f * s) {
    plan_w = l.fx1 - l.fx0;
  }
  float plan_x = (l.fx0 + l.fx1 - plan_w) * 0.5f;
  float plan_y = l.tab_y + l.tab_h + 14.0f * s;
  float plan_h = blocked ? 50.0f * s : 30.0f * s;

  /* 1. Geometry pass with alpha blending. */
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  /* Framed map border & outer left/right rail brackets (matches sec_050.png). */
  hud_rect_outline(l.fx0, l.fy0, l.fx1 - l.fx0, l.fy1 - l.fy0, 1.3f,
                   IR_COLOR_RE9_FRAME_LINE);
  /* Left rail outer line (flush against screen left) & corner extensions. */
  const float outer_lx = l.fx0 - l.rail_w;
  const float outer_rx = l.fx1 + l.rail_w;
  hud_line(outer_lx + 0.5f, l.fy0, outer_lx + 0.5f, l.fy1, 1.0f,
           IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx, l.fy0, l.fx0, l.fy0, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx, l.fy1, l.fx0, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  /* Right rail outer line (flush against screen right) & corner extensions. */
  hud_line(outer_rx - 0.5f, l.fy0, outer_rx - 0.5f, l.fy1, 1.0f,
           IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx1, l.fy0, outer_rx, l.fy0, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(l.fx1, l.fy1, outer_rx, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  /* Bottom-left vertical tick brackets framing "Care Center" over map area. */
  hud_line(l.fx0 + 210.0f * s, l.fy1 - 44.0f * s,
           l.fx0 + 210.0f * s, l.fy1, 1.0f, IR_COLOR_RE9_FRAME_DIM);

  /* Fine ruler tick marks inside the map viewport border. */
  draw_frame_ruler_ticks(&l);

  /* Top-left RE9 objective diamond (crisp white + subtle glow) & faded underline,
     drawn over the expanded map area cleanly to the right of the floor rail. */
  const float hdr_x = l.fx0 + 38.0f * s;
  const float hdr_y = l.tab_y + l.tab_h * 0.5f;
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

  /* Left floor rail: ▲, 3 diamonds (3F, 2F, 1F), ▼. */
  hud_line(outer_lx + 6.0f * s, l.up_y - 16.0f * s,
           l.fx0 - 6.0f * s, l.up_y - 16.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.up_y + 14.0f * s,
           l.fx0 - 6.0f * s, l.up_y + 14.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.down_y - 14.0f * s,
           l.fx0 - 6.0f * s, l.down_y - 14.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);
  hud_line(outer_lx + 6.0f * s, l.down_y + 16.0f * s,
           l.fx0 - 6.0f * s, l.down_y + 16.0f * s, 1.0f, IR_COLOR_RE9_FRAME_DIM);

  /* Left floor rail: ▲, 3 diamonds (3F, 2F, 1F), ▼ (wraps around).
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

  for (uint32_t f = 0u; f < state->map.floor_count && f < 3u; ++f) {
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
  const float badge_y = l.fy1 - badge_h - 18.0f * s;
  hud_rect_outline(badge_x, badge_y, badge_w, badge_h, 1.0f,
                   IR_COLOR_RE9_FRAME_LINE);

  /* Inside-frame top-right subtle BATTERY / MEMORY / DISC diagnostic bars,
     tucked cleanly below the top-right tab bar over the map area. */
  const float diag_x = l.fx1 - 140.0f * s;
  const float diag_y = l.tab_y + l.tab_h + 20.0f * s;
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
  static const char* const kFloorFull[3] = {
    "1st Floor (1F)", "2nd Floor (2F)", "3rd Floor (3F)"
  };
  const char* floor_full =
      state->active_floor < 3u ? kFloorFull[state->active_floor] : "1F";
  if (state->map_loaded && state->active_floor < state->map.floor_count &&
      state->active_floor >= 3u) {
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

  /* Subtle top-right FPS readout inside the map area left of the zoom rail. */
  char fps_buf[24];
  snprintf(fps_buf, sizeof(fps_buf), "%.0f FPS",
           state->fps > 0.0 ? state->fps : 60.0);
  fonsSetAlign(fons, FONS_ALIGN_RIGHT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 11.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_FRAME_LINE.r, IR_COLOR_RE9_FRAME_LINE.g,
                                IR_COLOR_RE9_FRAME_LINE.b, 165));
  fonsDrawText(fons, l.fx1 - 18.0f * s, l.tab_y + l.tab_h * 0.5f, fps_buf, NULL);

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

  /* Bottom-left "Care Center" area title drawn over bottom-left of map area. */
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 21.0f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_GOLD.r, IR_COLOR_RE9_GOLD.g,
                                IR_COLOR_RE9_GOLD.b, IR_COLOR_RE9_GOLD.a));
  fonsDrawText(fons, l.fx0 + 26.0f * s, l.fy1 - 28.0f * s, "Care Center", NULL);

  /* Bottom-center keybind legend drawn over bottom of map area. */
  static const char kLegend[] =
      "[MMB] Current Location     [WASD] Move     [Shift] Run     "
      "[R] Reload     [Arrows] Quick Switch     [1-3] Floor     [I] Inventory";
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
  fonsSetSize(fons, 14.5f * s);
  fonsSetColor(fons, sfons_rgba(IR_COLOR_RE9_TEXT.r, IR_COLOR_RE9_TEXT.g,
                                IR_COLOR_RE9_TEXT.b, 225));
  fonsDrawText(fons, l.vw * 0.5f, l.fy1 - 28.0f * s, kLegend, NULL);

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

static void hud_textured_quad_rot(sg_view view, float cx, float cy,
                                  float w, float h, float angle_rad,
                                  float u0, float v0, float u1, float v1,
                                  IrRgba tint) {
  if (w <= 0.0f || h <= 0.0f || tint.a == 0u) {
    return;
  }
  const float hw = w * 0.5f;
  const float hh = h * 0.5f;
  const float ca = cosf(angle_rad);
  const float sa = sinf(angle_rad);
  const float x0 = cx + (-hw) * ca - (-hh) * sa;
  const float y0 = cy + (-hw) * sa + (-hh) * ca;
  const float x1 = cx + (hw) * ca - (-hh) * sa;
  const float y1 = cy + (hw) * sa + (-hh) * ca;
  const float x2 = cx + (hw) * ca - (hh) * sa;
  const float y2 = cy + (hw) * sa + (hh) * ca;
  const float x3 = cx + (-hw) * ca - (hh) * sa;
  const float y3 = cy + (-hw) * sa + (hh) * ca;

  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_enable_texture();
  sgl_texture(view, re9_assets_sampler());
  sgl_begin_triangles();
  hud_color(tint);
  sgl_v2f_t2f(x0, y0, u0, v0);
  sgl_v2f_t2f(x1, y1, u1, v0);
  sgl_v2f_t2f(x2, y2, u1, v1);
  sgl_v2f_t2f(x0, y0, u0, v0);
  sgl_v2f_t2f(x2, y2, u1, v1);
  sgl_v2f_t2f(x3, y3, u0, v1);
  sgl_end();
  sgl_disable_texture();
  sgl_pop_pipeline();
}

static IrRgba hud_loaded_ammo_color(uint16_t loaded, uint16_t mag_cap) {
  if (loaded == 0u) {
    return IR_COLOR_HUD_AMMO_EMPTY;
  }
  if (mag_cap > 0u && loaded >= mag_cap) {
    return IR_COLOR_HUD_AMMO_FULL;
  }
  return IR_COLOR_HUD_AMMO_OK;
}

static void hud_draw_ammo_text_pieces(FONScontext* fons, int font_id, float s,
                                      float slash_x, float y,
                                      const char* loaded, const char* reserve,
                                      IrRgba loaded_col, IrRgba slash_col,
                                      IrRgba reserve_col, float alpha_mul) {
  fonsSetFont(fons, font_id);
  fonsSetSize(fons, 36.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_RIGHT | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, loaded_col, alpha_mul);
  fonsDrawText(fons, slash_x - 4.5f * s, y, loaded, NULL);

  fonsSetSize(fons, 24.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, slash_col, alpha_mul);
  fonsDrawText(fons, slash_x, y, "/", NULL);

  fonsSetSize(fons, 22.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, reserve_col, alpha_mul);
  fonsDrawText(fons, slash_x + 5.5f * s, y, reserve, NULL);
}

void render_hud_draw_weapon_ammo(const AppState* state, FONScontext* fons,
                                 int ammo_font_id) {
  if (state == NULL || !render_hud_is_visible(state) ||
      state->inventory_open || state->show_quit_modal) {
    return;
  }
  const IrWeaponHudState* hud = &state->weapon_hud;
  const float primary_alpha = ir_clampf(hud->primary_alpha, 0.0f, 1.0f);
  const float sub_alpha = ir_clampf(hud->sub_alpha, 0.0f, 1.0f);
  if (primary_alpha <= 0.0f && sub_alpha <= 0.0f) {
    return;
  }

  const Re9HudLayout l = hud_compute_layout(&state->camera);
  const float s = l.s;
  /* Draw over the bottom-right of the expanded map area, cleanly clear of the
     right zoom rail (fx1) and bottom-right AREA MAP badge. */
  float base_x = l.fx1 - 190.0f * s;
  if (base_x < l.fx0 + 16.0f * s) {
    base_x = l.fx0 + 16.0f * s;
  }
  const float base_y = l.fy1 - 224.0f * s;

  /* 1. Sub-weapon knife silhouette + subtle dark drop shadow. */
  if (re9_assets_has_hud_knife() && sub_alpha > 0.001f) {
    const float knife_h = 35.0f * s;
    const float knife_w = knife_h * (88.0f / 93.0f);
    const float knife_x = base_x + 30.0f * s - knife_w * 0.5f;
    const float knife_y = base_y + 21.0f * s - knife_h * 0.5f;
    const float shadow_off = 1.5f * s;
    const IrRgba knife_shadow =
        hud_rgba_with_alpha(IR_COLOR_HUD_AMMO_SHADOW, 0.45f * sub_alpha);
    const IrRgba knife_tint =
        hud_rgba_scale(IR_COLOR_HUD_KNIFE_TINT, sub_alpha);
    const sg_view view = re9_assets_hud_knife_view();
    hud_textured_quad(view, knife_x + shadow_off, knife_y + shadow_off,
                      knife_w, knife_h, 0.0f, 0.0f, 1.0f, 1.0f,
                      knife_shadow);
    hud_textured_quad(view, knife_x, knife_y, knife_w, knife_h,
                      0.0f, 0.0f, 1.0f, 1.0f, knife_tint);
  }

  /* 2. Sub-weapon durability bar: dark border, sage left half, slate right half. */
  if (sub_alpha > 0.001f) {
    const float bar_x = base_x;
    const float bar_y = base_y + 42.0f * s;
    const float bar_w = 62.0f * s;
    const float bar_h = 7.0f * s;
    sgl_push_pipeline();
    sgl_load_pipeline(re9_assets_alpha_pipeline());
    sgl_disable_texture();
    sgl_begin_triangles();
    hud_quad(bar_x, bar_y, bar_w, bar_h,
             hud_rgba_scale(IR_COLOR_HUD_DURAB_BG, sub_alpha));
    hud_quad(bar_x, bar_y, bar_w * 0.5f, bar_h,
             hud_rgba_scale(IR_COLOR_HUD_DURAB_FILL, sub_alpha));
    hud_rect_outline(bar_x, bar_y, bar_w, bar_h, 1.0f * s,
                     hud_rgba_scale(IR_COLOR_HUD_DURAB_BORDER, sub_alpha));
    sgl_end();
    sgl_pop_pipeline();
  }

  /* 3. Tapered diagonal separator line. */
  if (re9_assets_has_hud_divider() && sub_alpha > 0.001f) {
    const IrRgba divider_tint =
        hud_rgba_scale(IR_COLOR_HUD_DIVIDER_TINT, sub_alpha);
    hud_textured_quad(re9_assets_hud_divider_view(),
                      base_x + 36.0f * s, base_y + 26.0f * s,
                      100.0f * s, 62.5f * s,
                      0.0f, 0.0f, 1.0f, 1.0f, divider_tint);
  }

  /* 4. Primary equipped weapon silhouette, fitted inside 96x42 * s. */
  const IrInvSlot* equipped = inventory_get_equipped_weapon(&state->inventory);
  if (equipped != NULL && re9_assets_has_weapons_atlas() &&
      primary_alpha > 0.001f) {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    float aspect = 1.0f;
    if (inventory_get_weapon_hud_uv(equipped->def_id, &u0, &v0, &u1, &v1,
                                    &aspect) && aspect > 0.0f) {
      float w = 96.0f * s;
      float h = w / aspect;
      if (h > 42.0f * s) {
        h = 42.0f * s;
        w = h * aspect;
      }
      const float cx = base_x + 114.0f * s;
      const float cy = base_y + 92.0f * s;
      const float weapon_x = cx - w * 0.5f;
      const float weapon_y = cy - h * 0.5f;
      const float shadow_off = 1.5f * s;
      const IrRgba weapon_shadow =
          hud_rgba_with_alpha(IR_COLOR_HUD_AMMO_SHADOW,
                              0.55f * primary_alpha);
      const IrRgba weapon_tint =
          hud_rgba_scale(IR_COLOR_HUD_WEAPON_TINT, primary_alpha);
      const sg_view atlas_view = re9_assets_weapons_atlas_view();
      hud_textured_quad(atlas_view, weapon_x + shadow_off,
                        weapon_y + shadow_off, w, h,
                        u0, v0, u1, v1, weapon_shadow);
      hud_textured_quad(atlas_view, weapon_x, weapon_y, w, h,
                        u0, v0, u1, v1, weapon_tint);
    }
  }

  if (fons == NULL || ammo_font_id == FONS_INVALID) {
    return;
  }

  /* 5a. Crisp white infinity symbol over the durability bar with tight halo. */
  if (sub_alpha > 0.001f) {
    static const char kInfinity[] = "\xE2\x88\x9E";
    const float inf_x = base_x + 31.0f * s;
    const float inf_y = base_y + 45.2f * s;
    const float halo_r = 1.4f * s;
    fonsSetFont(fons, ammo_font_id);
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    fonsSetSize(fons, 34.0f * s);
    fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_SHADOW, sub_alpha);
    for (int i = 0; i < 8; ++i) {
      const float angle = (float)i * (2.0f * IR_PI / 8.0f);
      fonsDrawText(fons, inf_x + cosf(angle) * halo_r,
                   inf_y + sinf(angle) * halo_r, kInfinity, NULL);
    }
    fons_set_rgba_scaled(fons, IR_COLOR_HUD_INFINITY, sub_alpha);
    fonsDrawText(fons, inf_x, inf_y, kInfinity, NULL);
  }

  /* 5b. Ammo counter <loaded> / <reserve> (or stack qty) with drop shadow. */
  if (primary_alpha > 0.001f) {
    const IrItemDef* eq_def =
        equipped != NULL ? items_get_def(equipped->def_id) : NULL;
    const uint16_t mag_cap = eq_def != NULL ? eq_def->mag_capacity : 0u;
    const float cx = base_x + 114.0f * s;
    const float ammo_y = base_y + 146.0f * s;

    /* Subtle rotating RE9 reload arrows icon while reloading. */
    if (state->aim.reloading && re9_assets_has_hud_atlas()) {
      const float icon_sz = 24.0f * s;
      const float spin = (float)state->sim_time * 4.5f;
      hud_textured_quad_rot(
          re9_assets_hud_atlas_view(),
          cx - 56.0f * s, ammo_y - 12.0f * s,
          icon_sz, icon_sz, spin,
          0.50f, 0.3125f, 0.5625f, 0.375f,
          hud_rgba_scale(IR_COLOR_HUD_RELOAD_ICON, primary_alpha));
    }

    static const float kShadowPasses[5][3] = {
      { 1.5f, 1.5f, 1.00f },
      { 1.3f, 0.0f, 0.35f },
      { -1.3f, 0.0f, 0.35f },
      { 0.0f, 1.3f, 0.35f },
      { 0.0f, -1.3f, 0.35f },
    };

    if (equipped == NULL || mag_cap > 0u) {
      const uint16_t loaded =
          equipped != NULL ? equipped->loaded_ammo : (uint16_t)0u;
      const uint32_t reserve =
          equipped != NULL
              ? inventory_count_reserve_ammo(&state->inventory,
                                             equipped->def_id)
              : 0u;
      char loaded_buf[16];
      char reserve_buf[16];
      snprintf(loaded_buf, sizeof(loaded_buf), "%u", (unsigned)loaded);
      snprintf(reserve_buf, sizeof(reserve_buf), "%u", (unsigned)reserve);
      const float slash_x = cx + 2.0f * s;

      for (size_t i = 0; i < sizeof(kShadowPasses) / sizeof(kShadowPasses[0]);
           ++i) {
        hud_draw_ammo_text_pieces(
            fons, ammo_font_id, s,
            slash_x + kShadowPasses[i][0] * s,
            ammo_y + kShadowPasses[i][1] * s,
            loaded_buf, reserve_buf,
            IR_COLOR_HUD_AMMO_SHADOW, IR_COLOR_HUD_AMMO_SHADOW,
            IR_COLOR_HUD_AMMO_SHADOW, primary_alpha * kShadowPasses[i][2]);
      }

      const IrRgba loaded_col = hud_loaded_ammo_color(loaded, mag_cap);
      hud_draw_ammo_text_pieces(fons, ammo_font_id, s, slash_x, ammo_y,
                                loaded_buf, reserve_buf, loaded_col,
                                IR_COLOR_HUD_AMMO_RESERVE,
                                IR_COLOR_HUD_AMMO_RESERVE, primary_alpha);
    } else if (eq_def != NULL && eq_def->max_stack > 1u) {
      char qty_buf[16];
      snprintf(qty_buf, sizeof(qty_buf), "%u", (unsigned)equipped->quantity);
      fonsSetFont(fons, ammo_font_id);
      fonsSetSize(fons, 32.0f * s);
      fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_BASELINE);
      for (size_t i = 0; i < sizeof(kShadowPasses) / sizeof(kShadowPasses[0]);
           ++i) {
        fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_SHADOW,
                             primary_alpha * kShadowPasses[i][2]);
        fonsDrawText(fons, cx + kShadowPasses[i][0] * s,
                     ammo_y + kShadowPasses[i][1] * s, qty_buf, NULL);
      }
      fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_OK, primary_alpha);
      fonsDrawText(fons, cx, ammo_y, qty_buf, NULL);
    }
  }
}

/* Draw one inward-pointing D-pad home-plate pentagon wedge around (cx, cy). */
static void hud_dpad_wedge(float cx, float cy, int32_t dir, float s,
                           IrRgba color) {
  if (color.a == 0u) {
    return;
  }
  /* Local coordinates pointing right (+X) toward center from outer base:
     tip = (r_tip, 0), shoulders = (r_sh, +-hw), outer base = (r_out, +-hw). */
  const float r_tip = 4.5f * s;
  const float r_sh = 12.5f * s;
  const float r_out = 25.0f * s;
  const float hw = 7.8f * s;
  float dx = 0.0f;
  float dy = 0.0f;
  if (dir == IR_QS_DIR_UP) {
    dx = 0.0f;
    dy = -1.0f;
  } else if (dir == IR_QS_DIR_RIGHT) {
    dx = 1.0f;
    dy = 0.0f;
  } else if (dir == IR_QS_DIR_DOWN) {
    dx = 0.0f;
    dy = 1.0f;
  } else {
    dx = -1.0f;
    dy = 0.0f;
  }
  const float px = -dy;
  const float py = dx;

  const float tip_x = cx + dx * r_tip;
  const float tip_y = cy + dy * r_tip;
  const float sh1_x = cx + dx * r_sh + px * hw;
  const float sh1_y = cy + dy * r_sh + py * hw;
  const float sh2_x = cx + dx * r_sh - px * hw;
  const float sh2_y = cy + dy * r_sh - py * hw;
  const float out1_x = cx + dx * r_out + px * hw;
  const float out1_y = cy + dy * r_out + py * hw;
  const float out2_x = cx + dx * r_out - px * hw;
  const float out2_y = cy + dy * r_out - py * hw;

  hud_color(color);
  /* Triangle tip + two triangles forming the outer rectangular body. */
  sgl_v2f(tip_x, tip_y);
  sgl_v2f(sh1_x, sh1_y);
  sgl_v2f(sh2_x, sh2_y);

  sgl_v2f(sh1_x, sh1_y);
  sgl_v2f(out1_x, out1_y);
  sgl_v2f(out2_x, out2_y);

  sgl_v2f(sh1_x, sh1_y);
  sgl_v2f(out2_x, out2_y);
  sgl_v2f(sh2_x, sh2_y);
}

static void hud_rect_soft_glow(float x, float y, float w, float h,
                               float max_spread, IrRgba glow_col,
                               float alpha_mul) {
  if (alpha_mul <= 0.001f || glow_col.a == 0u) {
    return;
  }
  static const int kLayers = 6;
  for (int i = 1; i <= kLayers; ++i) {
    const float t = (float)i / (float)kLayers;
    const float pad = t * max_spread;
    const float falloff = (1.0f - t) * (1.0f - t) * 0.42f;
    const IrRgba col = hud_rgba_scale(glow_col, alpha_mul * falloff);
    hud_rect_outline(x - pad, y - pad, w + pad * 2.0f, h + pad * 2.0f,
                     max_spread / (float)kLayers + 0.9f, col);
  }
}

static void qs_slot_rect(float cx, float cy, float s, int32_t dir, int32_t sub,
                         float* out_x, float* out_y,
                         float* out_w, float* out_h) {
  const float bw = 140.0f * s;
  const float bh = 70.0f * s;
  const float gap = 8.0f * s;
  const float arm_hx = 56.0f * s;
  const float arm_vy = 61.0f * s;
  float x = cx - bw * 0.5f;
  float y = cy - bh * 0.5f;
  if (dir == IR_QS_DIR_UP) {
    x = cx - bw * 0.5f;
    y = cy - arm_vy - bh - (float)sub * (bh + gap);
  } else if (dir == IR_QS_DIR_DOWN) {
    x = cx - bw * 0.5f;
    y = cy + arm_vy + (float)sub * (bh + gap);
  } else if (dir == IR_QS_DIR_RIGHT) {
    x = cx + arm_hx + (float)sub * (bw + gap);
    y = cy - bh * 0.5f;
  } else {
    x = cx - arm_hx - bw - (float)sub * (bw + gap);
    y = cy - bh * 0.5f;
  }
  *out_x = x;
  *out_y = y;
  *out_w = bw;
  *out_h = bh;
}

static void qs_draw_box_ammo(FONScontext* fons, int font_id, float s,
                             float right_x, float baseline_y,
                             const char* loaded, const char* reserve,
                             IrRgba loaded_col, IrRgba reserve_col,
                             float alpha_mul) {
  fonsSetFont(fons, font_id);
  fonsSetSize(fons, 18.0f * s);
  const float res_w = fonsTextBounds(fons, 0.0f, 0.0f, reserve, NULL, NULL);
  fonsSetSize(fons, 19.0f * s);
  const float slash_w = fonsTextBounds(fons, 0.0f, 0.0f, "/", NULL, NULL);
  const float res_x = right_x - res_w;
  const float slash_x = res_x - 3.0f * s - slash_w * 0.5f;
  const float loaded_x = slash_x - slash_w * 0.5f - 2.5f * s;

  /* Crisp dark drop shadow. */
  const float so = 1.2f * s;
  fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_SHADOW, alpha_mul * 0.9f);
  fonsSetSize(fons, 26.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_RIGHT | FONS_ALIGN_BASELINE);
  fonsDrawText(fons, loaded_x + so, baseline_y + so, loaded, NULL);
  fonsSetSize(fons, 19.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_BASELINE);
  fonsDrawText(fons, slash_x + so, baseline_y + so, "/", NULL);
  fonsSetSize(fons, 18.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  fonsDrawText(fons, res_x + so, baseline_y + so, reserve, NULL);

  /* Foreground digits. */
  fonsSetSize(fons, 26.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_RIGHT | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, loaded_col, alpha_mul);
  fonsDrawText(fons, loaded_x, baseline_y, loaded, NULL);

  fonsSetSize(fons, 19.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, reserve_col, alpha_mul);
  fonsDrawText(fons, slash_x, baseline_y, "/", NULL);

  fonsSetSize(fons, 18.0f * s);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  fons_set_rgba_scaled(fons, reserve_col, alpha_mul);
  fonsDrawText(fons, res_x, baseline_y, reserve, NULL);
}

void render_hud_draw_quick_switch(const AppState* state, FONScontext* fons,
                                  int ammo_font_id) {
  if (state == NULL || !render_hud_is_visible(state) ||
      state->inventory_open || state->show_quit_modal ||
      state->mode != IR_MODE_PLAY) {
    return;
  }
  const IrQuickSwitchState* qs = &state->quick_switch;
  const float alpha = ir_clampf(qs->alpha, 0.0f, 1.0f);
  if (!qs->visible || alpha <= 0.001f) {
    return;
  }

  const Re9HudLayout l = hud_compute_layout(&state->camera);
  const float s = l.s;

  /* Match RE9 1080p cross position while keeping the outer right slot cleanly
     inside the map area to the left of the right zoom rail (fx1). */
  float cx = l.fx1 - 394.0f * s;
  float cy = l.fy1 - 440.0f * s;
  const float right_extent = 56.0f * s + 140.0f * s + 8.0f * s + 140.0f * s;
  const float bottom_extent = 61.0f * s + 70.0f * s + 8.0f * s + 70.0f * s;
  if (cx + right_extent > l.fx1 - 18.0f * s) {
    cx = l.fx1 - 18.0f * s - right_extent;
  }
  if (cy + bottom_extent > l.fy1 - 58.0f * s) {
    cy = l.fy1 - 58.0f * s - bottom_extent;
  }

  /* 1. Geometry pass: D-pad wedges + 7 slot panels + glows + borders. */
  sgl_push_pipeline();
  sgl_load_pipeline(re9_assets_alpha_pipeline());
  sgl_disable_texture();
  sgl_begin_triangles();

  for (int32_t d = 0; d < IR_QS_DIR_COUNT; ++d) {
    const IrRgba col = (d == qs->active_dir)
                           ? hud_rgba_scale(IR_COLOR_QS_DPAD_LIT, alpha)
                           : hud_rgba_scale(IR_COLOR_QS_DPAD_DIM, alpha);
    hud_dpad_wedge(cx, cy, d, s, col);
  }

  for (int32_t d = 0; d < IR_QS_DIR_COUNT; ++d) {
    const int32_t sub_count = (d == IR_QS_DIR_UP) ? 1 : IR_QS_SUB_COUNT;
    for (int32_t sub = 0; sub < sub_count; ++sub) {
      float bx = 0.0f;
      float by = 0.0f;
      float bw = 0.0f;
      float bh = 0.0f;
      qs_slot_rect(cx, cy, s, d, sub, &bx, &by, &bw, &bh);

      const bool is_sel = (d == qs->active_dir && sub == qs->active_sub);
      const bool is_sib = (d == qs->active_dir && sub != qs->active_sub);
      const bool is_ghost = (d != qs->active_dir && sub == 1);

      if (is_sel) {
        hud_rect_soft_glow(bx, by, bw, bh, 11.0f * s,
                           IR_COLOR_QS_BOX_SEL_GLOW, alpha);
        hud_quad(bx, by, bw, bh, hud_rgba_scale(IR_COLOR_QS_BOX_SEL_BG, alpha));
        hud_rect_outline(bx, by, bw, bh, 1.6f * s,
                         hud_rgba_scale(IR_COLOR_QS_BOX_SEL_BORDER, alpha));
      } else if (is_sib) {
        hud_rect_soft_glow(bx, by, bw, bh, 8.0f * s,
                           IR_COLOR_QS_BOX_SIB_GLOW, alpha);
        hud_quad(bx, by, bw, bh, hud_rgba_scale(IR_COLOR_QS_BOX_SIB_BG, alpha));
        hud_rect_outline(bx, by, bw, bh, 1.2f * s,
                         hud_rgba_scale(IR_COLOR_QS_BOX_SIB_BORDER, alpha));
      } else if (is_ghost) {
        hud_quad(bx, by, bw, bh,
                 hud_rgba_scale(IR_COLOR_QS_BOX_GHOST_BG, alpha));
        hud_rect_outline(bx, by, bw, bh, 1.0f * s,
                         hud_rgba_scale(IR_COLOR_QS_BOX_GHOST_BORDER, alpha));
      } else {
        hud_quad(bx, by, bw, bh, hud_rgba_scale(IR_COLOR_QS_BOX_BG, alpha));
        hud_rect_outline(bx, by, bw, bh, 1.0f * s,
                         hud_rgba_scale(IR_COLOR_QS_BOX_BORDER, alpha));
      }
    }
  }

  sgl_end();
  sgl_pop_pipeline();

  /* 2. Weapon / item silhouettes from official ui0100_weapons.png atlas. */
  if (re9_assets_has_weapons_atlas()) {
    const sg_view atlas = re9_assets_weapons_atlas_view();
    for (int32_t d = 0; d < IR_QS_DIR_COUNT; ++d) {
      const int32_t sub_count = (d == IR_QS_DIR_UP) ? 1 : IR_QS_SUB_COUNT;
      for (int32_t sub = 0; sub < sub_count; ++sub) {
        float bx = 0.0f;
        float by = 0.0f;
        float bw = 0.0f;
        float bh = 0.0f;
        qs_slot_rect(cx, cy, s, d, sub, &bx, &by, &bw, &bh);
        const bool is_sel = (d == qs->active_dir && sub == qs->active_sub);
        const bool is_ghost = (d != qs->active_dir && sub == 1);
        const float icon_alpha =
            is_sel ? alpha : (is_ghost ? alpha * 0.42f : alpha * 0.85f);

        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
        float aspect = 1.0f;
        float max_w = 88.0f * s;
        float max_h = 46.0f * s;
        float icx = bx + bw * 0.5f;
        float icy = by + bh * 0.5f;
        bool has_icon = false;

        if (d == IR_QS_DIR_UP && sub == 0) {
          inventory_get_flashlight_hud_uv(&u0, &v0, &u1, &v1, &aspect);
          max_w = 78.0f * s;
          max_h = 22.0f * s;
          has_icon = true;
        } else {
          const int32_t inv_idx = qs->slots[d][sub];
          if (inv_idx >= 0 && (uint32_t)inv_idx < state->inventory.capacity &&
              state->inventory.slots[inv_idx].occupied) {
            const IrInvSlot* slot = &state->inventory.slots[inv_idx];
            const IrItemDef* def = items_get_def(slot->def_id);
            if (inventory_get_weapon_hud_uv(slot->def_id, &u0, &v0, &u1, &v1,
                                            &aspect) && aspect > 0.0f) {
              has_icon = true;
              if (def != NULL && def->mag_capacity > 0u) {
                /* Slightly above center so bottom-right ammo fits cleanly. */
                max_w = 84.0f * s;
                max_h = 38.0f * s;
                icy = by + bh * 0.43f;
              } else {
                max_w = 78.0f * s;
                max_h = 52.0f * s;
              }
            }
          }
        }

        if (has_icon && aspect > 0.0f) {
          float iw = max_w;
          float ih = iw / aspect;
          if (ih > max_h) {
            ih = max_h;
            iw = ih * aspect;
          }
          const float ix = icx - iw * 0.5f;
          const float iy = icy - ih * 0.5f;
          const float so = 1.4f * s;
          const IrRgba base_tint =
              (is_sel || (d == IR_QS_DIR_UP && qs->flashlight_on))
                  ? IR_COLOR_QS_ICON_LIT
                  : IR_COLOR_QS_ICON_DIM;
          hud_textured_quad(
              atlas, ix + so, iy + so, iw, ih, u0, v0, u1, v1,
              hud_rgba_with_alpha(IR_COLOR_HUD_AMMO_SHADOW, 0.45f * icon_alpha));
          hud_textured_quad(
              atlas, ix, iy, iw, ih, u0, v0, u1, v1,
              hud_rgba_scale(base_tint, icon_alpha));
        }
      }
    }
  }

  /* 3. Ammo / quantity numbers in bottom-right of occupied slots. */
  if (fons == NULL || ammo_font_id == FONS_INVALID) {
    return;
  }
  for (int32_t d = 1; d < IR_QS_DIR_COUNT; ++d) {
    for (int32_t sub = 0; sub < IR_QS_SUB_COUNT; ++sub) {
      const int32_t inv_idx = qs->slots[d][sub];
      if (inv_idx < 0 || (uint32_t)inv_idx >= state->inventory.capacity ||
          !state->inventory.slots[inv_idx].occupied) {
        continue;
      }
      const IrInvSlot* slot = &state->inventory.slots[inv_idx];
      const IrItemDef* def = items_get_def(slot->def_id);
      if (def == NULL) {
        continue;
      }
      float bx = 0.0f;
      float by = 0.0f;
      float bw = 0.0f;
      float bh = 0.0f;
      qs_slot_rect(cx, cy, s, d, sub, &bx, &by, &bw, &bh);
      const bool is_sel = (d == qs->active_dir && sub == qs->active_sub);
      const bool is_ghost = (d != qs->active_dir && sub == 1);
      const float txt_alpha =
          is_sel ? alpha : (is_ghost ? alpha * 0.42f : alpha * 0.90f);

      if (def->mag_capacity > 0u) {
        const uint32_t reserve =
            inventory_count_reserve_ammo(&state->inventory, slot->def_id);
        char loaded_buf[16];
        char reserve_buf[16];
        snprintf(loaded_buf, sizeof(loaded_buf), "%u",
                 (unsigned)slot->loaded_ammo);
        snprintf(reserve_buf, sizeof(reserve_buf), "%u", (unsigned)reserve);
        const IrRgba loaded_col =
            hud_loaded_ammo_color(slot->loaded_ammo, def->mag_capacity);
        qs_draw_box_ammo(fons, ammo_font_id, s,
                         bx + bw - 10.0f * s, by + bh - 6.0f * s,
                         loaded_buf, reserve_buf, loaded_col,
                         IR_COLOR_HUD_AMMO_RESERVE, txt_alpha);
      } else if (def->max_stack > 1u) {
        char qty_buf[16];
        snprintf(qty_buf, sizeof(qty_buf), "%u", (unsigned)slot->quantity);
        const float qx = bx + bw * 0.5f + 22.0f * s;
        const float qy = by + bh - 7.0f * s;
        fonsSetFont(fons, ammo_font_id);
        fonsSetSize(fons, 24.0f * s);
        fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
        fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_SHADOW, txt_alpha * 0.9f);
        fonsDrawText(fons, qx + 1.2f * s, qy + 1.2f * s, qty_buf, NULL);
        fons_set_rgba_scaled(fons, IR_COLOR_HUD_AMMO_OK, txt_alpha);
        fonsDrawText(fons, qx, qy, qty_buf, NULL);
      }
    }
  }
}
