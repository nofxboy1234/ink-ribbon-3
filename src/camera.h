#ifndef IR_CAMERA_H
#define IR_CAMERA_H

#include <stdbool.h>

#include "map_types.h"

/* Unified physical floor scale: at max zoom a 16-unit standard doorway must
   render at twice the yellow player-arrow wing width (38.95 px). */
#define IR_STANDARD_DOOR_WORLD 16.0f
#define IR_MIN_ZOOM 0.50f
#define IR_MAX_ZOOM 2.00f
#define IR_PLAYER_ARROW_MAX_WIDTH_PX 38.95f
#define IR_MAX_DOOR_PIXELS_AT_MAX_ZOOM (2.0f * IR_PLAYER_ARROW_MAX_WIDTH_PX)
#define IR_PIXELS_PER_WORLD_AT_MAX_ZOOM \
  (IR_MAX_DOOR_PIXELS_AT_MAX_ZOOM / IR_STANDARD_DOOR_WORLD)
#define IR_UNIFIED_BASE_ZOOM (IR_PIXELS_PER_WORLD_AT_MAX_ZOOM / IR_MAX_ZOOM)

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
  float target_zoom;   /* smooth analog-feel target zoom [0.50, 2.00] */
  float base_zoom;     /* unified 100% scale (same on all floors) */

  float zoom_anchor_sx;
  float zoom_anchor_sy;
  bool has_zoom_anchor;
  bool follow_player;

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
void camera_reset(IrCamera* camera, bool center_on_player,
                  float player_x, float player_y);
void camera_center_on(IrCamera* camera, float world_x, float world_y);
void camera_ensure_point_visible(IrCamera* camera, float world_x,
                                 float world_y, float margin_world);
void camera_pan_screen_delta(IrCamera* camera, float logical_dx, float logical_dy);
void camera_zoom_at_screen(IrCamera* camera, float logical_sx, float logical_sy,
                           float scroll_y);
void camera_zoom_continuous(IrCamera* camera, float direction, float dt);
void camera_update(IrCamera* camera, float dt, bool allow_follow,
                   float follow_x, float follow_y);
void camera_world_to_screen(const IrCamera* camera, float world_x, float world_y,
                            float* screen_x, float* screen_y);
void camera_screen_to_world(const IrCamera* camera, float screen_x, float screen_y,
                            float* world_x, float* world_y);
float camera_pixels_per_world(const IrCamera* camera);
void camera_framebuffer_to_logical(const IrCamera* camera, float fb_x, float fb_y,
                                   float* logical_x, float* logical_y);

#endif
