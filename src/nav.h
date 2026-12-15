#ifndef IR_NAV_H
#define IR_NAV_H

#include <stdbool.h>
#include <stdint.h>

#include "map_types.h"
#include "math2d.h"

/*
  Milestone 6 multi-floor navigation.

  All temporary A* buffers live in pre-allocated static arrays sized to
  IR_MAX_NAV_TRIS (8192). A generation counter makes each query reset O(1) and
  pathfinding performs zero heap allocations.
*/

#define IR_NAV_MAX_TRIS IR_MAX_NAV_TRIS
#define IR_NAV_MAX_WAYPOINTS 32
#define IR_ROUTE_MAX_LEGS 128
#define IR_ROUTE_MAX_RAW_POINTS 8192
#define IR_ROUTE_MAX_SMOOTH_POINTS 32768
#define IR_NAV_CLAMP_TOLERANCE_FACTOR 8.0f

typedef enum NavResult {
  NAV_OK = 0,
  NAV_UNREACHABLE = 1,
  NAV_INVALID_POINT = 2
} NavResult;

typedef enum IrRouteTransitionKind {
  IR_ROUTE_TRANS_NONE = 0,
  IR_ROUTE_TRANS_STAIR = 1,
  IR_ROUTE_TRANS_PORTAL = 2
} IrRouteTransitionKind;

typedef struct IrRoutePoint {
  float x;
  float y;
} IrRoutePoint;

typedef struct IrRouteLeg {
  uint8_t floor_id;
  uint8_t target_floor_id;
  uint8_t transition_kind;   /* IrRouteTransitionKind */
  uint8_t reserved_u8;
  uint16_t transition_id;    /* stair id or portal id, 0xFFFF if none */
  uint16_t raw_offset;
  uint16_t raw_count;
  uint16_t smooth_offset;
  uint16_t smooth_count;
  float landing_x;
  float landing_y;
  float approach_x;
  float approach_y;
  float trigger_x;
  float trigger_y;
  float length;
  int32_t waypoint_index;    /* >= 0 when this leg ends at that waypoint */
  bool ends_at_waypoint;
  bool pad_bool[3];
} IrRouteLeg;

typedef struct IrBlockedLeg {
  bool valid;
  uint8_t from_floor;
  uint8_t to_floor;
  int32_t waypoint_index;
  float x0;
  float y0;
  float x1;
  float y1;
} IrBlockedLeg;

typedef struct IrRoute {
  IrRouteLeg legs[IR_ROUTE_MAX_LEGS];
  int32_t leg_count;
  IrRoutePoint raw[IR_ROUTE_MAX_RAW_POINTS];
  int32_t raw_count;
  IrRoutePoint smooth[IR_ROUTE_MAX_SMOOTH_POINTS];
  int32_t smooth_count;
  IrBlockedLeg blocked[IR_NAV_MAX_WAYPOINTS];
  int32_t blocked_count;
  bool valid;
  bool reachable;
  NavResult result;
} IrRoute;

/*
  Point-in-NavMesh lookup on floor_id. The containing triangle is found by
  barycentric coordinates. If the point is slightly outside the walkable mesh
  (or its radius overlaps a wall/shutter/Red door), the nearest clear walkable
  point within a reasonable tolerance is returned and clamped. Returns false
  for points far outside the map.
*/
bool nav_find_triangle(const IrMap* map, uint8_t floor_id,
                       float x, float y, float radius,
                       int32_t* out_tri, float* out_x, float* out_y);

void nav_route_reset(IrRoute* route);

/*
  Build a complete route from start to goal across any number of floors.
  Resets route first. Returns NAV_OK / NAV_UNREACHABLE / NAV_INVALID_POINT.
*/
NavResult nav_route_build_single(const IrMap* map,
                                 uint8_t start_floor, float start_x, float start_y,
                                 uint8_t goal_floor, float goal_x, float goal_y,
                                 float player_radius, IrRoute* route);

/*
  Append one waypoint-pair route to an existing IrRoute without resetting it.
  On failure the partial legs appended by this call are rolled back and the
  disconnected endpoints are reported in *out_blocked (when non-null).
*/
NavResult nav_route_append_pair(const IrMap* map,
                                uint8_t start_floor, float start_x, float start_y,
                                uint8_t goal_floor, float goal_x, float goal_y,
                                float player_radius, int32_t waypoint_index,
                                IrRoute* route, IrBlockedLeg* out_blocked);

/*
  Multi-floor A* corridor query (exposed for tests/diagnostics). Returns the
  result code; corridor triangles and crossed edge indices are stored in the
  internal context and accessible through nav_debug_corridor().
*/
NavResult nav_astar_query(const IrMap* map,
                          uint8_t start_floor, float start_x, float start_y,
                          uint8_t goal_floor, float goal_x, float goal_y,
                          float player_radius);
int32_t nav_debug_corridor_count(void);
int32_t nav_debug_corridor_tri(int32_t index);
int8_t nav_debug_corridor_edge(int32_t index);

#endif
