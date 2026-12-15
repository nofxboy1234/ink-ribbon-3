#ifndef IR_PLAN_MODE_H
#define IR_PLAN_MODE_H

#include <stdbool.h>
#include <stdint.h>

#include "nav.h"

struct AppState;

typedef struct IrWaypoint {
  uint8_t floor_id;
  bool completed;
  float x;
  float y;
} IrWaypoint;

typedef struct IrPlanState {
  IrWaypoint waypoints[IR_NAV_MAX_WAYPOINTS];
  int32_t waypoint_count;
  int32_t drag_index;
  int32_t hover_index;
  bool dragging;
} IrPlanState;

#define IR_WAYPOINT_HIT_RADIUS 14.0f
#define IR_CLICK_DRAG_THRESHOLD 5.0f

void plan_mode_reset(IrPlanState* plan);
void plan_mode_rebuild_route(struct AppState* state);

/* Add a waypoint from raw world coordinates, clamped into walkable space. */
int32_t plan_mode_add_waypoint_world(struct AppState* state, uint8_t floor_id,
                                     float world_x, float world_y);

/* Drag/move a waypoint live. Returns true when the waypoint was updated. */
bool plan_mode_move_waypoint(struct AppState* state, int32_t index,
                             float world_x, float world_y);

void plan_mode_delete_waypoint(struct AppState* state, int32_t index);
void plan_mode_clear_waypoints(struct AppState* state);
void plan_mode_mark_completed(struct AppState* state, int32_t waypoint_index);

/* Pick a waypoint handle on active_floor within 14 logical screen pixels. */
int32_t plan_mode_pick_waypoint_screen(const struct AppState* state,
                                       float logical_x, float logical_y);

int32_t plan_mode_floor_waypoint_count(const struct AppState* state,
                                       uint8_t floor_id);

bool plan_mode_route_blocked(const struct AppState* state);
bool plan_mode_can_start(const struct AppState* state);
bool plan_mode_try_start_navigation(struct AppState* state);

#endif
