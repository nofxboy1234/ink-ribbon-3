#include <math.h>
#include <stdbool.h>

#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "fontstash.h"
#include "sokol_fontstash.h"

#include "camera.h"
#include "math2d.h"
#include "render_hud.h"
#include "theme.h"

#define IR_HUD_BUTTON_W 46.0f
#define IR_HUD_BUTTON_H 32.0f
#define IR_HUD_BUTTON_GAP 8.0f
#define IR_HUD_PAD 8.0f
#define IR_HUD_MARGIN_X 16.0f
#define IR_HUD_MARGIN_BOTTOM 16.0f
#define IR_HUD_FONT_PX 16

typedef struct HudLayout {
  float panel_x;
  float panel_y;
  float panel_w;
  float panel_h;
  float button_y;
  float button_x0;
} HudLayout;

static HudLayout hud_layout(const IrCamera* camera) {
  HudLayout l;
  const float viewport_h = camera != NULL ? camera->viewport_h : 900.0f;
  l.panel_w = IR_HUD_PAD * 2.0f + IR_HUD_BUTTON_W * 4.0f + IR_HUD_BUTTON_GAP * 3.0f;
  l.panel_h = IR_HUD_PAD * 2.0f + IR_HUD_BUTTON_H;
  l.panel_x = IR_HUD_MARGIN_X;
  l.panel_y = viewport_h - IR_HUD_MARGIN_BOTTOM - l.panel_h;
  l.button_y = l.panel_y + IR_HUD_PAD;
  l.button_x0 = l.panel_x + IR_HUD_PAD;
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

int render_hud_hit_test(const IrCamera* camera, float logical_x, float logical_y) {
  if (camera == NULL) {
    return IR_HUD_HIT_NONE;
  }
  const HudLayout l = hud_layout(camera);
  if (logical_x < l.panel_x || logical_y < l.panel_y ||
      logical_x > l.panel_x + l.panel_w ||
      logical_y > l.panel_y + l.panel_h) {
    return IR_HUD_HIT_NONE;
  }
  for (int i = 0; i < 4; ++i) {
    const float bx = l.button_x0 + (float)i * (IR_HUD_BUTTON_W + IR_HUD_BUTTON_GAP);
    if (logical_x >= bx && logical_x <= bx + IR_HUD_BUTTON_W &&
        logical_y >= l.button_y && logical_y <= l.button_y + IR_HUD_BUTTON_H) {
      return i;
    }
  }
  return IR_HUD_HIT_BAR;
}

bool render_hud_is_visible(const AppState* state) {
  return state != NULL && state->mode != IR_MODE_DEBUG;
}

void render_hud_draw(const AppState* state, FONScontext* fons, int font_id) {
  if (state == NULL || !render_hud_is_visible(state)) {
    return;
  }
  const HudLayout l = hud_layout(&state->camera);

  sgl_begin_triangles();
  hud_quad(l.panel_x, l.panel_y, l.panel_w, l.panel_h, DRACULA_BG);
  hud_rect_outline(l.panel_x, l.panel_y, l.panel_w, l.panel_h, 1.0f, DRACULA_COMMENT);

  for (int i = 0; i < 4; ++i) {
    const float bx = l.button_x0 + (float)i * (IR_HUD_BUTTON_W + IR_HUD_BUTTON_GAP);
    const bool active = state->map_loaded && (uint32_t)i == state->active_floor;
    if (active) {
      hud_quad(bx, l.button_y, IR_HUD_BUTTON_W, IR_HUD_BUTTON_H, DRACULA_CURRENT);
      hud_rect_outline(bx, l.button_y, IR_HUD_BUTTON_W, IR_HUD_BUTTON_H,
                       1.6f, DRACULA_PURPLE);
    } else {
      hud_quad(bx, l.button_y, IR_HUD_BUTTON_W, IR_HUD_BUTTON_H, DRACULA_BG);
      hud_rect_outline(bx, l.button_y, IR_HUD_BUTTON_W, IR_HUD_BUTTON_H,
                       1.0f, DRACULA_COMMENT);
    }
    if (state->map_loaded &&
        (uint32_t)i == (uint32_t)state->player.floor_id) {
      hud_disc(bx + IR_HUD_BUTTON_W - 8.0f, l.button_y + 8.0f, 3.0f,
               DRACULA_YELLOW);
    }
  }
  sgl_end();

  if (fons != NULL && font_id != FONS_INVALID) {
    fonsSetFont(fons, font_id);
    fonsSetSize(fons, (float)IR_HUD_FONT_PX);
    fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
    for (int i = 0; i < 4; ++i) {
      const float bx = l.button_x0 + (float)i * (IR_HUD_BUTTON_W + IR_HUD_BUTTON_GAP);
      const IrRgba col = DRACULA_FG;
      fonsSetColor(fons, sfons_rgba(col.r, col.g, col.b, col.a));
      const char* label = "?";
      if (state->map_loaded && (uint32_t)i < state->map.floor_count) {
        label = state->map.floors[i].short_name;
      } else {
        static const char* const fallback[4] = { "B", "1F", "2F", "3F" };
        label = fallback[i];
      }
      fonsDrawText(fons, bx + IR_HUD_BUTTON_W * 0.5f,
                   l.button_y + IR_HUD_BUTTON_H * 0.5f, label, NULL);
    }
  }
}
