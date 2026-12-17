#include <math.h>
#include <stddef.h>

#include "camera.h"
#include "math2d.h"
#include "sokol_app.h"

void camera_map_frame_rect(const IrCamera* camera, float* x0, float* y0,
                           float* x1, float* y1) {
  const float vw = (camera != NULL && camera->viewport_w > 0.0f)
                       ? camera->viewport_w
                       : 1600.0f;
  const float vh = (camera != NULL && camera->viewport_h > 0.0f)
                       ? camera->viewport_h
                       : 900.0f;
  /* Full-window map viewport: left floor rail flush against screen left,
     right zoom rail flush against screen right, top & bottom borders at
     window top & bottom. */
  const float s = ir_maxf(vh / 1080.0f, 0.55f);
  const float rail_w = 46.0f * s;
  const float left = rail_w;
  const float right = vw - rail_w;
  const float top = 1.0f;
  const float bot = vh - 1.0f;
  if (x0 != NULL) {
    *x0 = left;
  }
  if (y0 != NULL) {
    *y0 = top;
  }
  if (x1 != NULL) {
    *x1 = right > left + 80.0f ? right : left + 80.0f;
  }
  if (y1 != NULL) {
    *y1 = bot > top + 80.0f ? bot : top + 80.0f;
  }
}

static void camera_frame_center(const IrCamera* camera, float* cx, float* cy) {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  camera_map_frame_rect(camera, &x0, &y0, &x1, &y1);
  *cx = (x0 + x1) * 0.5f;
  *cy = (y0 + y1) * 0.5f;
}

static float camera_scaled_base_zoom(const IrCamera* camera) {
  if (camera == NULL || !camera->has_viewport || !(camera->viewport_h > 1.0f)) {
    return IR_UNIFIED_BASE_ZOOM;
  }
  /* Scale world-to-pixel zoom proportionally to viewport height (1080p = 1.0x)
     so expanding the map frame reveals more of the floor at the same scale. */
  return IR_UNIFIED_BASE_ZOOM * (camera->viewport_h / 1080.0f);
}

static void camera_center_on_floor(IrCamera* camera) {
  if (!camera->has_floor) {
    return;
  }
  camera->center_x = (camera->floor_min_x + camera->floor_max_x) * 0.5f;
  camera->center_y = (camera->floor_min_y + camera->floor_max_y) * 0.5f;
}

void camera_init(IrCamera* camera) {
  if (camera == NULL) {
    return;
  }
  camera->center_x = 0.0f;
  camera->center_y = 0.0f;
  camera->zoom_factor = 1.0f;
  camera->target_zoom = 1.0f;
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
  camera->zoom_anchor_sx = 0.0f;
  camera->zoom_anchor_sy = 0.0f;
  camera->has_zoom_anchor = false;
  camera->follow_player = true;
  camera->reset_glide = false;
  camera->floor_min_x = 0.0f;
  camera->floor_min_y = 0.0f;
  camera->floor_max_x = 1.0f;
  camera->floor_max_y = 1.0f;
  camera->floor_id = 0;
  camera->has_floor = false;
  camera->viewport_w = 0.0f;
  camera->viewport_h = 0.0f;
  camera->dpi_scale = sapp_dpi_scale();
  if (!(camera->dpi_scale > 0.0f)) {
    camera->dpi_scale = 1.0f;
  }
  camera->has_viewport = false;
}

void camera_set_viewport(IrCamera* camera, float framebuffer_w, float framebuffer_h,
                         float dpi_scale) {
  if (camera == NULL) {
    return;
  }
  if (!(dpi_scale > 0.0f)) {
    dpi_scale = 1.0f;
  }
  camera->dpi_scale = dpi_scale;
  const float lw = ir_maxf(framebuffer_w / dpi_scale, 1.0f);
  const float lh = ir_maxf(framebuffer_h / dpi_scale, 1.0f);
  camera->viewport_w = lw;
  camera->viewport_h = lh;
  camera->has_viewport = true;
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->target_zoom = ir_clampf(camera->target_zoom, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->base_zoom = camera_scaled_base_zoom(camera);
}

void camera_set_floor(IrCamera* camera, const IrFloor* floor, bool reset_zoom) {
  if (camera == NULL || floor == NULL) {
    return;
  }
  camera->floor_min_x = floor->bounds_min_x;
  camera->floor_min_y = floor->bounds_min_y;
  camera->floor_max_x = floor->bounds_max_x;
  camera->floor_max_y = floor->bounds_max_y;
  camera->floor_id = floor->id;
  camera->has_floor = true;
  if (reset_zoom) {
    camera->zoom_factor = 1.0f;
    camera->target_zoom = 1.0f;
    camera->has_zoom_anchor = false;
    camera->reset_glide = false;
  }
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->target_zoom = ir_clampf(camera->target_zoom, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->base_zoom = camera_scaled_base_zoom(camera);
}

void camera_reset(IrCamera* camera, bool center_on_player,
                  float player_x, float player_y) {
  if (camera == NULL) {
    return;
  }
  camera->zoom_factor = 1.0f;
  camera->target_zoom = 1.0f;
  camera->has_zoom_anchor = false;
  camera->reset_glide = false;
  camera->base_zoom = camera_scaled_base_zoom(camera);
  if (center_on_player) {
    camera->center_x = player_x;
    camera->center_y = player_y;
    camera->follow_player = true;
  } else {
    camera_center_on_floor(camera);
  }
}

void camera_reset_smooth(IrCamera* camera, bool center_on_player,
                         float player_x, float player_y) {
  (void)player_x;
  (void)player_y;
  if (camera == NULL) {
    return;
  }
  camera->target_zoom = 1.0f;
  camera->has_zoom_anchor = false;
  camera->base_zoom = camera_scaled_base_zoom(camera);
  if (center_on_player) {
    camera->follow_player = true;
    camera->reset_glide = true;
  } else {
    camera->reset_glide = false;
    camera_center_on_floor(camera);
  }
}

void camera_center_on(IrCamera* camera, float world_x, float world_y) {
  if (camera == NULL) {
    return;
  }
  camera->center_x = world_x;
  camera->center_y = world_y;
}

void camera_ensure_point_visible(IrCamera* camera, float world_x,
                                 float world_y, float margin_world) {
  if (camera == NULL || !camera->has_viewport) {
    return;
  }
  const float ppw = camera_pixels_per_world(camera);
  if (!(ppw > 1e-6f)) {
    return;
  }
  const float half_w = camera->viewport_w * 0.5f / ppw;
  const float half_h = camera->viewport_h * 0.5f / ppw;
  const float m = ir_maxf(margin_world, 0.0f);
  const float left = camera->center_x - half_w + m;
  const float right = camera->center_x + half_w - m;
  const float top = camera->center_y - half_h + m;
  const float bottom = camera->center_y + half_h - m;
  if (world_x < left || world_x > right || world_y < top || world_y > bottom) {
    camera->center_x = world_x;
    camera->center_y = world_y;
  }
}

float camera_pixels_per_world(const IrCamera* camera) {
  if (camera == NULL) {
    return 1.0f;
  }
  const float p = camera->base_zoom * camera->zoom_factor;
  return p > 1e-9f ? p : 1e-9f;
}

void camera_world_to_screen(const IrCamera* camera, float world_x, float world_y,
                            float* screen_x, float* screen_y) {
  if (camera == NULL) {
    if (screen_x != NULL) {
      *screen_x = 0.0f;
    }
    if (screen_y != NULL) {
      *screen_y = 0.0f;
    }
    return;
  }
  const float ppw = camera_pixels_per_world(camera);
  float fcx = 0.0f;
  float fcy = 0.0f;
  camera_frame_center(camera, &fcx, &fcy);
  const float sx = fcx + (world_x - camera->center_x) * ppw;
  const float sy = fcy + (world_y - camera->center_y) * ppw;
  if (screen_x != NULL) {
    *screen_x = sx;
  }
  if (screen_y != NULL) {
    *screen_y = sy;
  }
}

void camera_screen_to_world(const IrCamera* camera, float screen_x, float screen_y,
                            float* world_x, float* world_y) {
  if (camera == NULL) {
    if (world_x != NULL) {
      *world_x = 0.0f;
    }
    if (world_y != NULL) {
      *world_y = 0.0f;
    }
    return;
  }
  const float ppw = camera_pixels_per_world(camera);
  float fcx = 0.0f;
  float fcy = 0.0f;
  camera_frame_center(camera, &fcx, &fcy);
  const float wx = camera->center_x + (screen_x - fcx) / ppw;
  const float wy = camera->center_y + (screen_y - fcy) / ppw;
  if (world_x != NULL) {
    *world_x = wx;
  }
  if (world_y != NULL) {
    *world_y = wy;
  }
}

void camera_pan_screen_delta(IrCamera* camera, float logical_dx, float logical_dy) {
  if (camera == NULL) {
    return;
  }
  const float ppw = camera_pixels_per_world(camera);
  camera->center_x -= logical_dx / ppw;
  camera->center_y -= logical_dy / ppw;
  camera->follow_player = false;
  camera->reset_glide = false;
  camera->has_zoom_anchor = false;
}

void camera_zoom_at_screen(IrCamera* camera, float logical_sx, float logical_sy,
                           float scroll_y) {
  if (camera == NULL || scroll_y == 0.0f) {
    return;
  }
  const float base = camera->target_zoom > 0.0f ? camera->target_zoom
                                                : camera->zoom_factor;
  const float factor = powf(1.14f, ir_clampf(scroll_y, -6.0f, 6.0f));
  camera->target_zoom = ir_clampf(base * factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->zoom_anchor_sx = logical_sx;
  camera->zoom_anchor_sy = logical_sy;
  camera->has_zoom_anchor = true;
  camera->reset_glide = false;
}

void camera_zoom_continuous(IrCamera* camera, float direction, float dt) {
  if (camera == NULL || direction == 0.0f || !(dt > 0.0f)) {
    return;
  }
  const float base = camera->target_zoom > 0.0f ? camera->target_zoom
                                                : camera->zoom_factor;
  const float rate = 1.05f;
  camera->target_zoom =
      ir_clampf(base * expf(direction * rate * dt), IR_MIN_ZOOM, IR_MAX_ZOOM);
  float fcx = 0.0f;
  float fcy = 0.0f;
  camera_frame_center(camera, &fcx, &fcy);
  camera->zoom_anchor_sx = fcx;
  camera->zoom_anchor_sy = fcy;
  camera->has_zoom_anchor = true;
  camera->reset_glide = false;
}

void camera_update(IrCamera* camera, float dt, bool allow_follow,
                   float follow_x, float follow_y) {
  if (camera == NULL || !(dt > 0.0f)) {
    return;
  }
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->target_zoom = ir_clampf(camera->target_zoom, IR_MIN_ZOOM, IR_MAX_ZOOM);

  /* 1. Smooth log-space zoom glide (faster & matching ~0.5s ease on reset_glide). */
  const float log_cur = logf(camera->zoom_factor);
  const float log_tgt = logf(camera->target_zoom);
  const float log_diff = log_tgt - log_cur;
  if (fabsf(log_diff) > 1.0e-5f) {
    const float rate = camera->reset_glide ? 9.5f : 8.5f;
    const float zoom_alpha = 1.0f - expf(-rate * dt);
    const float next_zoom =
        ir_clampf(expf(log_cur + log_diff * zoom_alpha), IR_MIN_ZOOM, IR_MAX_ZOOM);

    if (camera->has_zoom_anchor && camera->has_viewport &&
        !(allow_follow && camera->follow_player)) {
      float fcx = 0.0f;
      float fcy = 0.0f;
      camera_frame_center(camera, &fcx, &fcy);
      const float old_ppw = camera_pixels_per_world(camera);
      const float wx = camera->center_x + (camera->zoom_anchor_sx - fcx) / old_ppw;
      const float wy = camera->center_y + (camera->zoom_anchor_sy - fcy) / old_ppw;
      camera->zoom_factor = next_zoom;
      const float new_ppw = camera_pixels_per_world(camera);
      camera->center_x = wx - (camera->zoom_anchor_sx - fcx) / new_ppw;
      camera->center_y = wy - (camera->zoom_anchor_sy - fcy) / new_ppw;
    } else {
      camera->zoom_factor = next_zoom;
    }
  } else {
    camera->zoom_factor = camera->target_zoom;
    camera->has_zoom_anchor = false;
  }

  /* 2. Smooth exponential camera follow / reset-to-player glide (~0.5s). */
  if (allow_follow && camera->follow_player) {
    const float follow_rate = camera->reset_glide ? 9.5f : 6.5f;
    const float follow_alpha = 1.0f - expf(-follow_rate * dt);
    camera->center_x += (follow_x - camera->center_x) * follow_alpha;
    camera->center_y += (follow_y - camera->center_y) * follow_alpha;
    if (camera->reset_glide &&
        hypotf(follow_x - camera->center_x, follow_y - camera->center_y) < 0.35f &&
        fabsf(camera->zoom_factor - camera->target_zoom) < 0.004f) {
      camera->center_x = follow_x;
      camera->center_y = follow_y;
      camera->zoom_factor = camera->target_zoom;
      camera->reset_glide = false;
    }
  }
}

void camera_framebuffer_to_logical(const IrCamera* camera, float fb_x, float fb_y,
                                   float* logical_x, float* logical_y) {
  const float dpi = (camera != NULL && camera->dpi_scale > 0.0f)
                        ? camera->dpi_scale
                        : 1.0f;
  if (logical_x != NULL) {
    *logical_x = fb_x / dpi;
  }
  if (logical_y != NULL) {
    *logical_y = fb_y / dpi;
  }
}
