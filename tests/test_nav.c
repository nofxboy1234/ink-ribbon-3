#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "camera.h"
#include "collision.h"
#include "app_state.h"
#include "map_io.h"
#include "map_types.h"
#include "math2d.h"
#include "nav.h"
#include "plan_mode.h"
#include "player.h"

#define CHECK(condition)                                                     \
  do {                                                                       \
    if (!(condition)) {                                                      \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);            \
      g_failures += 1;                                                       \
      return;                                                                \
    }                                                                        \
  } while (0)

#define TEST_DT (1.0f / 120.0f)

static int g_failures = 0;
static IrMap g_map;
static uint8_t g_saved_door_colors[IR_MAX_DOORS];
static uint32_t g_saved_door_count = 0u;

/* Camera unit test stubs the one sokol_app query used during camera_init. */
float sapp_dpi_scale(void);
float sapp_dpi_scale(void) { return 1.0f; }

typedef struct RoomPoint {
  uint8_t floor_id;
  float x;
  float y;
  char name[64];
} RoomPoint;

static bool load_real_map(void) {
  static const char* const candidates[] = {
    "data/care_center.irmap",
    "../data/care_center.irmap",
  };
  for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
    if (ir_map_load(&g_map, candidates[i])) {
      return true;
    }
  }
  return false;
}

static bool label_matches_flat(const char* a, const char* b) {
  while (*a != '\0' && *b != '\0') {
    const char ca = (*a == '\n' || *a == '\r') ? ' ' : *a;
    const char cb = (*b == '\n' || *b == '\r') ? ' ' : *b;
    if (ca != cb) {
      return false;
    }
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

static bool find_room_point(const char* label, uint8_t floor_id,
                            RoomPoint* out) {
  float lx = 0.0f;
  float ly = 0.0f;
  bool found_label = false;
  for (uint32_t i = 0; i < g_map.label_count; ++i) {
    const IrLabel* lab = &g_map.labels[i];
    if (lab->floor_id != floor_id) {
      continue;
    }
    const char* text = g_map.string_table + lab->text_offset;
    if (label_matches_flat(text, label)) {
      lx = lab->x;
      ly = lab->y;
      found_label = true;
      break;
    }
  }
  if (!found_label) {
    return false;
  }
  float best_d2 = 1.0e30f;
  bool found = false;
  for (uint32_t i = 0; i < g_map.nav_tri_count; ++i) {
    const IrNavTri* tri = &g_map.nav_tris[i];
    if (tri->floor_id != floor_id) {
      continue;
    }
    const float cx = (g_map.nav_verts[tri->v[0]].x +
                      g_map.nav_verts[tri->v[1]].x +
                      g_map.nav_verts[tri->v[2]].x) / 3.0f;
    const float cy = (g_map.nav_verts[tri->v[0]].y +
                      g_map.nav_verts[tri->v[1]].y +
                      g_map.nav_verts[tri->v[2]].y) / 3.0f;
    if (!collision_circle_clear(&g_map, floor_id, cx, cy, IR_PLAYER_RADIUS,
                                0.10f)) {
      continue;
    }
    const float dx = cx - lx;
    const float dy = cy - ly;
    const float d2 = dx * dx + dy * dy;
    if (d2 < best_d2) {
      best_d2 = d2;
      out->x = cx;
      out->y = cy;
      found = true;
    }
  }
  if (!found) {
    float cx = lx;
    float cy = ly;
    if (!nav_find_triangle(&g_map, floor_id, lx, ly, IR_PLAYER_RADIUS,
                           NULL, &cx, &cy)) {
      return false;
    }
    out->x = cx;
    out->y = cy;
    found = true;
  }
  out->floor_id = floor_id;
  strncpy(out->name, label, sizeof(out->name) - 1);
  out->name[sizeof(out->name) - 1] = '\0';
  return found;
}

static bool find_any_floor_point(uint8_t floor_id, RoomPoint* out) {
  for (uint32_t i = 0; i < g_map.nav_tri_count; ++i) {
    const IrNavTri* tri = &g_map.nav_tris[i];
    if (tri->floor_id != floor_id) {
      continue;
    }
    const float cx = (g_map.nav_verts[tri->v[0]].x +
                      g_map.nav_verts[tri->v[1]].x +
                      g_map.nav_verts[tri->v[2]].x) / 3.0f;
    const float cy = (g_map.nav_verts[tri->v[0]].y +
                      g_map.nav_verts[tri->v[1]].y +
                      g_map.nav_verts[tri->v[2]].y) / 3.0f;
    if (collision_circle_clear(&g_map, floor_id, cx, cy, IR_PLAYER_RADIUS,
                               0.10f)) {
      out->floor_id = floor_id;
      out->x = cx;
      out->y = cy;
      strncpy(out->name, "floor-point", sizeof(out->name) - 1);
      out->name[sizeof(out->name) - 1] = '\0';
      return true;
    }
  }
  return false;
}

static bool route_points_clear(const IrRoute* route, float extra_margin,
                               const char* what) {
  for (int32_t li = 0; li < route->leg_count; ++li) {
    const IrRouteLeg* leg = &route->legs[li];
    for (int32_t i = 0; i < leg->smooth_count; ++i) {
      const IrRoutePoint* p =
          &route->smooth[leg->smooth_offset + i];
      if (!collision_circle_clear(&g_map, leg->floor_id, p->x, p->y,
                                  IR_PLAYER_RADIUS,
                                  IR_PLAYER_RADIUS * 0.02f + extra_margin)) {
        printf("clearance failed %s leg %d floor %u point %d (%.2f,%.2f)\n",
               what, (int)li, (unsigned)leg->floor_id, (int)i,
               (double)p->x, (double)p->y);
        return false;
      }
    }
  }
  return true;
}

static bool route_spacing_ok(const IrRoute* route) {
  const float ds = 0.30f * IR_PLAYER_RADIUS;
  const float max_gap = IR_PLAYER_RADIUS * 5.0f;
  for (int32_t li = 0; li < route->leg_count; ++li) {
    const IrRouteLeg* leg = &route->legs[li];
    if (leg->smooth_count <= 1) {
      continue;
    }
    for (int32_t i = 1; i < leg->smooth_count; ++i) {
      const IrRoutePoint a = route->smooth[leg->smooth_offset + i - 1];
      const IrRoutePoint b = route->smooth[leg->smooth_offset + i];
      const float d = hypotf(b.x - a.x, b.y - a.y);
      if (d > max_gap) {
        printf("spacing %.3f > %.3f (ds %.3f) leg %d point %d\n", (double)d,
               (double)max_gap, (double)ds, (int)li, (int)i);
        return false;
      }
    }
  }
  return true;
}

static void print_route(const IrRoute* route, const char* name) {
  printf("route %s: result=%d legs=%d raw=%d smooth=%d blocked=%d\n",
         name, (int)route->result, (int)route->leg_count,
         (int)route->raw_count, (int)route->smooth_count,
         (int)route->blocked_count);
  for (int32_t i = 0; i < route->leg_count; ++i) {
    const IrRouteLeg* leg = &route->legs[i];
    printf("  leg %d floor %u -> %u kind %u id %u smooth %u len %.1f\n",
           (int)i, (unsigned)leg->floor_id,
           (unsigned)leg->target_floor_id, (unsigned)leg->transition_kind,
           (unsigned)leg->transition_id, (unsigned)leg->smooth_count,
           (double)leg->length);
  }
}

static bool build_pair_route(const RoomPoint* from, const RoomPoint* to,
                             IrRoute* route) {
  const NavResult res = nav_route_build_single(
      &g_map, from->floor_id, from->x, from->y, to->floor_id, to->x, to->y,
      IR_PLAYER_RADIUS, route);
  if (res != NAV_OK) {
    printf("build failed %s -> %s: result=%d\n", from->name, to->name,
           (int)res);
    print_route(route, "failed");
    return false;
  }
  if (!route_points_clear(route, 0.0f, "multi-floor")) {
    return false;
  }
  if (!route_spacing_ok(route)) {
    return false;
  }
  return true;
}

static void test_multifloor_routes(void) {
  RoomPoint f1_hall;
  RoomPoint f2_chair;
  RoomPoint f3_nw;
  RoomPoint f1_rehab;
  RoomPoint f2_gallery;
  CHECK(find_room_point("Central Hall", 0u, &f1_hall));
  CHECK(find_room_point("Chairman's Office", 1u, &f2_chair));
  CHECK(find_any_floor_point(2u, &f3_nw));
  CHECK(find_room_point("Rehabilitation Ward", 0u, &f1_rehab));
  CHECK(find_room_point("Gallery", 1u, &f2_gallery));

  IrRoute route;
  int stair_count = 0;
  int portal_count = 0;
  const RoomPoint* pairs[][2] = {
    { &f1_hall, &f2_chair },
    { &f2_chair, &f3_nw },
    { &f3_nw, &f1_hall },
    { &f1_rehab, &f2_gallery },
    { &f2_gallery, &f3_nw },
    { &f1_hall, &f1_rehab },
  };
  for (size_t p = 0; p < sizeof(pairs) / sizeof(pairs[0]); ++p) {
    CHECK(build_pair_route(pairs[p][0], pairs[p][1], &route));
    CHECK(route.leg_count > 0);
    CHECK(route.raw_count > 0);
    CHECK(route.smooth_count > 0);
    for (int32_t i = 0; i < route.leg_count; ++i) {
      const IrRouteLeg* leg = &route.legs[i];
      if (leg->transition_kind == IR_ROUTE_TRANS_STAIR) {
        stair_count += 1;
      } else if (leg->transition_kind == IR_ROUTE_TRANS_PORTAL) {
        portal_count += 1;
      }
    }
    if (p == 0 || p == 1) {
      CHECK(stair_count > 0);
    }
  }
  printf("multi-floor transitions: stairs %d portals %d\n",
         stair_count, portal_count);
  CHECK(stair_count > 0);
  CHECK(portal_count == 0);
}

static float point_segment_distance(float px, float py, float ax, float ay,
                                    float bx, float by) {
  return sqrtf(ir_point_segment_dist2(ir_v2(px, py), ir_v2(ax, ay),
                                      ir_v2(bx, by)));
}

static void test_shutter_barriers(void) {
  CHECK(g_map.shutter_count >= 2u);
  RoomPoint f1_hall;
  RoomPoint f1_rehab;
  RoomPoint f1_garage;
  CHECK(find_room_point("Central Hall", 0u, &f1_hall));
  CHECK(find_room_point("Rehabilitation Ward", 0u, &f1_rehab));
  CHECK(find_room_point("Garage", 0u, &f1_garage));
  RoomPoint f2_hall;
  RoomPoint f2_chair;
  CHECK(find_room_point("Central Hall", 1u, &f2_hall));
  CHECK(find_room_point("Chairman's Office", 1u, &f2_chair));
  const RoomPoint* pairs[][2] = {
    { &f1_hall, &f1_rehab },
    { &f1_hall, &f1_garage },
    { &f2_hall, &f2_chair },
  };
  IrRoute route;
  for (size_t p = 0; p < sizeof(pairs) / sizeof(pairs[0]); ++p) {
    const NavResult res = nav_route_build_single(
        &g_map, pairs[p][0]->floor_id, pairs[p][0]->x, pairs[p][0]->y,
        pairs[p][1]->floor_id, pairs[p][1]->x, pairs[p][1]->y,
        IR_PLAYER_RADIUS, &route);
    if (res != NAV_OK) {
      continue;
    }
    for (int32_t li = 0; li < route.leg_count; ++li) {
      const IrRouteLeg* leg = &route.legs[li];
      for (uint32_t si = 0; si < g_map.shutter_count; ++si) {
        const IrShutter* sh = &g_map.shutters[si];
        if (sh->floor_id != leg->floor_id) {
          continue;
        }
        for (int32_t i = 0; i < leg->smooth_count; ++i) {
          const IrRoutePoint* pt = &route.smooth[leg->smooth_offset + i];
          const float d = point_segment_distance(pt->x, pt->y, sh->x0, sh->y0,
                                                 sh->x1, sh->y1);
          CHECK(d >= IR_PLAYER_RADIUS);
        }
      }
    }
  }
}

static bool segments_intersect(float ax, float ay, float bx, float by,
                               float cx, float cy, float dx, float dy) {
  const float d1 = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  const float d2 = (bx - ax) * (dy - ay) - (by - ay) * (dx - ax);
  const float d3 = (dx - cx) * (ay - cy) - (dy - cy) * (ax - cx);
  const float d4 = (dx - cx) * (by - cy) - (dy - cy) * (bx - cx);
  return ((d1 > 0.0f && d2 < 0.0f) || (d1 < 0.0f && d2 > 0.0f)) &&
         ((d3 > 0.0f && d4 < 0.0f) || (d3 < 0.0f && d4 > 0.0f));
}

static bool route_crosses_door(const IrRoute* route, uint32_t door_index) {
  const IrDoor* door = &g_map.doors[door_index];
  for (int32_t li = 0; li < route->leg_count; ++li) {
    const IrRouteLeg* leg = &route->legs[li];
    if (leg->floor_id != door->floor_id) {
      continue;
    }
    for (int32_t i = 1; i < leg->smooth_count; ++i) {
      const IrRoutePoint a = route->smooth[leg->smooth_offset + i - 1];
      const IrRoutePoint b = route->smooth[leg->smooth_offset + i];
      if (segments_intersect(a.x, a.y, b.x, b.y, door->x0, door->y0,
                             door->x1, door->y1)) {
        return true;
      }
    }
  }
  return false;
}

static void test_red_door_reroute(void) {
  RoomPoint f1_hall;
  RoomPoint f1_kitchen;
  CHECK(find_room_point("Central Hall", 0u, &f1_hall));
  CHECK(find_room_point("Kitchen", 0u, &f1_kitchen));
  IrRoute base;
  CHECK(build_pair_route(&f1_hall, &f1_kitchen, &base));
  int reroutes = 0;
  for (uint32_t di = 0; di < g_map.door_count; ++di) {
    if (g_map.doors[di].floor_id != 0u) {
      continue;
    }
    if (!route_crosses_door(&base, di)) {
      continue;
    }
    const uint8_t saved = g_map.doors[di].color;
    g_map.doors[di].color = DOOR_RED;
    IrRoute alternate;
    const NavResult res = nav_route_build_single(
        &g_map, f1_hall.floor_id, f1_hall.x, f1_hall.y,
        f1_kitchen.floor_id, f1_kitchen.x, f1_kitchen.y,
        IR_PLAYER_RADIUS, &alternate);
    bool good = (res == NAV_OK);
    if (res == NAV_OK) {
      if (!route_points_clear(&alternate, 0.0f, "red-door reroute")) {
        good = false;
      }
      if (!route_spacing_ok(&alternate)) {
        good = false;
      }
    }
    g_map.doors[di].color = saved;
    if (good) {
      reroutes += 1;
    }
  }
  printf("red-door alternate reroutes found: %d\n", reroutes);
  CHECK(reroutes > 0);

  /* Cold Storage (1F) is a dead-end room reached through a single door;
     turning that door Red isolates the room from the rest of the care center. */
  RoomPoint f1_cold;
  RoomPoint f1_hall2;
  CHECK(find_room_point("Cold Storage", 0u, &f1_cold));
  CHECK(find_room_point("Central Hall", 0u, &f1_hall2));
  IrRoute cold_route;
  CHECK(nav_route_build_single(&g_map, f1_cold.floor_id,
                               f1_cold.x, f1_cold.y,
                               f1_hall2.floor_id, f1_hall2.x,
                               f1_hall2.y, IR_PLAYER_RADIUS,
                               &cold_route) == NAV_OK);
  uint32_t cold_door = 0u;
  bool found_cold_door = false;
  for (uint32_t di = 0; di < g_map.door_count; ++di) {
    if (g_map.doors[di].floor_id == 0u && route_crosses_door(&cold_route, di)) {
      const uint8_t saved = g_map.doors[di].color;
      g_map.doors[di].color = DOOR_RED;
      IrRoute test_r;
      const NavResult isolated = nav_route_build_single(
          &g_map, f1_cold.floor_id, f1_cold.x, f1_cold.y,
          f1_hall2.floor_id, f1_hall2.x, f1_hall2.y, IR_PLAYER_RADIUS,
          &test_r);
      g_map.doors[di].color = saved;
      if (isolated == NAV_UNREACHABLE) {
        cold_door = di;
        found_cold_door = true;
        break;
      }
    }
  }
  (void)cold_door;
  CHECK(found_cold_door);
}

static void test_invalid_points(void) {
  int32_t tri = 0;
  float x = 0.0f;
  float y = 0.0f;
  CHECK(!nav_find_triangle(&g_map, 0u, -5000.0f, -5000.0f,
                           IR_PLAYER_RADIUS, &tri, &x, &y));
  CHECK(!nav_find_triangle(&g_map, 9u, 1000.0f, 700.0f,
                           IR_PLAYER_RADIUS, &tri, &x, &y));
  RoomPoint f1_hall;
  CHECK(find_room_point("Central Hall", 0u, &f1_hall));
  IrRoute route;
  CHECK(nav_route_build_single(&g_map, 0u, -5000.0f, -5000.0f, 0u,
                               f1_hall.x, f1_hall.y, IR_PLAYER_RADIUS,
                               &route) == NAV_INVALID_POINT);
}

static bool build_multi_waypoint_route(const RoomPoint* start,
                                       const RoomPoint* waypoints,
                                       int waypoint_count, IrRoute* route) {
  nav_route_reset(route);
  uint8_t cur_floor = start->floor_id;
  float cur_x = start->x;
  float cur_y = start->y;
  for (int i = 0; i < waypoint_count; ++i) {
    IrBlockedLeg blocked;
    const NavResult res = nav_route_append_pair(
        &g_map, cur_floor, cur_x, cur_y, waypoints[i].floor_id,
        waypoints[i].x, waypoints[i].y, IR_PLAYER_RADIUS, i, route, &blocked);
    if (res != NAV_OK) {
      return false;
    }
    cur_floor = waypoints[i].floor_id;
    cur_x = waypoints[i].x;
    cur_y = waypoints[i].y;
  }
  route->result = NAV_OK;
  route->valid = route->leg_count > 0;
  route->reachable = route->valid && route->blocked_count == 0;
  return route->reachable;
}

static bool player_clearance_ok(const IrPlayer* p) {
  return collision_circle_clear(&g_map, p->floor_id, p->x, p->y,
                                p->radius, -0.35f);
}

static void test_pure_pursuit_multifloor(void) {
  RoomPoint start;
  RoomPoint wps[3];
  CHECK(find_room_point("Central Hall", 0u, &start));
  CHECK(find_room_point("Chairman's Office", 1u, &wps[0]));
  CHECK(find_any_floor_point(2u, &wps[1]));
  CHECK(find_room_point("East Wing Lobby", 0u, &wps[2]));
  IrRoute route;
  CHECK(build_multi_waypoint_route(&start, wps, 3, &route));
  CHECK(route_points_clear(&route, 0.0f, "autonav route"));
  IrPlayer p;
  memset(&p, 0, sizeof(p));
  p.x = start.x;
  p.y = start.y;
  p.floor_id = start.floor_id;
  p.radius = IR_PLAYER_RADIUS;
  p.last_portal_id = -1;
  player_auto_start(&p, &route);
  CHECK(p.auto_nav);

  bool reached[3] = { false, false, false };
  float arrival_dist[3] = { 0.0f, 0.0f, 0.0f };
  bool saw_floor_change = false;
  bool finish_seen = false;
  int tick = 0;
  const int max_ticks = 120 * 240;
  while (p.auto_nav && tick < max_ticks) {
    bool changed = false;
    bool finished = false;
    player_update_auto(&p, &g_map, &route, TEST_DT, &changed, &finished);
    if (changed) {
      saw_floor_change = true;
    }
    if (p.auto_last_waypoint >= 0 && p.auto_last_waypoint < 3) {
      const int idx = p.auto_last_waypoint;
      const float d = hypotf(p.x - wps[idx].x, p.y - wps[idx].y);
      reached[idx] = true;
      arrival_dist[idx] = d;
      p.auto_last_waypoint = -1;
    }
    if (finished) {
      finish_seen = true;
      CHECK(!p.auto_nav);
    }
    if (!player_clearance_ok(&p)) {
      printf("autonav collision tick %d floor %u pos (%.2f,%.2f)\n", tick,
             (unsigned)p.floor_id, (double)p.x, (double)p.y);
      CHECK(false);
    }
    tick += 1;
  }
  printf("autonav ticks %d floor %u pos (%.2f,%.2f) auto=%d\n", tick,
         (unsigned)p.floor_id, (double)p.x, (double)p.y, (int)p.auto_nav);
  for (int i = 0; i < 3; ++i) {
    printf("waypoint %d reached=%d dist=%.2f floor target=%u\n", i,
           (int)reached[i], (double)arrival_dist[i],
           (unsigned)wps[i].floor_id);
  }
  CHECK(tick < max_ticks);
  CHECK(!p.auto_nav);
  CHECK(finish_seen);
  CHECK(saw_floor_change);
  CHECK(reached[0] && reached[1] && reached[2]);
  CHECK(arrival_dist[0] <= 6.0f);
  CHECK(arrival_dist[1] <= 6.0f);
  CHECK(arrival_dist[2] <= 6.0f);
  CHECK(p.floor_id == wps[2].floor_id);
  CHECK(player_clearance_ok(&p));
}

static AppState g_test_app;

static void test_auto_completion_and_cancel(void) {
  RoomPoint start;
  RoomPoint goal;
  RoomPoint goal2;
  CHECK(find_room_point("Central Hall", 0u, &start));
  CHECK(find_room_point("East Wing Lobby", 0u, &goal));
  CHECK(find_room_point("Chairman's Office", 1u, &goal2));

  /* Completion at the final waypoint sets the explicit completion signal. */
  memset(&g_test_app, 0, sizeof(g_test_app));
  CHECK(nav_route_build_single(&g_map, start.floor_id, start.x, start.y,
                               goal.floor_id, goal.x, goal.y,
                               IR_PLAYER_RADIUS, &g_test_app.route) == NAV_OK);
  g_test_app.plan.waypoint_count = 1;
  g_test_app.plan.waypoints[0].floor_id = goal.floor_id;
  g_test_app.plan.waypoints[0].x = goal.x;
  g_test_app.plan.waypoints[0].y = goal.y;
  g_test_app.plan.waypoints[0].completed = false;
  g_test_app.plan.dragging = true;
  g_test_app.plan.drag_index = 0;
  g_test_app.plan.hover_index = 0;
  g_test_app.player.x = start.x;
  g_test_app.player.y = start.y;
  g_test_app.player.floor_id = start.floor_id;
  g_test_app.player.radius = IR_PLAYER_RADIUS;
  g_test_app.player.last_portal_id = -1;
  player_auto_start(&g_test_app.player, &g_test_app.route);
  CHECK(g_test_app.player.auto_nav);
  bool completed = false;
  int tick = 0;
  const int max_ticks = 120 * 60;
  while (g_test_app.player.auto_nav && tick < max_ticks) {
    bool changed = false;
    bool finished = false;
    player_update_auto(&g_test_app.player, &g_map, &g_test_app.route,
                       TEST_DT, &changed, &finished);
    if (finished) {
      completed = true;
      plan_mode_clear_waypoints(&g_test_app);
      break;
    }
    tick += 1;
  }
  CHECK(tick < max_ticks);
  CHECK(completed);
  CHECK(!g_test_app.player.auto_nav);
  CHECK(g_test_app.plan.waypoint_count == 0);
  CHECK(g_test_app.plan.dragging == false);
  CHECK(g_test_app.plan.drag_index == -1);
  CHECK(g_test_app.plan.hover_index == -1);
  CHECK(g_test_app.route.leg_count == 0);
  CHECK(!g_test_app.route.valid);

  /* Canceling mid-route never fires the completion signal or clears state. */
  memset(&g_test_app, 0, sizeof(g_test_app));
  CHECK(nav_route_build_single(&g_map, start.floor_id, start.x, start.y,
                               goal2.floor_id, goal2.x, goal2.y,
                               IR_PLAYER_RADIUS, &g_test_app.route) == NAV_OK);
  g_test_app.plan.waypoint_count = 1;
  g_test_app.plan.waypoints[0].floor_id = goal2.floor_id;
  g_test_app.plan.waypoints[0].x = goal2.x;
  g_test_app.plan.waypoints[0].y = goal2.y;
  g_test_app.player.x = start.x;
  g_test_app.player.y = start.y;
  g_test_app.player.floor_id = start.floor_id;
  g_test_app.player.radius = IR_PLAYER_RADIUS;
  g_test_app.player.last_portal_id = -1;
  player_auto_start(&g_test_app.player, &g_test_app.route);
  CHECK(g_test_app.player.auto_nav);
  bool cancel_finished = false;
  for (int i = 0; i < 30; ++i) {
    bool changed = false;
    bool finished = false;
    player_update_auto(&g_test_app.player, &g_map, &g_test_app.route,
                       TEST_DT, &changed, &finished);
    CHECK(!finished);
  }
  CHECK(g_test_app.player.auto_nav);
  player_auto_cancel(&g_test_app.player);
  CHECK(!g_test_app.player.auto_nav);
  bool post_cancel_finished = false;
  bool changed = false;
  player_update_auto(&g_test_app.player, &g_map, &g_test_app.route,
                     TEST_DT, &changed, &post_cancel_finished);
  CHECK(!cancel_finished);
  CHECK(!post_cancel_finished);
  CHECK(g_test_app.plan.waypoint_count == 1);
  CHECK(g_test_app.route.leg_count > 0);
  CHECK(g_test_app.route.valid);
}

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint32_t next_random_u32(void) {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 7;
  g_rng ^= g_rng << 17;
  return (uint32_t)(g_rng >> 32);
}

typedef struct CandidatePoint {
  uint8_t floor_id;
  float x;
  float y;
} CandidatePoint;

static int collect_candidates(CandidatePoint* out, int max_out) {
  int count = 0;
  for (uint32_t i = 0; i < g_map.nav_tri_count && count < max_out; ++i) {
    const IrNavTri* tri = &g_map.nav_tris[i];
    const float cx = (g_map.nav_verts[tri->v[0]].x +
                      g_map.nav_verts[tri->v[1]].x +
                      g_map.nav_verts[tri->v[2]].x) / 3.0f;
    const float cy = (g_map.nav_verts[tri->v[0]].y +
                      g_map.nav_verts[tri->v[1]].y +
                      g_map.nav_verts[tri->v[2]].y) / 3.0f;
    if (!collision_circle_clear(&g_map, tri->floor_id, cx, cy,
                                IR_PLAYER_RADIUS, 0.10f)) {
      continue;
    }
    out[count].floor_id = tri->floor_id;
    out[count].x = cx;
    out[count].y = cy;
    count += 1;
  }
  return count;
}

static void test_randomized_queries(void) {
  static CandidatePoint candidates[4096];
  const int candidate_count = collect_candidates(candidates, 4096);
  CHECK(candidate_count > 100);
  IrRoute route;
  int ok = 0;
  int stairs = 0;
  int portals = 0;
  for (int q = 0; q < 1000; ++q) {
    const CandidatePoint* a = &candidates[next_random_u32() %
                                          (uint32_t)candidate_count];
    const CandidatePoint* b = &candidates[next_random_u32() %
                                          (uint32_t)candidate_count];
    const NavResult res = nav_route_build_single(
        &g_map, a->floor_id, a->x, a->y, b->floor_id, b->x, b->y,
        IR_PLAYER_RADIUS, &route);
    if (res != NAV_OK) {
      printf("random query %d failed: result %d floor %u->%u\n", q,
             (int)res, (unsigned)a->floor_id, (unsigned)b->floor_id);
      CHECK(false);
    }
    ok += 1;
    if (!route_points_clear(&route, 0.0f, "random")) {
      printf("random query %d clearance failure\n", q);
      CHECK(false);
    }
    if (!route_spacing_ok(&route)) {
      printf("random query %d spacing failure\n", q);
      CHECK(false);
    }
    for (int32_t li = 0; li < route.leg_count; ++li) {
      if (route.legs[li].transition_kind == IR_ROUTE_TRANS_STAIR) {
        stairs += 1;
      } else if (route.legs[li].transition_kind == IR_ROUTE_TRANS_PORTAL) {
        portals += 1;
      }
    }
  }
  printf("randomized queries OK %d/1000 (stair legs %d, portal legs %d)\n",
         ok, stairs, portals);
  CHECK(ok == 1000);
}

static void test_plan_state_helpers(void) {
  IrPlanState plan;
  plan_mode_reset(&plan);
  CHECK(plan.waypoint_count == 0);
  CHECK(plan.drag_index == -1);
  CHECK(plan.hover_index == -1);
}

static void verify_initial_door_states(void) {
  CHECK(g_map.door_count == 63u);
  uint32_t red = 0u;
  uint32_t blue = 0u;
  uint32_t white = 0u;
  for (uint32_t i = 0; i < g_map.door_count; ++i) {
    const IrDoor* door = &g_map.doors[i];
    CHECK(door->color <= DOOR_BLUE);
    if (door->color == DOOR_RED) {
      red += 1u;
    } else if (door->color == DOOR_BLUE) {
      blue += 1u;
    } else {
      white += 1u;
    }
  }
  CHECK(red == 38u);
  CHECK(blue == 2u);
  CHECK(white == 23u);
  /* Spot-check critical doors: Quartz boundary, Cold Storage, Elevator west,
     3F Lounge boundary are RED; Grace's chap3_01 route doors are BLUE;
     Restroom stalls remain WHITE. */
  bool saw_quartz = false, saw_cold = false, saw_elev_west = false;
  bool saw_3f_lounge = false, saw_203 = false, saw_east_hall = false;
  bool saw_restroom = false;
  for (uint32_t i = 0; i < g_map.door_count; ++i) {
    const IrDoor* door = &g_map.doors[i];
    const char* name = g_map.string_table + door->name_offset;
    if (strcmp(name, "1F Gm01_071") == 0) {
      saw_quartz = door->color == DOOR_RED;
    } else if (strcmp(name, "1F Gm01_090") == 0) {
      saw_cold = door->color == DOOR_RED;
    } else if (strcmp(name, "1F Gm08_022") == 0 &&
               fabsf(door->x0 - 867.0f) < 1.0f) {
      saw_elev_west = door->color == DOOR_RED;
    } else if (strcmp(name, "3F Gm08_004") == 0) {
      saw_3f_lounge = door->color == DOOR_RED;
    } else if (strcmp(name, "2F Gm01_042") == 0) {
      saw_203 = door->color == DOOR_BLUE;
    } else if (strcmp(name, "2F CentralHall_East2F") == 0) {
      saw_east_hall = door->color == DOOR_BLUE;
    } else if (strcmp(name, "1F Gm01_055") == 0) {
      saw_restroom = saw_restroom || door->color == DOOR_WHITE;
    }
  }
  CHECK(saw_quartz && saw_cold && saw_elev_west && saw_3f_lounge);
  CHECK(saw_203 && saw_east_hall && saw_restroom);
}

static void save_and_unlock_all_doors(void) {
  g_saved_door_count = g_map.door_count < IR_MAX_DOORS
                           ? g_map.door_count
                           : IR_MAX_DOORS;
  for (uint32_t i = 0; i < g_saved_door_count; ++i) {
    g_saved_door_colors[i] = g_map.doors[i].color;
    g_map.doors[i].color = DOOR_WHITE;
  }
}

static void restore_initial_doors(void) {
  for (uint32_t i = 0; i < g_saved_door_count; ++i) {
    g_map.doors[i].color = g_saved_door_colors[i];
  }
}

static void test_initial_red_door_blocks_pathfinding(void) {
  RoomPoint cold;
  RoomPoint hall;
  CHECK(find_room_point("Cold Storage", 0u, &cold));
  CHECK(find_room_point("Central Hall", 0u, &hall));
  IrRoute route;
  const NavResult res = nav_route_build_single(
      &g_map, cold.floor_id, cold.x, cold.y, hall.floor_id, hall.x, hall.y,
      IR_PLAYER_RADIUS, &route);
  CHECK(res == NAV_UNREACHABLE);
}


static void test_camera_unified_floor_scale(void) {
  IrCamera cam;
  camera_init(&cam);
  camera_set_viewport(&cam, 1920.0f, 1080.0f, 1.0f);
  CHECK(fabsf(cam.base_zoom - IR_UNIFIED_BASE_ZOOM) < 2.0e-3f);
  CHECK(fabsf(IR_UNIFIED_BASE_ZOOM - 3.550f) < 1.0e-5f);
  CHECK(fabsf(IR_MIN_ZOOM - 0.282f) < 1.0e-5f);
  CHECK(fabsf(IR_MAX_ZOOM - 1.220f) < 1.0e-5f);
  float first_ppw = 0.0f;
  for (uint32_t i = 0; i < g_map.floor_count; ++i) {
    camera_set_floor(&cam, &g_map.floors[i], true);
    cam.zoom_factor = IR_MAX_ZOOM;
    const float ppw_max = camera_pixels_per_world(&cam);
    CHECK(fabsf(ppw_max - IR_UNIFIED_BASE_ZOOM * IR_MAX_ZOOM) < 2.0e-3f);
    cam.zoom_factor = IR_MIN_ZOOM;
    const float ppw_min = camera_pixels_per_world(&cam);
    CHECK(fabsf(ppw_min - IR_UNIFIED_BASE_ZOOM * IR_MIN_ZOOM) < 2.0e-3f);
    if (i == 0) {
      first_ppw = ppw_max;
    } else {
      CHECK(fabsf(ppw_max - first_ppw) < 1.0e-6f);
    }
  }
  /* Changing floors preserves camera center and zoom; reset clears zoom. */
  camera_set_floor(&cam, &g_map.floors[1], false);
  camera_center_on(&cam, 1234.5f, 678.5f);
  cam.zoom_factor = 1.15f;
  camera_set_floor(&cam, &g_map.floors[2], false);
  CHECK(fabsf(cam.center_x - 1234.5f) < 1.0e-4f);
  CHECK(fabsf(cam.center_y - 678.5f) < 1.0e-4f);
  CHECK(fabsf(cam.zoom_factor - 1.15f) < 1.0e-5f);
  camera_reset(&cam, true, 77.0f, 88.0f);
  CHECK(fabsf(cam.zoom_factor - 1.0f) < 1.0e-6f);
  CHECK(fabsf(cam.center_x - 77.0f) < 1.0e-4f);
  CHECK(fabsf(cam.center_y - 88.0f) < 1.0e-4f);
  camera_set_viewport(&cam, 800.0f, 600.0f, 1.0f);
  camera_center_on(&cam, 0.0f, 0.0f);
  cam.zoom_factor = 1.0f;
  camera_ensure_point_visible(&cam, 4000.0f, -3000.0f, 4.0f);
  CHECK(fabsf(cam.center_x - 4000.0f) < 1.0e-3f);
  CHECK(fabsf(cam.center_y + 3000.0f) < 1.0e-3f);
  camera_center_on(&cam, 0.0f, 0.0f);
  camera_ensure_point_visible(&cam, 1.0f, 1.0f, 0.0f);
  CHECK(fabsf(cam.center_x) < 1.0e-4f && fabsf(cam.center_y) < 1.0e-4f);

  /* Smooth analog-style zoom glides gradually instead of snapping. */
  camera_reset(&cam, true, 0.0f, 0.0f);
  camera_zoom_at_screen(&cam, 400.0f, 300.0f, 2.0f);
  CHECK(cam.target_zoom > 1.2f && cam.target_zoom <= IR_MAX_ZOOM + 1.0e-5f);
  CHECK(fabsf(cam.zoom_factor - 1.0f) < 1.0e-4f);
  camera_update(&cam, 1.0f / 60.0f, false, 0.0f, 0.0f);
  CHECK(cam.zoom_factor > 1.01f && cam.zoom_factor < cam.target_zoom);
  for (int i = 0; i < 90; ++i) {
    camera_update(&cam, 1.0f / 60.0f, false, 0.0f, 0.0f);
  }
  CHECK(fabsf(cam.zoom_factor - cam.target_zoom) < 0.01f);

  /* Smooth reset-to-player glides both center and zoom back over ~0.5s. */
  camera_center_on(&cam, 350.0f, -220.0f);
  cam.zoom_factor = IR_MIN_ZOOM;
  cam.target_zoom = IR_MIN_ZOOM;
  camera_reset_smooth(&cam, true, 100.0f, -50.0f);
  CHECK(cam.reset_glide);
  CHECK(fabsf(cam.target_zoom - 1.0f) < 1.0e-5f);
  CHECK(fabsf(cam.center_x - 350.0f) < 1.0e-4f); /* does not snap instantly */
  camera_update(&cam, 1.0f / 60.0f, true, 100.0f, -50.0f);
  CHECK(cam.center_x < 340.0f && cam.center_x > 200.0f);
  CHECK(cam.zoom_factor > IR_MIN_ZOOM + 0.01f && cam.zoom_factor < 1.0f);
  for (int i = 0; i < 60; ++i) {
    camera_update(&cam, 1.0f / 60.0f, true, 100.0f, -50.0f);
  }
  CHECK(fabsf(cam.center_x - 100.0f) < 0.5f);
  CHECK(fabsf(cam.center_y + 50.0f) < 0.5f);
  CHECK(fabsf(cam.zoom_factor - 1.0f) < 0.01f);
}

static bool snap_to_clear(uint8_t floor_id, float x, float y,
                          float* out_x, float* out_y) {
  int32_t tri = -1;
  if (!nav_find_triangle(&g_map, floor_id, x, y, IR_PLAYER_RADIUS, &tri,
                         out_x, out_y)) {
    return false;
  }
  return collision_circle_clear(&g_map, floor_id, *out_x, *out_y,
                                IR_PLAYER_RADIUS, IR_PLAYER_RADIUS * 0.02f);
}

static void stair_point(const IrStair* st, float* out_x, float* out_y) {
  if (st->shape == STAIR_CURVED_ARC) {
    const float rm = (st->arc_inner_r + st->arc_outer_r) * 0.5f;
    const float am = (st->arc_angle_start + st->arc_angle_end) * 0.5f;
    *out_x = st->arc_cx + cosf(am) * rm;
    *out_y = st->arc_cy + sinf(am) * rm;
  } else {
    *out_x = 0.25f * (st->quad_x[0] + st->quad_x[1] + st->quad_x[2] +
                      st->quad_x[3]);
    *out_y = 0.25f * (st->quad_y[0] + st->quad_y[1] + st->quad_y[2] +
                      st->quad_y[3]);
  }
}

static void test_all_paired_transitions_bidirectional(void) {
  IrRoute route;
  int stair_links = 0;
  for (uint32_t i = 0; i < g_map.stair_count; ++i) {
    const IrStair* st = &g_map.stairs[i];
    if (st->target_floor_id == st->floor_id ||
        st->paired_stair_id == IR_NO_ID ||
        st->paired_stair_id >= g_map.stair_count) {
      continue;
    }
    const IrStair* partner = &g_map.stairs[st->paired_stair_id];
    float sx, sy, gx, gy, psx, psy;
    stair_point(st, &sx, &sy);
    stair_point(partner, &psx, &psy);
    CHECK(snap_to_clear(st->floor_id, sx, sy, &sx, &sy));
    CHECK(snap_to_clear(partner->floor_id, psx, psy, &gx, &gy));
    const NavResult res = nav_route_build_single(
        &g_map, st->floor_id, sx, sy, partner->floor_id, gx, gy,
        IR_PLAYER_RADIUS, &route);
    if (res != NAV_OK) {
      printf("paired stair route failed %u<->%u result=%d\n",
             (unsigned)st->id, (unsigned)partner->id, (int)res);
    }
    CHECK(res == NAV_OK);
    CHECK(route_points_clear(&route, 0.0f, "paired stair"));
    CHECK(route_spacing_ok(&route));
    bool used = false;
    for (int32_t li = 0; li < route.leg_count; ++li) {
      const IrRouteLeg* leg = &route.legs[li];
      if (leg->transition_kind == IR_ROUTE_TRANS_STAIR &&
          leg->transition_id == st->id &&
          leg->floor_id == st->floor_id &&
          leg->target_floor_id == st->target_floor_id) {
        used = true;
      }
    }
    CHECK(used);
    stair_links += 1;
  }
  CHECK(stair_links == 14);

  int portal_links = 0;
  for (uint32_t i = 0; i < g_map.portal_count; ++i) {
    const IrPortal* p = &g_map.portals[i];
    if (p->target_floor_id == p->floor_id ||
        p->paired_portal_id == IR_NO_ID ||
        p->paired_portal_id >= g_map.portal_count) {
      continue;
    }
    const IrPortal* partner = &g_map.portals[p->paired_portal_id];
    float sx = p->x, sy = p->y;
    float gx = partner->x, gy = partner->y;
    CHECK(snap_to_clear(p->floor_id, sx, sy, &sx, &sy));
    CHECK(snap_to_clear(partner->floor_id, gx, gy, &gx, &gy));
    const NavResult res = nav_route_build_single(
        &g_map, p->floor_id, sx, sy, partner->floor_id, gx, gy,
        IR_PLAYER_RADIUS, &route);
    if (res != NAV_OK) {
      printf("paired portal route failed %u<->%u result=%d\n",
             (unsigned)p->id, (unsigned)partner->id, (int)res);
    }
    CHECK(res == NAV_OK);
    CHECK(route_points_clear(&route, 0.0f, "paired portal"));
    CHECK(route_spacing_ok(&route));
    bool used = false;
    for (int32_t li = 0; li < route.leg_count; ++li) {
      const IrRouteLeg* leg = &route.legs[li];
      if (leg->transition_kind == IR_ROUTE_TRANS_PORTAL &&
          leg->transition_id == p->id &&
          leg->floor_id == p->floor_id &&
          leg->target_floor_id == p->target_floor_id) {
        used = true;
      }
    }
    CHECK(used);
    portal_links += 1;
  }
  CHECK(portal_links == 0);
  printf("paired transitions navigable both ways: stairs %d portals %d\n",
         stair_links, portal_links);
}


int main(void) {
  if (!load_real_map()) {
    printf("test_nav: could not load data/care_center.irmap\n");
    return 1;
  }
  collision_prepare_map(&g_map);
  verify_initial_door_states();
  test_initial_red_door_blocks_pathfinding();
  save_and_unlock_all_doors();
  test_multifloor_routes();
  test_shutter_barriers();
  test_red_door_reroute();
  test_invalid_points();
  test_pure_pursuit_multifloor();
  test_auto_completion_and_cancel();
  test_randomized_queries();
  test_camera_unified_floor_scale();
  test_all_paired_transitions_bidirectional();
  test_plan_state_helpers();
  restore_initial_doors();
  verify_initial_door_states();
  ir_map_free(&g_map);
  if (g_failures == 0) {
    printf("test_nav: all tests passed\n");
    return 0;
  }
  printf("test_nav: %d check(s) failed\n", g_failures);
  return 1;
}
