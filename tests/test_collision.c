#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "collision.h"
#include "map_io.h"
#include "map_types.h"
#include "math2d.h"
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

static IrPlayer make_player(float x, float y, uint8_t floor_id) {
  IrPlayer p;
  memset(&p, 0, sizeof(p));
  p.x = x;
  p.y = y;
  p.floor_id = floor_id;
  p.radius = IR_PLAYER_RADIUS;
  p.last_portal_id = -1;
  return p;
}

static bool move_for(IrMap* map, IrPlayer* player, int ticks, bool* out_changed) {
  bool ever_changed = false;
  for (int i = 0; i < ticks; ++i) {
    bool changed = false;
    collision_move_player(map, player, TEST_DT, &changed);
    if (changed) {
      ever_changed = true;
    }
  }
  if (out_changed != NULL) {
    *out_changed = ever_changed;
  }
  return ever_changed;
}

static float distance_to_segment(IrVec2 p, IrVec2 a, IrVec2 b) {
  return sqrtf(ir_point_segment_dist2(p, a, b));
}

static IrMap make_synth_map(IrWall* walls, uint32_t wall_count,
                            IrShutter* shutters, uint32_t shutter_count,
                            IrDoor* doors, uint32_t door_count) {
  IrMap map;
  memset(&map, 0, sizeof(map));
  map.floor_count = 4u;
  for (uint32_t i = 0; i < 4u; ++i) {
    map.floors[i].id = (uint8_t)i;
  }
  map.wall_count = wall_count;
  map.walls = walls;
  map.shutter_count = shutter_count;
  map.shutters = shutters;
  map.door_count = door_count;
  map.doors = doors;
  map.player_spawn_floor = 0u;
  return map;
}

static void test_wall_blocking_and_tunneling(void) {
  IrWall walls[1];
  memset(walls, 0, sizeof(walls));
  walls[0].floor_id = 0;
  walls[0].wall_kind = OUTLINE_WALL;
  walls[0].x0 = 0.0f;
  walls[0].y0 = -100.0f;
  walls[0].x1 = 0.0f;
  walls[0].y1 = 100.0f;
  IrMap map = make_synth_map(walls, 1u, NULL, 0u, NULL, 0u);

  /* Orthogonal approach. */
  IrPlayer p = make_player(-20.0f, 0.0f, 0u);
  p.vx = 120.0f;
  bool changed = false;
  CHECK(!move_for(&map, &p, 60, &changed));
  CHECK(p.x <= -p.radius + 0.05f);
  CHECK(p.x >= -p.radius - 0.6f);

  /* Diagonal approach into the same wall, sliding upward. */
  p = make_player(-20.0f, -40.0f, 0u);
  p.vx = 90.0f;
  p.vy = 60.0f;
  CHECK(!move_for(&map, &p, 45, &changed));
  CHECK(p.x <= -p.radius + 0.05f);
  CHECK(fabsf(p.vy - 60.0f) < 1.0f); /* tangential preserved */

  /* High-speed approach must not tunnel. */
  p = make_player(-30.0f, 0.0f, 0u);
  p.vx = 12000.0f;
  CHECK(!move_for(&map, &p, 3, &changed));
  CHECK(p.x <= -p.radius + 0.05f);
  CHECK(p.x >= -p.radius - 1.0f);

  /* Diagonal wall segment blocking. */
  walls[0].x0 = 0.0f;
  walls[0].y0 = 0.0f;
  walls[0].x1 = 60.0f;
  walls[0].y1 = 60.0f;
  p = make_player(-20.0f, -14.0f, 0u);
  p.vx = 100.0f;
  p.vy = 100.0f;
  CHECK(!move_for(&map, &p, 30, &changed));
  const float dist = distance_to_segment(ir_v2(p.x, p.y), ir_v2(0.0f, 0.0f),
                                         ir_v2(60.0f, 60.0f));
  CHECK(dist >= p.radius - 0.05f);
}

static void test_wall_sliding_and_corner(void) {
  IrWall walls[2];
  memset(walls, 0, sizeof(walls));
  walls[0].floor_id = 0;
  walls[0].wall_kind = OUTLINE_WALL;
  walls[0].x0 = -100.0f;
  walls[0].y0 = 0.0f;
  walls[0].x1 = 100.0f;
  walls[0].y1 = 0.0f;
  IrMap map = make_synth_map(walls, 1u, NULL, 0u, NULL, 0u);

  IrPlayer p = make_player(-10.0f, -15.0f, 0u);
  p.vx = 100.0f;
  p.vy = 80.0f;
  bool changed = false;
  CHECK(!move_for(&map, &p, 30, &changed));
  CHECK(p.y <= -p.radius + 0.05f);
  CHECK(p.x > 10.0f);
  CHECK(p.vx > 95.0f);
  CHECK(fabsf(p.vy) < 1.0f);

  /* Enclosed corner: vertical and horizontal walls meeting at origin. */
  walls[0].x0 = 0.0f;
  walls[0].y0 = -100.0f;
  walls[0].x1 = 0.0f;
  walls[0].y1 = 0.0f;
  walls[1].floor_id = 0;
  walls[1].wall_kind = OUTLINE_WALL;
  walls[1].x0 = -100.0f;
  walls[1].y0 = 0.0f;
  walls[1].x1 = 0.0f;
  walls[1].y1 = 0.0f;
  map = make_synth_map(walls, 2u, NULL, 0u, NULL, 0u);
  p = make_player(-20.0f, -20.0f, 0u);
  p.vx = 100.0f;
  p.vy = 100.0f;
  CHECK(!move_for(&map, &p, 60, &changed));
  CHECK(p.x <= -p.radius + 0.05f);
  CHECK(p.y <= -p.radius + 0.05f);
  CHECK(p.x >= -p.radius - 1.5f);
  CHECK(p.y >= -p.radius - 1.5f);
}

static const IrStair* find_stair(const IrMap* map, uint8_t floor_id,
                                 uint8_t shape, float qx, float qy) {
  for (uint32_t i = 0; i < map->stair_count; ++i) {
    const IrStair* st = &map->stairs[i];
    if (st->floor_id == floor_id && st->shape == shape &&
        fabsf(st->quad_x[0] - qx) < 1.0f &&
        fabsf(st->quad_y[0] - qy) < 1.0f) {
      return st;
    }
  }
  return NULL;
}

static void test_stair_railings(void) {
  /* Straight stair railing (1F Central Hall West flight). */
  const IrStair* straight = find_stair(&g_map, 0u, STAIR_STRAIGHT, 748.0f, 412.0f);
  CHECK(straight != NULL);
  /* The 1F outer west straight flight sits below the north landing
     transition zone; verify its west wall still stops leftward movement. */
  const float start_x = straight->quad_x[3];
  const float start_y = 460.0f;
  IrPlayer p = make_player(start_x, start_y, 0u);
  p.vx = -140.0f;
  bool changed = false;
  CHECK(!move_for(&g_map, &p, 90, &changed));
  CHECK(p.floor_id == 0u);
  CHECK(p.x >= 716.0f);
  CHECK(p.x < start_x);
}

static void test_shutters(void) {
  CHECK(g_map.shutter_count >= 2u);
  for (uint32_t i = 0; i < g_map.shutter_count; ++i) {
    const IrShutter* sh = &g_map.shutters[i];
    const IrVec2 a = ir_v2(sh->x0, sh->y0);
    const IrVec2 b = ir_v2(sh->x1, sh->y1);
    const IrVec2 mid = ir_v2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const IrVec2 ab = ir_v2_sub(b, a);
    const float len = ir_v2_len(ab);
    CHECK(len > 1.0f);
    const IrVec2 n = ir_v2(-ab.y / len, ab.x / len);
    bool tested = false;
    for (int side_try = 0; side_try < 2 && !tested; ++side_try) {
      const float side = side_try == 0 ? 1.0f : -1.0f;
      for (float dist = IR_PLAYER_RADIUS + 8.0f; dist <= IR_PLAYER_RADIUS + 26.0f;
           dist += 3.0f) {
        const float sx = mid.x + n.x * side * dist;
        const float sy = mid.y + n.y * side * dist;
        if (!collision_circle_clear(&g_map, sh->floor_id, sx, sy,
                                    IR_PLAYER_RADIUS, 0.05f)) {
          continue;
        }
        IrPlayer p = make_player(sx, sy, sh->floor_id);
        p.vx = -n.x * side * 110.0f;
        p.vy = -n.y * side * 110.0f;
        bool changed = false;
        CHECK(!move_for(&g_map, &p, 60, &changed));
        CHECK(p.floor_id == sh->floor_id);
        const float side_pos = (p.x - mid.x) * n.x * side +
                               (p.y - mid.y) * n.y * side;
        CHECK(side_pos >= p.radius - 0.25f);
        const float clearance = distance_to_segment(ir_v2(p.x, p.y), a, b);
        CHECK(clearance >= p.radius - 0.25f);
        tested = true;
        break;
      }
    }
    CHECK(tested);
  }
}

/* Find a clear start point across a door and simulate walking through it. */
static bool try_cross_door(const IrMap* map, uint32_t door_index, uint8_t color,
                           bool* out_crossed, bool* out_clearance) {
  IrMap* mutable_map = (IrMap*)map;
  const uint8_t saved_color = mutable_map->doors[door_index].color;
  mutable_map->doors[door_index].color = color;
  const IrDoor* door = &mutable_map->doors[door_index];
  const IrVec2 p0 = ir_v2(door->x0, door->y0);
  const IrVec2 p1 = ir_v2(door->x1, door->y1);
  const IrVec2 mid = ir_v2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
  const IrVec2 d = ir_v2_sub(p1, p0);
  const float width = ir_v2_len(d);
  const float radius = IR_PLAYER_RADIUS;
  const IrVec2 n = ir_v2(-d.y / width, d.x / width);
  bool done = false;
  bool crossed = false;
  bool clearance = false;
  for (int side_try = 0; side_try < 2 && !done; ++side_try) {
    const float side = side_try == 0 ? 1.0f : -1.0f;
    for (float dist = width * 0.5f + radius + 5.0f;
         dist <= width * 0.5f + radius + 35.0f; dist += 3.0f) {
      const float sx = mid.x + n.x * side * dist;
      const float sy = mid.y + n.y * side * dist;
      if (!collision_circle_clear(map, door->floor_id, sx, sy, radius, 0.05f)) {
        continue;
      }
      IrPlayer p = make_player(sx, sy, door->floor_id);
      p.vx = -n.x * side * 100.0f;
      p.vy = -n.y * side * 100.0f;
      for (int tick = 0; tick < 45; ++tick) {
        bool changed = false;
        collision_move_player(map, &p, TEST_DT, &changed);
        const float signed_dist = (p.x - mid.x) * n.x * side +
                                  (p.y - mid.y) * n.y * side;
        if (color != DOOR_RED && signed_dist < -0.2f) {
          crossed = true;
          break;
        }
      }
      const float signed_dist = (p.x - mid.x) * n.x * side +
                                (p.y - mid.y) * n.y * side;
      if (color == DOOR_RED) {
        const float seg_dist = distance_to_segment(ir_v2(p.x, p.y), p0, p1);
        clearance = (signed_dist >= radius - 0.25f) &&
                    (seg_dist >= radius - 0.25f);
        crossed = signed_dist < -0.2f;
      }
      done = true;
      break;
    }
  }
  mutable_map->doors[door_index].color = saved_color;
  *out_crossed = crossed;
  *out_clearance = clearance;
  return done;
}

static void test_door_passability_all_doors(void) {
  CHECK(IR_PLAYER_RADIUS > 3.99f && IR_PLAYER_RADIUS < 4.01f);
  CHECK(IR_PLAYER_RADIUS / 16.0f <= 0.25f + 1.0e-4f);
  CHECK(IR_PLAYER_RADIUS * 2.0f <= 16.0f);
  CHECK(g_map.door_count == 68u);
  for (uint32_t i = 0; i < g_map.door_count; ++i) {
    /* Save the original color; force white for the baseline tests. */
    const uint8_t original = g_map.doors[i].color;
    g_map.doors[i].color = DOOR_WHITE;
    bool crossed = false;
    bool clearance = false;
    CHECK(try_cross_door(&g_map, i, DOOR_WHITE, &crossed, &clearance));
    if (!crossed) {
      printf("door white failed id=%u floor=%u name=%s p0=(%.1f,%.1f) p1=(%.1f,%.1f) w=%.2f\n",
             (unsigned)i, g_map.doors[i].floor_id,
             g_map.string_table + g_map.doors[i].name_offset,
             g_map.doors[i].x0, g_map.doors[i].y0,
             g_map.doors[i].x1, g_map.doors[i].y1,
             hypotf(g_map.doors[i].x1 - g_map.doors[i].x0,
                    g_map.doors[i].y1 - g_map.doors[i].y0));
    }
    CHECK(crossed);
    CHECK(try_cross_door(&g_map, i, DOOR_BLUE, &crossed, &clearance));
    if (!crossed) { printf("door blue failed id=%u\n", (unsigned)i); }
    CHECK(crossed);
    CHECK(try_cross_door(&g_map, i, DOOR_RED, &crossed, &clearance));
    CHECK(!crossed);
    CHECK(clearance);
    g_map.doors[i].color = original;
  }
}

static IrVec2 stair_lane_point(const IrStair* st, float u, float v) {
  const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
  const IrVec2 q1 = ir_v2(st->quad_x[1], st->quad_y[1]);
  const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
  const IrVec2 e1 = ir_v2_sub(q1, q0);
  const IrVec2 e2 = ir_v2_sub(q3, q0);
  return ir_v2_add(q0, ir_v2_add(ir_v2_scale(e1, u), ir_v2_scale(e2, v)));
}

static void test_real_stair_transitions(void) {
  int tested = 0;
  static const float kStartV[] = { 0.10f, 0.05f, 0.0f, -0.05f, 0.15f, 0.20f };
  static const float kLanes[] = { 0.5f, 0.4f, 0.6f, 0.3f, 0.7f };
  const float speed = 80.0f;
  for (uint32_t i = 0; i < g_map.stair_count; ++i) {
    const IrStair* st = &g_map.stairs[i];
    if ((st->flags & IR_STAIR_FLAG_FLOOR_TRANSITION) == 0 ||
        st->target_floor_id == st->floor_id) {
      continue;
    }
    CHECK(st->shape == STAIR_STRAIGHT);

    /* Every trigger line must clear its own approach wall by at least 1.0u
       beyond Grace's collision radius, and be collision-clear on the target
       floor so the transition preserves her absolute (x, y). */
    const IrVec2 trig = stair_lane_point(st, 0.5f, 0.80f);
    CHECK(collision_circle_clear(&g_map, st->floor_id, trig.x, trig.y,
                                 IR_PLAYER_RADIUS + 1.0f, 0.0f));
    CHECK(collision_circle_clear(&g_map, st->target_floor_id,
                                 trig.x, trig.y, IR_PLAYER_RADIUS, 0.0f));

    const IrVec2 q0 = ir_v2(st->quad_x[0], st->quad_y[0]);
    const IrVec2 q3 = ir_v2(st->quad_x[3], st->quad_y[3]);
    const IrVec2 axis = ir_v2_normalize(ir_v2_sub(q3, q0));
    CHECK(ir_v2_len(axis) > 0.99f);

    IrVec2 start = ir_v2(0.0f, 0.0f);
    bool found_start = false;
    for (size_t vi = 0; vi < sizeof(kStartV) / sizeof(kStartV[0]) &&
                       !found_start; ++vi) {
      for (size_t li = 0; li < sizeof(kLanes) / sizeof(kLanes[0]) &&
                         !found_start; ++li) {
        const IrVec2 cand = stair_lane_point(st, kLanes[li], kStartV[vi]);
        if (collision_circle_clear(&g_map, st->floor_id, cand.x, cand.y,
                                   IR_PLAYER_RADIUS, 0.0f)) {
          start = cand;
          found_start = true;
        }
      }
    }
    CHECK(found_start);

    /* Walk continuously from the approach side along the stair axis until the
       floor transition fires naturally. */
    IrPlayer p = make_player(start.x, start.y, st->floor_id);
    p.heading = atan2f(axis.y, axis.x);
    p.vx = axis.x * speed;
    p.vy = axis.y * speed;

    bool transitioned = false;
    float pre_x = start.x;
    float pre_y = start.y;
    const float pre_heading = p.heading;
    const float pre_vx = p.vx;
    const float pre_vy = p.vy;
    for (int tick = 0; tick < 400; ++tick) {
      pre_x = p.x;
      pre_y = p.y;
      bool changed = false;
      collision_move_player(&g_map, &p, TEST_DT, &changed);
      if (changed) {
        transitioned = true;
        break;
      }
    }
    if (!transitioned) {
      printf("stair walk forward failed id=%u %s->%s start=(%.2f,%.2f) "
             "stopped=(%.2f,%.2f) floor=%u\n",
             (unsigned)st->id,
             g_map.floors[st->floor_id].short_name,
             g_map.floors[st->target_floor_id].short_name,
             start.x, start.y, p.x, p.y, (unsigned)p.floor_id);
    }
    CHECK(transitioned);
    CHECK(p.floor_id == st->target_floor_id);
    CHECK(collision_circle_clear(&g_map, p.floor_id, p.x, p.y, p.radius,
                                 0.0f));
    const float move_d = hypotf(p.x - pre_x, p.y - pre_y);
    CHECK(move_d <= 2.5f);
    CHECK(fabsf(p.heading - pre_heading) < 1.0e-4f);
    CHECK(fabsf(p.vx - pre_vx) < 1.0e-3f);
    CHECK(fabsf(p.vy - pre_vy) < 1.0e-3f);
    CHECK(p.transition_cooldown > 0.0f);

    /* Keep walking forward into the destination corridor: no bounce-back. */
    for (int tick = 0; tick < 20; ++tick) {
      bool changed = false;
      collision_move_player(&g_map, &p, TEST_DT, &changed);
      CHECK(!changed);
      CHECK(p.floor_id == st->target_floor_id);
    }
    CHECK(collision_circle_clear(&g_map, p.floor_id, p.x, p.y, p.radius,
                                 0.0f));

    /* Wait out the stair cooldown, reverse, and walk continuously back across
       the paired stair onto the original floor. */
    p.vx = 0.0f;
    p.vy = 0.0f;
    for (int tick = 0; tick < 90; ++tick) {
      bool changed = false;
      collision_move_player(&g_map, &p, TEST_DT, &changed);
      CHECK(!changed);
      CHECK(p.floor_id == st->target_floor_id);
    }
    p.vx = -axis.x * speed;
    p.vy = -axis.y * speed;
    p.heading = atan2f(p.vy, p.vx);

    bool reversed = false;
    pre_x = p.x;
    pre_y = p.y;
    for (int tick = 0; tick < 600; ++tick) {
      pre_x = p.x;
      pre_y = p.y;
      bool changed = false;
      collision_move_player(&g_map, &p, TEST_DT, &changed);
      if (changed) {
        reversed = true;
        break;
      }
    }
    if (!reversed) {
      printf("stair walk reverse failed id=%u %s->%s stopped=(%.2f,%.2f) "
             "floor=%u\n",
             (unsigned)st->id,
             g_map.floors[st->target_floor_id].short_name,
             g_map.floors[st->floor_id].short_name,
             p.x, p.y, (unsigned)p.floor_id);
    }
    CHECK(reversed);
    CHECK(p.floor_id == st->floor_id);
    CHECK(collision_circle_clear(&g_map, p.floor_id, p.x, p.y, p.radius,
                                 0.0f));
    CHECK(hypotf(p.x - pre_x, p.y - pre_y) <= 2.5f);
    for (int tick = 0; tick < 20; ++tick) {
      bool changed = false;
      collision_move_player(&g_map, &p, TEST_DT, &changed);
      CHECK(!changed);
      CHECK(p.floor_id == st->floor_id);
    }
    tested += 1;
  }
  CHECK(tested == 14);
}

static void test_real_portal_transitions(void) {
  int tested = 0;
  for (uint32_t i = 0; i < g_map.portal_count; ++i) {
    const IrPortal* portal = &g_map.portals[i];
    if (portal->target_floor_id == portal->floor_id ||
        portal->target_floor_id >= g_map.floor_count) {
      continue;
    }
    bool found = false;
    IrVec2 pos = ir_v2(portal->x, portal->y);
    for (int attempt = 0; attempt < 16 && !found; ++attempt) {
      const float angle = (float)attempt * (2.0f * IR_PI / 16.0f);
      const float r = portal->radius * 0.35f;
      const float cx = portal->x + cosf(angle) * r;
      const float cy = portal->y + sinf(angle) * r;
      if (collision_circle_clear(&g_map, portal->floor_id, cx, cy,
                                 IR_PLAYER_RADIUS, 0.0f)) {
        pos = ir_v2(cx, cy);
        found = true;
      }
    }
    CHECK(found);
    IrPlayer p = make_player(pos.x, pos.y, portal->floor_id);
    p.vx = 0.0f;
    p.vy = 0.0f;
    bool changed = false;
    collision_move_player(&g_map, &p, TEST_DT, &changed);
    CHECK(changed);
    CHECK(p.floor_id == portal->target_floor_id);
    CHECK(fabsf(p.x - portal->exit_x) <= 2.0f);
    CHECK(fabsf(p.y - portal->exit_y) <= 2.0f);
    const float heading_dot = cosf(p.heading) * portal->exit_dir_x +
                              sinf(p.heading) * portal->exit_dir_y;
    CHECK(heading_dot > 0.999f);
    CHECK(p.transition_cooldown > 0.0f);
    CHECK(p.last_portal_id == (int)portal->id);
    CHECK(p.vx == 0.0f && p.vy == 0.0f);

    /* Hysteresis/cooldown: no immediate bounce-back while standing there. */
    for (int tick = 0; tick < 240; ++tick) {
      bool bounce = false;
      collision_move_player(&g_map, &p, TEST_DT, &bounce);
      CHECK(!bounce);
      CHECK(p.floor_id == portal->target_floor_id);
    }
    tested += 1;
  }
  CHECK(tested == 0);
}

static void test_player_movement_feel(void) {
  IrMap map;
  memset(&map, 0, sizeof(map));
  map.floor_count = 3u;
  map.player_spawn_x = 10.0f;
  map.player_spawn_y = 20.0f;
  map.player_spawn_floor = 1u;
  IrPlayer p;
  player_init(&p, &map);
  CHECK(p.floor_id == 1u);
  CHECK(fabsf(p.x - 10.0f) < 1e-6f);
  CHECK(fabsf(p.y - 20.0f) < 1e-6f);
  CHECK(p.radius == IR_PLAYER_RADIUS);

  /* Walk by default: smooth acceleration up to IR_PLAYER_WALK_SPEED (19.5 u/s). */
  bool changed = false;
  CHECK(!p.running);
  player_update(&p, &map, 0.0f, -1.0f, TEST_DT, &changed);
  CHECK(!changed);
  CHECK(!p.running);
  CHECK(p.vy < 0.0f);
  CHECK(fabsf(p.vy) < 10.0f); /* acceleration is smooth, not instant */
  for (int i = 0; i < 80; ++i) {
    player_update(&p, &map, 0.0f, -1.0f, TEST_DT, &changed);
  }
  const float walk_speed = hypotf(p.vx, p.vy);
  CHECK(walk_speed > IR_PLAYER_WALK_SPEED - 0.5f &&
        walk_speed <= IR_PLAYER_WALK_SPEED + 0.05f);
  CHECK(p.y < 10.0f);
  CHECK(cosf(p.heading) < 0.05f && sinf(p.heading) < -0.99f);
  CHECK(p.heading >= -IR_PI && p.heading <= IR_PI);

  /* Latch run mode while moving: accelerates smoothly to IR_PLAYER_RUN_SPEED (31.3 u/s). */
  player_latch_run(&p);
  CHECK(p.running);
  for (int i = 0; i < 80; ++i) {
    player_update(&p, &map, 0.0f, -1.0f, TEST_DT, &changed);
  }
  CHECK(p.running);
  const float run_speed = hypotf(p.vx, p.vy);
  CHECK(run_speed > IR_PLAYER_RUN_SPEED - 0.5f &&
        run_speed <= IR_PLAYER_RUN_SPEED + 0.05f);

  /* Stopping movement input resets run latch back to walk and damps smoothly. */
  for (int i = 0; i < 120; ++i) {
    player_update(&p, &map, 0.0f, 0.0f, TEST_DT, &changed);
  }
  CHECK(!p.running);
  CHECK(hypotf(p.vx, p.vy) < 1.5f);

  /* Moving again without Shift stays in Walk mode. */
  for (int i = 0; i < 80; ++i) {
    player_update(&p, &map, 1.0f, 0.0f, TEST_DT, &changed);
  }
  CHECK(!p.running);
  const float resumed_walk = hypotf(p.vx, p.vy);
  CHECK(resumed_walk > IR_PLAYER_WALK_SPEED - 0.5f &&
        resumed_walk <= IR_PLAYER_WALK_SPEED + 0.05f);
}

int main(void) {
  if (!load_real_map()) {
    printf("test_collision: could not load data/care_center.irmap\n");
    return 1;
  }
  test_wall_blocking_and_tunneling();
  test_wall_sliding_and_corner();
  test_stair_railings();
  test_shutters();
  test_door_passability_all_doors();
  test_real_stair_transitions();
  test_real_portal_transitions();
  test_player_movement_feel();
  ir_map_free(&g_map);
  if (g_failures == 0) {
    printf("test_collision: all tests passed\n");
    return 0;
  }
  printf("test_collision: %d check(s) failed\n", g_failures);
  return 1;
}
