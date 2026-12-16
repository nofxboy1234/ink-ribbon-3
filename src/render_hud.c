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
#include "render_hud.h"
#include "theme.h"

#define IR_HUD_BUTTON_W 64.0f
#define IR_HUD_BUTTON_H 32.0f
#define IR_HUD_INV_BUTTON_W 122.0f
#define IR_HUD_BUTTON_GAP 8.0f
#define IR_HUD_PAD 8.0f
#define IR_HUD_MARGIN_X 16.0f
#define IR_HUD_MARGIN_BOTTOM 16.0f
#define IR_HUD_FONT_PX 15

static const char kPlanBannerText[] =
    "PLAN MODE [PAUSED] \xE2\x80\x94 Click: Add | Drag: Move | "
    "Right-Click: Delete | Space: Go | C: Clear | P: Exit";
static const char kPlanBlockedText[] =
    "ROUTE BLOCKED / UNREACHABLE \xE2\x80\x94 Red door or shutter "
    "blocks the path";

typedef struct HudLayout {
  float panel_x;
  float panel_y;
  float panel_w;
  float panel_h;
  float button_y;
  float button_x0;
  float inv_x;
} HudLayout;

static HudLayout hud_layout(const IrCamera* camera) {
  HudLayout l;
  const float viewport_h = camera != NULL ? camera->viewport_h : 900.0f;
  l.panel_w = IR_HUD_PAD * 2.0f + IR_HUD_BUTTON_W * 4.0f +
              IR_HUD_BUTTON_GAP * 4.0f + IR_HUD_INV_BUTTON_W;
  l.panel_h = IR_HUD_PAD * 2.0f + IR_HUD_BUTTON_H;
  l.panel_x = IR_HUD_MARGIN_X;
  l.panel_y = viewport_h - IR_HUD_MARGIN_BOTTOM - l.panel_h;
  l.button_y = l.panel_y + IR_HUD_PAD;
  l.button_x0 = l.panel_x + IR_HUD_PAD;
  l.inv_x = l.button_x0 + 4.0f * (IR_HUD_BUTTON_W + IR_HUD_BUTTON_GAP);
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

static void hud_text_append(char* dst, size_t* len, size_t cap,
                            const char* src) {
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

static void hud_text_append_int(char* dst, size_t* len, size_t cap, int value) {
  char digits[12];
  int n = 0;
  if (value <= 0) {
    hud_text_append(dst, len, cap, "0");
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
    hud_text_append(dst, len, cap, one);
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
  if (logical_x >= l.inv_x && logical_x <= l.inv_x + IR_HUD_INV_BUTTON_W &&
      logical_y >= l.button_y && logical_y <= l.button_y + IR_HUD_BUTTON_H) {
    return IR_HUD_HIT_INV;
  }
  return IR_HUD_HIT_BAR;
}

bool render_hud_is_visible(const AppState* state) {
  return state != NULL && !state->debug_open;
}

void render_hud_draw(const AppState* state, FONScontext* fons, int font_id) {
  if (state == NULL || !render_hud_is_visible(state)) {
    return;
  }
  const HudLayout l = hud_layout(&state->camera);
  const bool plan_mode = state->mode == IR_MODE_PLAN;
  const bool blocked = plan_mode && plan_mode_route_blocked(state);
  float banner_x = 16.0f;
  float banner_y = 14.0f;
  float banner_w = 400.0f;
  float banner_h = 34.0f;
  if (plan_mode) {
    float text_w = 900.0f;
    if (fons != NULL && font_id != FONS_INVALID) {
      fonsSetFont(fons, font_id);
      fonsSetSize(fons, (float)IR_HUD_FONT_PX);
      const float w_main = fonsTextBounds(fons, 0.0f, 0.0f,
                                          kPlanBannerText, NULL, NULL);
      float w_block = 0.0f;
      if (blocked) {
        fonsSetSize(fons, 14.0f);
        w_block = fonsTextBounds(fons, 0.0f, 0.0f, kPlanBlockedText,
                                 NULL, NULL);
      }
      text_w = w_main > w_block ? w_main : w_block;
    }
    /* Keep the Plan Mode pill clear of the top-right FPS readout. */
    const float left_margin = 16.0f;
    float right_limit = state->camera.viewport_w - 200.0f;
    if (right_limit < left_margin + 120.0f) {
      right_limit = left_margin + 120.0f;
    }
    const float avail_w = right_limit - left_margin;
    banner_w = text_w + 32.0f;
    if (banner_w > avail_w) {
      banner_w = avail_w;
    }
    banner_x = left_margin + (avail_w - banner_w) * 0.5f;
    banner_h = blocked ? 58.0f : 34.0f;
  }

  sgl_begin_triangles();
  hud_quad(l.panel_x, l.panel_y, l.panel_w, l.panel_h, DRACULA_BG);
  hud_rect_outline(l.panel_x, l.panel_y, l.panel_w, l.panel_h, 1.0f, DRACULA_COMMENT);
  if (plan_mode) {
    hud_quad(banner_x, banner_y, banner_w, banner_h, DRACULA_BG);
    hud_rect_outline(banner_x, banner_y, banner_w, banner_h, 1.4f,
                     blocked ? DRACULA_RED : DRACULA_PURPLE);
    if (blocked) {
      hud_line(banner_x + 10.0f, banner_y + 34.0f,
               banner_x + banner_w - 10.0f, banner_y + 34.0f, 1.0f,
               DRACULA_COMMENT);
    }
  }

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

  /* Inventory toggle button in bottom-left HUD bar */
  if (state->inventory_open) {
    hud_quad(l.inv_x, l.button_y, IR_HUD_INV_BUTTON_W, IR_HUD_BUTTON_H,
             DRACULA_CURRENT);
    hud_rect_outline(l.inv_x, l.button_y, IR_HUD_INV_BUTTON_W, IR_HUD_BUTTON_H,
                     1.6f, DRACULA_GREEN);
  } else {
    hud_quad(l.inv_x, l.button_y, IR_HUD_INV_BUTTON_W, IR_HUD_BUTTON_H,
             DRACULA_BG);
    hud_rect_outline(l.inv_x, l.button_y, IR_HUD_INV_BUTTON_W, IR_HUD_BUTTON_H,
                     1.0f, DRACULA_COMMENT);
  }

  /* Optional bottom-center pickup / inventory toast pill */
  char toast_buf[180];
  toast_buf[0] = '\0';
  bool toast_is_pickup = false;
  if (!state->inventory_open && !plan_mode) {
    if (state->inventory.status_timer > 0.0f &&
        state->inventory.status_msg[0] != '\0') {
      snprintf(toast_buf, sizeof(toast_buf), "%s", state->inventory.status_msg);
    } else if (state->nearby_item_id >= 0 &&
               (uint32_t)state->nearby_item_id < state->item_world.count) {
      const IrMapItem* nit = &state->item_world.items[state->nearby_item_id];
      const IrItemDef* ndef = items_get_def(nit->def_id);
      if (ndef != NULL) {
        toast_is_pickup = true;
        if (nit->quantity > 1u) {
          snprintf(toast_buf, sizeof(toast_buf), "[E] Pick Up %s (x%u)",
                   ndef->name, (unsigned)nit->quantity);
        } else {
          snprintf(toast_buf, sizeof(toast_buf), "[E] Pick Up %s", ndef->name);
        }
      }
    }
  }
  float toast_x = 0.0f;
  float toast_y = l.panel_y + 8.0f;
  float toast_w = 0.0f;
  const float toast_h = 32.0f;
  if (toast_buf[0] != '\0') {
    float tw = 240.0f;
    if (fons != NULL && font_id != FONS_INVALID) {
      fonsSetFont(fons, font_id);
      fonsSetSize(fons, 14.0f);
      tw = fonsTextBounds(fons, 0.0f, 0.0f, toast_buf, NULL, NULL);
    }
    toast_w = tw + 28.0f;
    toast_x = (state->camera.viewport_w - toast_w) * 0.5f;
    if (toast_x < l.panel_x + l.panel_w + 16.0f) {
      toast_x = l.panel_x + l.panel_w + 16.0f;
    }
    hud_quad(toast_x, toast_y, toast_w, toast_h, DRACULA_BG);
    hud_rect_outline(toast_x, toast_y, toast_w, toast_h, 1.4f,
                     toast_is_pickup ? DRACULA_GREEN : DRACULA_CYAN);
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
      char label_buf[20];
      size_t label_len = 0;
      label_buf[0] = '\0';
      int32_t wp_count = 0;
      if (state->mode == IR_MODE_PLAN) {
        wp_count = plan_mode_floor_waypoint_count(state, (uint8_t)i);
      }
      if (state->map_loaded && (uint32_t)i < state->map.floor_count) {
        label = state->map.floors[i].short_name;
      } else {
        static const char* const fallback[4] = { "B", "1F", "2F", "3F" };
        label = fallback[i];
      }
      if (wp_count > 0) {
        hud_text_append(label_buf, &label_len, sizeof(label_buf), label);
        hud_text_append(label_buf, &label_len, sizeof(label_buf), " (");
        hud_text_append_int(label_buf, &label_len, sizeof(label_buf),
                            (int)wp_count);
        hud_text_append(label_buf, &label_len, sizeof(label_buf), ")");
        label = label_buf;
      }
      const IrRgba lcol = wp_count > 0 ? DRACULA_CYAN : DRACULA_FG;
      fonsSetColor(fons, sfons_rgba(lcol.r, lcol.g, lcol.b, lcol.a));
      fonsDrawText(fons, bx + IR_HUD_BUTTON_W * 0.5f,
                   l.button_y + IR_HUD_BUTTON_H * 0.5f, label, NULL);
    }
    char inv_label[32];
    snprintf(inv_label, sizeof(inv_label), "INV %u/%u [I]",
             (unsigned)inventory_used_slots(&state->inventory),
             (unsigned)state->inventory.capacity);
    const IrRgba icol = state->inventory_open ? DRACULA_GREEN : DRACULA_FG;
    fonsSetSize(fons, 13.0f);
    fonsSetColor(fons, sfons_rgba(icol.r, icol.g, icol.b, icol.a));
    fonsDrawText(fons, l.inv_x + IR_HUD_INV_BUTTON_W * 0.5f,
                 l.button_y + IR_HUD_BUTTON_H * 0.5f, inv_label, NULL);
    if (toast_buf[0] != '\0') {
      const IrRgba tcol = toast_is_pickup ? DRACULA_GREEN : DRACULA_FG;
      fonsSetSize(fons, 14.0f);
      fonsSetColor(fons, sfons_rgba(tcol.r, tcol.g, tcol.b, tcol.a));
      fonsDrawText(fons, toast_x + toast_w * 0.5f, toast_y + toast_h * 0.5f,
                   toast_buf, NULL);
    }
    if (plan_mode) {
      fonsSetFont(fons, font_id);
      fonsSetSize(fons, (float)IR_HUD_FONT_PX);
      fonsSetAlign(fons, FONS_ALIGN_CENTER | FONS_ALIGN_MIDDLE);
      fonsSetColor(fons, sfons_rgba(DRACULA_FG.r, DRACULA_FG.g,
                                    DRACULA_FG.b, DRACULA_FG.a));
      fonsDrawText(fons, banner_x + banner_w * 0.5f, banner_y + 17.0f,
                   kPlanBannerText, NULL);
      if (blocked) {
        fonsSetSize(fons, 14.0f);
        fonsSetColor(fons, sfons_rgba(DRACULA_RED.r, DRACULA_RED.g,
                                      DRACULA_RED.b, DRACULA_RED.a));
        fonsDrawText(fons, banner_x + banner_w * 0.5f, banner_y + 46.0f,
                     kPlanBlockedText, NULL);
      }
    }
  }
}
