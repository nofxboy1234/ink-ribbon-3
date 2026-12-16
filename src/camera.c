#include <math.h>
#include <stddef.h>

#include "camera.h"
#include "math2d.h"
#include "sokol_app.h"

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
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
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
  }
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->target_zoom = ir_clampf(camera->target_zoom, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
}

void camera_reset(IrCamera* camera, bool center_on_player,
                  float player_x, float player_y) {
  if (camera == NULL) {
    return;
  }
  camera->zoom_factor = 1.0f;
  camera->target_zoom = 1.0f;
  camera->has_zoom_anchor = false;
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
  if (center_on_player) {
    camera->center_x = player_x;
    camera->center_y = player_y;
    camera->follow_player = true;
  } else {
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
  const float sx = camera->viewport_w * 0.5f + (world_x - camera->center_x) * ppw;
  const float sy = camera->viewport_h * 0.5f + (world_y - camera->center_y) * ppw;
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
  const float wx = camera->center_x + (screen_x - camera->viewport_w * 0.5f) / ppw;
  const float wy = camera->center_y + (screen_y - camera->viewport_h * 0.5f) / ppw;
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
  camera->has_zoom_anchor = false;
}

void camera_zoom_at_screen(IrCamera* camera, float logical_sx, float logical_sy,
                           float scroll_y) {
  if (camera == NULL || scroll_y == 0.0f) {
    return;
  }
  /* Smooth analog-feel zoom impulse: accumulate into target_zoom so
     camera_update() glides smoothly in log-zoom space like a PS5 stick. */
  const float base = camera->target_zoom > 0.0f ? camera->target_zoom
                                                : camera->zoom_factor;
  const float factor = powf(1.14f, ir_clampf(scroll_y, -6.0f, 6.0f));
  camera->target_zoom = ir_clampf(base * factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->zoom_anchor_sx = logical_sx;
  camera->zoom_anchor_sy = logical_sy;
  camera->has_zoom_anchor = true;
}

void camera_zoom_continuous(IrCamera* camera, float direction, float dt) {
  if (camera == NULL || direction == 0.0f || !(dt > 0.0f)) {
    return;
  }
  const float base = camera->target_zoom > 0.0f ? camera->target_zoom
                                                : camera->zoom_factor;
  const float rate = 0.95f; /* log-zoom units per second (silky stick pace) */
  camera->target_zoom =
      ir_clampf(base * expf(direction * rate * dt), IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->zoom_anchor_sx = camera->viewport_w * 0.5f;
  camera->zoom_anchor_sy = camera->viewport_h * 0.5f;
  camera->has_zoom_anchor = true;
}

void camera_update(IrCamera* camera, float dt, bool allow_follow,
                   float follow_x, float follow_y) {
  if (camera == NULL || !(dt > 0.0f)) {
    return;
  }
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->target_zoom = ir_clampf(camera->target_zoom, IR_MIN_ZOOM, IR_MAX_ZOOM);

  /* 1. Smooth log-space zoom glide (feels like easing a PS5 analog stick). */
  const float log_cur = logf(camera->zoom_factor);
  const float log_tgt = logf(camera->target_zoom);
  const float log_diff = log_tgt - log_cur;
  if (fabsf(log_diff) > 1.0e-5f) {
    const float zoom_alpha = 1.0f - expf(-8.5f * dt);
    const float next_zoom =
        ir_clampf(expf(log_cur + log_diff * zoom_alpha), IR_MIN_ZOOM, IR_MAX_ZOOM);

    if (camera->has_zoom_anchor && camera->has_viewport &&
        !(allow_follow && camera->follow_player)) {
      const float old_ppw = camera_pixels_per_world(camera);
      const float wx = camera->center_x +
                       (camera->zoom_anchor_sx - camera->viewport_w * 0.5f) / old_ppw;
      const float wy = camera->center_y +
                       (camera->zoom_anchor_sy - camera->viewport_h * 0.5f) / old_ppw;
      camera->zoom_factor = next_zoom;
      const float new_ppw = camera_pixels_per_world(camera);
      camera->center_x =
          wx - (camera->zoom_anchor_sx - camera->viewport_w * 0.5f) / new_ppw;
      camera->center_y =
          wy - (camera->zoom_anchor_sy - camera->viewport_h * 0.5f) / new_ppw;
    } else {
      camera->zoom_factor = next_zoom;
    }
  } else {
    camera->zoom_factor = camera->target_zoom;
    camera->has_zoom_anchor = false;
  }

  /* 2. Smooth exponential camera follow when the player is moving. */
  if (allow_follow && camera->follow_player) {
    const float follow_alpha = 1.0f - expf(-6.0f * dt);
    camera->center_x += (follow_x - camera->center_x) * follow_alpha;
    camera->center_y += (follow_y - camera->center_y) * follow_alpha;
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
