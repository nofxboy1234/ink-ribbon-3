#include <math.h>
#include <stddef.h>
#include <string.h>

#include "app_state.h"
#include "camera.h"
#include "collision.h"
#include "math2d.h"
#include "plan_mode.h"

void plan_mode_reset(IrPlanState* plan) {
  if (plan == NULL) {
    return;
  }
  memset(plan, 0, sizeof(*plan));
  plan->drag_index = -1;
  plan->hover_index = -1;
  plan->dragging = false;
}

void plan_mode_rebuild_route(struct AppState* state) {
  if (state == NULL) {
    return;
  }
  IrRoute* route = &state->route;
  if (state->player.auto_nav) {
    player_auto_cancel(&state->player);
  }
  nav_route_reset(route);
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    state->plan.waypoints[i].completed = false;
  }
  if (!state->map_loaded || state->plan.waypoint_count <= 0) {
    route->reachable = false;
    route->valid = false;
    route->result = NAV_OK;
    return;
  }
  uint8_t cur_floor = state->player.floor_id;
  float cur_x = state->player.x;
  float cur_y = state->player.y;
  float radius = state->player.radius > 0.0f ? state->player.radius
                                             : IR_PLAYER_RADIUS;
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    const IrWaypoint* wp = &state->plan.waypoints[i];
    IrBlockedLeg blocked;
    const NavResult res = nav_route_append_pair(
        &state->map, cur_floor, cur_x, cur_y, wp->floor_id, wp->x, wp->y,
        radius, i, route, &blocked);
    if (res != NAV_OK) {
      route->result = res;
      route->valid = route->leg_count > 0;
      route->reachable = false;
      return;
    }
    cur_floor = wp->floor_id;
    cur_x = wp->x;
    cur_y = wp->y;
  }
  route->result = NAV_OK;
  route->valid = route->leg_count > 0;
  route->reachable = route->valid && route->blocked_count == 0;
}

int32_t plan_mode_add_waypoint_world(struct AppState* state, uint8_t floor_id,
                                     float world_x, float world_y) {
  if (state == NULL || !state->map_loaded ||
      state->plan.waypoint_count >= IR_NAV_MAX_WAYPOINTS ||
      floor_id >= state->map.floor_count) {
    return -1;
  }
  float cx = world_x;
  float cy = world_y;
  const float radius = state->player.radius > 0.0f ? state->player.radius
                                                   : IR_PLAYER_RADIUS;
  if (!nav_find_triangle(&state->map, floor_id, world_x, world_y, radius,
                         NULL, &cx, &cy)) {
    return -1;
  }
  const int32_t index = state->plan.waypoint_count;
  IrWaypoint* wp = &state->plan.waypoints[index];
  wp->floor_id = floor_id;
  wp->x = cx;
  wp->y = cy;
  wp->completed = false;
  state->plan.waypoint_count += 1;
  plan_mode_rebuild_route(state);
  return index;
}

bool plan_mode_move_waypoint(struct AppState* state, int32_t index,
                             float world_x, float world_y) {
  if (state == NULL || !state->map_loaded ||
      index < 0 || index >= state->plan.waypoint_count) {
    return false;
  }
  IrWaypoint* wp = &state->plan.waypoints[index];
  const uint8_t floor_id = state->active_floor;
  if (floor_id >= state->map.floor_count) {
    return false;
  }
  float cx = world_x;
  float cy = world_y;
  const float radius = state->player.radius > 0.0f ? state->player.radius
                                                   : IR_PLAYER_RADIUS;
  if (!nav_find_triangle(&state->map, floor_id, world_x, world_y, radius,
                         NULL, &cx, &cy)) {
    return false;
  }
  if (fabsf(wp->x - cx) <= 1.0e-4f && fabsf(wp->y - cy) <= 1.0e-4f &&
      wp->floor_id == floor_id) {
    return false;
  }
  wp->floor_id = floor_id;
  wp->x = cx;
  wp->y = cy;
  plan_mode_rebuild_route(state);
  return true;
}

void plan_mode_delete_waypoint(struct AppState* state, int32_t index) {
  if (state == NULL || index < 0 || index >= state->plan.waypoint_count) {
    return;
  }
  for (int32_t i = index; i + 1 < state->plan.waypoint_count; ++i) {
    state->plan.waypoints[i] = state->plan.waypoints[i + 1];
  }
  state->plan.waypoint_count -= 1;
  if (state->plan.drag_index >= state->plan.waypoint_count) {
    state->plan.drag_index = -1;
    state->plan.dragging = false;
  } else if (state->plan.drag_index > index) {
    state->plan.drag_index -= 1;
  }
  state->plan.hover_index = -1;
  plan_mode_rebuild_route(state);
}

void plan_mode_clear_waypoints(struct AppState* state) {
  if (state == NULL) {
    return;
  }
  state->plan.waypoint_count = 0;
  state->plan.drag_index = -1;
  state->plan.hover_index = -1;
  state->plan.dragging = false;
  player_auto_cancel(&state->player);
  plan_mode_rebuild_route(state);
}

void plan_mode_mark_completed(struct AppState* state, int32_t waypoint_index) {
  if (state == NULL || waypoint_index < 0 ||
      waypoint_index >= state->plan.waypoint_count) {
    return;
  }
  state->plan.waypoints[waypoint_index].completed = true;
}

int32_t plan_mode_pick_waypoint_screen(const struct AppState* state,
                                       float logical_x, float logical_y) {
  if (state == NULL || !state->map_loaded) {
    return -1;
  }
  const float max_d2 = IR_WAYPOINT_HIT_RADIUS * IR_WAYPOINT_HIT_RADIUS;
  float ppw = state->camera.base_zoom * state->camera.zoom_factor;
  if (!(ppw > 1.0e-9f)) {
    ppw = 1.0e-9f;
  }
  const float half_w = state->camera.viewport_w * 0.5f;
  const float half_h = state->camera.viewport_h * 0.5f;
  float best_d2 = max_d2;
  int32_t best = -1;
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    const IrWaypoint* wp = &state->plan.waypoints[i];
    if (wp->floor_id != state->active_floor) {
      continue;
    }
    const float sx = half_w + (wp->x - state->camera.center_x) * ppw;
    const float sy = half_h + (wp->y - state->camera.center_y) * ppw;
    const float dx = sx - logical_x;
    const float dy = sy - logical_y;
    const float d2 = dx * dx + dy * dy;
    if (d2 <= best_d2) {
      best_d2 = d2;
      best = i;
    }
  }
  return best;
}

int32_t plan_mode_floor_waypoint_count(const struct AppState* state,
                                       uint8_t floor_id) {
  if (state == NULL) {
    return 0;
  }
  int32_t count = 0;
  for (int32_t i = 0; i < state->plan.waypoint_count; ++i) {
    if (state->plan.waypoints[i].floor_id == floor_id) {
      count += 1;
    }
  }
  return count;
}

bool plan_mode_route_blocked(const struct AppState* state) {
  if (state == NULL) {
    return false;
  }
  if (state->plan.waypoint_count > 0 &&
      (!state->route.reachable || state->route.blocked_count > 0)) {
    return true;
  }
  return false;
}

bool plan_mode_can_start(const struct AppState* state) {
  if (state == NULL || !state->map_loaded) {
    return false;
  }
  if (state->plan.waypoint_count <= 0) {
    return false;
  }
  return state->route.reachable && state->route.leg_count > 0 &&
         state->route.blocked_count == 0;
}

bool plan_mode_try_start_navigation(struct AppState* state) {
  if (!plan_mode_can_start(state)) {
    return false;
  }
  state->mode = IR_MODE_PLAY;
  state->sim_accumulator = 0.0f;
  player_auto_start(&state->player, &state->route);
  return true;
}
