#ifndef IR_CAMERA_H
#define IR_CAMERA_H

#include <stdbool.h>

#include "map_types.h"

/*
  Milestone 3 2D camera.

  Screen coordinates in the camera API are logical window points:
  framebuffer pixels divided by sapp_dpi_scale(). Renderers project logical
  points onto the full framebuffer with sgl_ortho(0, logical_w, logical_h, 0),
  so one logical pixel maps to dpi_scale physical pixels on HighDPI displays.

  World coordinates are the map's world units. The transform is:
    screen = viewport_center + (world - camera_center) * pixels_per_world
  with pixels_per_world = base_zoom * zoom_factor.
*/

typedef struct IrCamera {
  float center_x;
  float center_y;
  float zoom_factor;   /* strictly clamped to [0.50, 2.00] */
  float base_zoom;     /* comfortable 100% scale for the active floor/viewport */

  float floor_min_x;
  float floor_min_y;
  float floor_max_x;
  float floor_max_y;
  uint32_t floor_id;
  bool has_floor;

  float viewport_w;    /* logical points */
  float viewport_h;    /* logical points */
  float dpi_scale;     /* sapp_dpi_scale() */
  bool has_viewport;
} IrCamera;

void camera_init(IrCamera* camera);
void camera_set_viewport(IrCamera* camera, float framebuffer_w, float framebuffer_h,
                         float dpi_scale);
void camera_set_floor(IrCamera* camera, const IrFloor* floor, bool reset_zoom);
void camera_reset(IrCamera* camera);
void camera_pan_screen_delta(IrCamera* camera, float logical_dx, float logical_dy);
void camera_zoom_at_screen(IrCamera* camera, float logical_sx, float logical_sy,
                           float scroll_y);
void camera_world_to_screen(const IrCamera* camera, float world_x, float world_y,
                            float* screen_x, float* screen_y);
void camera_screen_to_world(const IrCamera* camera, float screen_x, float screen_y,
                            float* world_x, float* world_y);
float camera_pixels_per_world(const IrCamera* camera);
void camera_framebuffer_to_logical(const IrCamera* camera, float fb_x, float fb_y,
                                   float* logical_x, float* logical_y);

#endif
