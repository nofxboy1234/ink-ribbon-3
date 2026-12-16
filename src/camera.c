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
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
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
  }
  camera->zoom_factor = ir_clampf(camera->zoom_factor, IR_MIN_ZOOM, IR_MAX_ZOOM);
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
}

void camera_reset(IrCamera* camera, bool center_on_player,
                  float player_x, float player_y) {
  if (camera == NULL) {
    return;
  }
  camera->zoom_factor = 1.0f;
  camera->base_zoom = IR_UNIFIED_BASE_ZOOM;
  if (center_on_player) {
    camera->center_x = player_x;
    camera->center_y = player_y;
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
}

void camera_zoom_at_screen(IrCamera* camera, float logical_sx, float logical_sy,
                           float scroll_y) {
  if (camera == NULL || scroll_y == 0.0f) {
    return;
  }
  const float old_zoom = camera->zoom_factor;
  const float factor = powf(1.15f, ir_clampf(scroll_y, -8.0f, 8.0f));
  const float new_zoom = ir_clampf(old_zoom * factor, 0.50f, 2.00f);
  if (fabsf(new_zoom - old_zoom) <= 1e-7f) {
    camera->zoom_factor = new_zoom;
    return;
  }
  const float old_ppw = camera_pixels_per_world(camera);
  const float world_x = camera->center_x +
                        (logical_sx - camera->viewport_w * 0.5f) / old_ppw;
  const float world_y = camera->center_y +
                        (logical_sy - camera->viewport_h * 0.5f) / old_ppw;
  camera->zoom_factor = new_zoom;
  const float new_ppw = camera_pixels_per_world(camera);
  camera->center_x = world_x - (logical_sx - camera->viewport_w * 0.5f) / new_ppw;
  camera->center_y = world_y - (logical_sy - camera->viewport_h * 0.5f) / new_ppw;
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
