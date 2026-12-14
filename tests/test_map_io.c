#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "map_io.h"
#include "map_types.h"

#define CHECK(condition)                                                     \
  do {                                                                       \
    if (!(condition)) {                                                      \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);            \
      g_failures += 1;                                                       \
      return;                                                                \
    }                                                                        \
  } while (0)

static int g_failures = 0;
static char g_test_dir[128];

enum {
  H_MAGIC = 0,
  H_VERSION = 4,
  H_CRC = 8,
  H_FLAGS = 12,
  H_FLOOR_COUNT = 16,
  H_WALL_COUNT = 20,
  H_DOOR_COUNT = 24,
  H_SHUTTER_COUNT = 28,
  H_STAIR_COUNT = 32,
  H_PORTAL_COUNT = 36,
  H_LABEL_COUNT = 40,
  H_NAV_VERT_COUNT = 44,
  H_NAV_TRI_COUNT = 48,
  H_STRING_BYTES = 52,
  H_SPAWN_X = 56,
  H_SPAWN_Y = 60,
  H_SPAWN_FLOOR = 64,
  H_RESERVED = 68
};

static uint32_t get_u32(const uint8_t* bytes) {
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static void put_u16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)(value & 0xFFu);
  bytes[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static void put_u32(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)(value & 0xFFu);
  bytes[1] = (uint8_t)((value >> 8) & 0xFFu);
  bytes[2] = (uint8_t)((value >> 16) & 0xFFu);
  bytes[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static bool file_exists(const char* path) {
  struct stat info;
  return stat(path, &info) == 0;
}

static bool read_all(const char* path, uint8_t** out_data, size_t* out_size) {
  FILE* file = fopen(path, "rb");
  long end;
  size_t size;
  uint8_t* data;

  if (file == NULL) {
    return false;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return false;
  }
  end = ftell(file);
  if (end < 0 || (uint64_t)end > IR_MAP_MAX_FILE_BYTES) {
    fclose(file);
    return false;
  }
  if (fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return false;
  }
  size = (size_t)end;
  data = (uint8_t*)malloc(size > 0u ? size : 1u);
  if (data == NULL) {
    fclose(file);
    return false;
  }
  if (size > 0u && fread(data, 1, size, file) != size) {
    free(data);
    fclose(file);
    return false;
  }
  if (fclose(file) != 0) {
    free(data);
    return false;
  }
  *out_data = data;
  *out_size = size;
  return true;
}

static bool write_all(const char* path, const uint8_t* data, size_t size) {
  FILE* file = fopen(path, "wb");
  bool ok = true;

  if (file == NULL) {
    return false;
  }
  if (size > 0u && fwrite(data, 1, size, file) != size) {
    ok = false;
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  return ok;
}

static void fix_crc(uint8_t* data, size_t size) {
  if (size < IR_MAP_HEADER_SIZE) {
    return;
  }
  put_u32(data + H_CRC, ir_crc32(data + 12, size - 12));
}

static char* make_string_table(size_t* out_size) {
  static const char* const parts[] = {
    "Storage",
    "Main Hall",
    "Elevator (B <-> 1F)",
    "Attic Ladder (2F <-> 3F)",
    "Second Floor",
    "Attic"
  };
  const size_t part_count = sizeof parts / sizeof parts[0];
  size_t total = 0;
  size_t i;
  size_t pos = 0;
  char* table;

  for (i = 0; i < part_count; ++i) {
    total += strlen(parts[i]) + 1u;
  }
  table = (char*)malloc(total);
  if (table == NULL) {
    return NULL;
  }
  for (i = 0; i < part_count; ++i) {
    const size_t length = strlen(parts[i]) + 1u;
    memcpy(table + pos, parts[i], length);
    pos += length;
  }
  *out_size = total;
  return table;
}

static uint32_t string_offset(
    const char* table, size_t table_size, const char* text) {
  const size_t length = strlen(text);
  size_t i;

  for (i = 0; i + length < table_size; ++i) {
    if (memcmp(table + i, text, length) == 0 && table[i + length] == '\0') {
      return (uint32_t)i;
    }
  }
  return UINT32_MAX;
}

static bool make_valid_map(IrMap* map) {
  static const char* const short_names[IR_MAX_FLOORS] = {"B", "1F", "2F", "3F"};
  size_t table_size = 0;
  char* table;
  uint32_t off_storage;
  uint32_t off_hall;
  uint32_t off_elevator;
  uint32_t off_ladder;
  uint32_t off_second;
  uint32_t off_attic;
  uint32_t i;

  memset(map, 0, sizeof *map);
  table = make_string_table(&table_size);
  if (table == NULL) {
    return false;
  }
  off_storage = string_offset(table, table_size, "Storage");
  off_hall = string_offset(table, table_size, "Main Hall");
  off_elevator = string_offset(table, table_size, "Elevator (B <-> 1F)");
  off_ladder = string_offset(table, table_size, "Attic Ladder (2F <-> 3F)");
  off_second = string_offset(table, table_size, "Second Floor");
  off_attic = string_offset(table, table_size, "Attic");
  if (off_storage == UINT32_MAX || off_hall == UINT32_MAX ||
      off_elevator == UINT32_MAX || off_ladder == UINT32_MAX ||
      off_second == UINT32_MAX || off_attic == UINT32_MAX) {
    free(table);
    return false;
  }

  map->flags = 0;
  map->floor_count = IR_MAX_FLOORS;
  map->wall_count = 2;
  map->door_count = 2;
  map->shutter_count = 1;
  map->stair_count = 2;
  map->portal_count = 2;
  map->label_count = 3;
  map->nav_vert_count = 12;
  map->nav_tri_count = 4;
  map->string_table = table;
  map->string_table_bytes = (uint32_t)table_size;
  map->player_spawn_x = 120.0f;
  map->player_spawn_y = -45.5f;
  map->player_spawn_floor = 1;
  map->modified = true;

  for (i = 0; i < IR_MAX_FLOORS; ++i) {
    IrFloor* floor = &map->floors[i];
    floor->id = (uint8_t)i;
    memset(floor->short_name, 0, sizeof floor->short_name);
    memcpy(floor->short_name, short_names[i], strlen(short_names[i]));
    floor->pad[0] = 0;
    floor->pad[1] = 0;
    floor->pad[2] = 0;
    floor->bounds_min_x = -500.0f + (float)i * 10.0f;
    floor->bounds_min_y = -400.0f - (float)i * 10.0f;
    floor->bounds_max_x = 500.0f + (float)i * 10.0f;
    floor->bounds_max_y = 400.0f + (float)i * 10.0f;
    floor->first_nav_tri = i;
    floor->nav_tri_count = 1;
  }

  map->walls = (IrWall*)calloc(map->wall_count, sizeof(IrWall));
  map->doors = (IrDoor*)calloc(map->door_count, sizeof(IrDoor));
  map->shutters = (IrShutter*)calloc(map->shutter_count, sizeof(IrShutter));
  map->stairs = (IrStair*)calloc(map->stair_count, sizeof(IrStair));
  map->portals = (IrPortal*)calloc(map->portal_count, sizeof(IrPortal));
  map->labels = (IrLabel*)calloc(map->label_count, sizeof(IrLabel));
  map->nav_verts = (IrNavVert*)calloc(map->nav_vert_count, sizeof(IrNavVert));
  map->nav_tris = (IrNavTri*)calloc(map->nav_tri_count, sizeof(IrNavTri));
  if (map->walls == NULL || map->doors == NULL || map->shutters == NULL ||
      map->stairs == NULL || map->portals == NULL || map->labels == NULL ||
      map->nav_verts == NULL || map->nav_tris == NULL) {
    ir_map_free(map);
    return false;
  }

  map->walls[0].floor_id = 0;
  map->walls[0].wall_kind = IR_WALL_OUTLINE;
  map->walls[0].flags = 0;
  map->walls[0].x0 = -100.0f;
  map->walls[0].y0 = -50.0f;
  map->walls[0].x1 = 100.0f;
  map->walls[0].y1 = -50.0f;
  map->walls[0].reserved = 0;

  map->walls[1].floor_id = 1;
  map->walls[1].wall_kind = IR_WALL_STAIR_RAILING;
  map->walls[1].flags = 0;
  map->walls[1].x0 = 10.0f;
  map->walls[1].y0 = 10.0f;
  map->walls[1].x1 = 10.0f;
  map->walls[1].y1 = 90.0f;
  map->walls[1].reserved = 0;

  map->doors[0].id = 0;
  map->doors[0].floor_id = 1;
  map->doors[0].color = IR_DOOR_WHITE;
  map->doors[0].name_offset = off_storage;
  map->doors[0].x0 = -10.0f;
  map->doors[0].y0 = 20.0f;
  map->doors[0].x1 = 10.0f;
  map->doors[0].y1 = 20.0f;
  map->doors[0].nx = 0.0f;
  map->doors[0].ny = 1.0f;
  map->doors[0].room_a_label_id = 0;
  map->doors[0].room_b_label_id = 1;

  map->doors[1].id = 1;
  map->doors[1].floor_id = 2;
  map->doors[1].color = IR_DOOR_BLUE;
  map->doors[1].name_offset = off_hall;
  map->doors[1].x0 = 30.0f;
  map->doors[1].y0 = 40.0f;
  map->doors[1].x1 = 50.0f;
  map->doors[1].y1 = 40.0f;
  map->doors[1].nx = 0.0f;
  map->doors[1].ny = 1.0f;
  map->doors[1].room_a_label_id = 1;
  map->doors[1].room_b_label_id = 2;

  map->shutters[0].id = 0;
  map->shutters[0].floor_id = 1;
  map->shutters[0].reserved_u8 = 0;
  map->shutters[0].x0 = -30.0f;
  map->shutters[0].y0 = -10.0f;
  map->shutters[0].x1 = 30.0f;
  map->shutters[0].y1 = -10.0f;
  map->shutters[0].thickness = 4.0f;

  map->stairs[0].id = 0;
  map->stairs[0].floor_id = 1;
  map->stairs[0].target_floor_id = 2;
  map->stairs[0].shape = IR_STAIR_STRAIGHT;
  map->stairs[0].flags = (uint8_t)IR_STAIR_FLAG_FLOOR_TRANSITION;
  map->stairs[0].tread_count = 12;
  map->stairs[0].paired_stair_id = 1;
  map->stairs[0].quad_x[0] = 0.0f;
  map->stairs[0].quad_x[1] = 40.0f;
  map->stairs[0].quad_x[2] = 40.0f;
  map->stairs[0].quad_x[3] = 0.0f;
  map->stairs[0].quad_y[0] = 0.0f;
  map->stairs[0].quad_y[1] = 0.0f;
  map->stairs[0].quad_y[2] = 80.0f;
  map->stairs[0].quad_y[3] = 80.0f;
  map->stairs[0].exit_x = 20.0f;
  map->stairs[0].exit_y = 90.0f;
  map->stairs[0].exit_dir_x = 0.0f;
  map->stairs[0].exit_dir_y = 1.0f;
  map->stairs[0].travel_cost = 82.0f;

  map->stairs[1].id = 1;
  map->stairs[1].floor_id = 2;
  map->stairs[1].target_floor_id = 2;
  map->stairs[1].shape = IR_STAIR_CURVED_ARC;
  map->stairs[1].flags = 0;
  map->stairs[1].tread_count = 8;
  map->stairs[1].paired_stair_id = 0;
  map->stairs[1].quad_x[0] = 2.0f;
  map->stairs[1].quad_x[1] = 4.0f;
  map->stairs[1].quad_x[2] = 5.0f;
  map->stairs[1].quad_x[3] = 3.0f;
  map->stairs[1].quad_y[0] = 2.0f;
  map->stairs[1].quad_y[1] = 3.0f;
  map->stairs[1].quad_y[2] = 5.0f;
  map->stairs[1].quad_y[3] = 4.0f;
  map->stairs[1].arc_cx = 10.0f;
  map->stairs[1].arc_cy = 20.0f;
  map->stairs[1].arc_inner_r = 5.0f;
  map->stairs[1].arc_outer_r = 15.0f;
  map->stairs[1].arc_angle_start = 0.0f;
  map->stairs[1].arc_angle_end = 1.5f;
  map->stairs[1].exit_x = 25.0f;
  map->stairs[1].exit_y = 25.0f;
  map->stairs[1].exit_dir_x = -1.0f;
  map->stairs[1].exit_dir_y = 0.0f;
  map->stairs[1].travel_cost = 30.0f;

  map->portals[0].id = 0;
  map->portals[0].floor_id = 0;
  map->portals[0].target_floor_id = 1;
  map->portals[0].portal_kind = IR_PORTAL_ELEVATOR;
  map->portals[0].paired_portal_id = 1;
  map->portals[0].x = 50.0f;
  map->portals[0].y = 60.0f;
  map->portals[0].radius = 8.0f;
  map->portals[0].exit_x = 50.0f;
  map->portals[0].exit_y = 70.0f;
  map->portals[0].exit_dir_x = 0.0f;
  map->portals[0].exit_dir_y = 1.0f;
  map->portals[0].travel_cost = 30.0f;
  map->portals[0].icon_angle = 0.0f;
  map->portals[0].name_offset = off_elevator;

  map->portals[1].id = 1;
  map->portals[1].floor_id = 2;
  map->portals[1].target_floor_id = 3;
  map->portals[1].portal_kind = IR_PORTAL_LADDER;
  map->portals[1].paired_portal_id = 0;
  map->portals[1].x = 70.0f;
  map->portals[1].y = 80.0f;
  map->portals[1].radius = 5.0f;
  map->portals[1].exit_x = 70.0f;
  map->portals[1].exit_y = 85.0f;
  map->portals[1].exit_dir_x = 0.0f;
  map->portals[1].exit_dir_y = 1.0f;
  map->portals[1].travel_cost = 15.0f;
  map->portals[1].icon_angle = 1.5f;
  map->portals[1].name_offset = off_ladder;

  map->labels[0].floor_id = 1;
  map->labels[0].size_class = IR_LABEL_NORMAL;
  map->labels[0].flags = 0;
  map->labels[0].text_offset = off_second;
  map->labels[0].x = 20.0f;
  map->labels[0].y = 30.0f;
  map->labels[0].max_width = 120.0f;

  map->labels[1].floor_id = 2;
  map->labels[1].size_class = IR_LABEL_MAJOR;
  map->labels[1].flags = 0;
  map->labels[1].text_offset = off_hall;
  map->labels[1].x = 40.0f;
  map->labels[1].y = 50.0f;
  map->labels[1].max_width = 160.0f;

  map->labels[2].floor_id = 3;
  map->labels[2].size_class = IR_LABEL_SMALL;
  map->labels[2].flags = 0;
  map->labels[2].text_offset = off_attic;
  map->labels[2].x = 60.0f;
  map->labels[2].y = 70.0f;
  map->labels[2].max_width = 80.0f;

  for (i = 0; i < map->nav_vert_count; ++i) {
    map->nav_verts[i].x = (float)i * 10.0f;
    map->nav_verts[i].y = (float)(i % 4u) * 10.0f;
  }

  for (i = 0; i < map->nav_tri_count; ++i) {
    IrNavTri* tri = &map->nav_tris[i];
    uint32_t k;
    tri->v[0] = i * 3u;
    tri->v[1] = i * 3u + 1u;
    tri->v[2] = i * 3u + 2u;
    tri->floor_id = (uint8_t)i;
    for (k = 0; k < 3u; ++k) {
      tri->neighbor[k] = -1;
      tri->edge_kind[k] = IR_EDGE_OPEN;
      tri->edge_ref[k] = -1;
    }
  }
  map->nav_tris[1].edge_kind[0] = IR_EDGE_DOOR;
  map->nav_tris[1].edge_ref[0] = 0;
  map->nav_tris[2].edge_kind[0] = IR_EDGE_STAIR_PORTAL;
  map->nav_tris[2].edge_ref[0] = 0;
  map->nav_tris[2].neighbor[0] = 3;
  map->nav_tris[2].edge_kind[1] = IR_EDGE_VERTICAL_PORTAL;
  map->nav_tris[2].edge_ref[1] = 1;
  map->nav_tris[3].neighbor[2] = 2;
  map->nav_tris[3].edge_kind[2] = IR_EDGE_VERTICAL_PORTAL;
  map->nav_tris[3].edge_ref[2] = 1;

  return true;
}

static bool save_valid_map(const char* path) {
  IrMap map;
  bool ok;

  if (!make_valid_map(&map)) {
    return false;
  }
  ok = ir_map_save(&map, path);
  ir_map_free(&map);
  return ok;
}

static size_t walls_start(const uint8_t* data) {
  return (size_t)IR_MAP_HEADER_SIZE +
         (size_t)get_u32(data + H_FLOOR_COUNT) * IR_FLOOR_RECORD_SIZE;
}

static size_t doors_start(const uint8_t* data) {
  return walls_start(data) +
         (size_t)get_u32(data + H_WALL_COUNT) * IR_WALL_RECORD_SIZE;
}

static size_t nav_tris_start(const uint8_t* data) {
  size_t offset = (size_t)IR_MAP_HEADER_SIZE;
  offset += (size_t)get_u32(data + H_FLOOR_COUNT) * IR_FLOOR_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_WALL_COUNT) * IR_WALL_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_DOOR_COUNT) * IR_DOOR_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_SHUTTER_COUNT) * IR_SHUTTER_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_STAIR_COUNT) * IR_STAIR_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_PORTAL_COUNT) * IR_PORTAL_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_LABEL_COUNT) * IR_LABEL_RECORD_SIZE;
  offset += (size_t)get_u32(data + H_NAV_VERT_COUNT) * IR_NAV_VERT_RECORD_SIZE;
  return offset;
}

static void test_crc32_vectors(void) {
  CHECK(ir_crc32(NULL, 0) == 0u);
  CHECK(ir_crc32("", 0) == 0u);
  CHECK(ir_crc32("123456789", 9) == 0xCBF43926u);
  CHECK(ir_crc32("The quick brown fox jumps over the lazy dog", 43) ==
        0x414FA339u);
}

static void test_round_trip(void) {
  char path[256];
  char path2[256];
  char tmp_path[272];
  IrMap original;
  IrMap loaded = {0};
  uint8_t* file_bytes = NULL;
  uint8_t* resaved_bytes = NULL;
  size_t file_size = 0;
  size_t resaved_size = 0;
  size_t expected_size;
  struct stat info;

  snprintf(path, sizeof path, "%s/round-trip.irmap", g_test_dir);
  snprintf(path2, sizeof path2, "%s/round-trip-2.irmap", g_test_dir);
  snprintf(tmp_path, sizeof tmp_path, "%s.tmp", path);

  CHECK(make_valid_map(&original));
  CHECK(ir_map_save(&original, path));
  CHECK(!original.modified);
  CHECK(!file_exists(tmp_path));
  CHECK(stat(path, &info) == 0);

  expected_size = IR_MAP_HEADER_SIZE;
  expected_size += (size_t)original.floor_count * IR_FLOOR_RECORD_SIZE;
  expected_size += (size_t)original.wall_count * IR_WALL_RECORD_SIZE;
  expected_size += (size_t)original.door_count * IR_DOOR_RECORD_SIZE;
  expected_size += (size_t)original.shutter_count * IR_SHUTTER_RECORD_SIZE;
  expected_size += (size_t)original.stair_count * IR_STAIR_RECORD_SIZE;
  expected_size += (size_t)original.portal_count * IR_PORTAL_RECORD_SIZE;
  expected_size += (size_t)original.label_count * IR_LABEL_RECORD_SIZE;
  expected_size += (size_t)original.nav_vert_count * IR_NAV_VERT_RECORD_SIZE;
  expected_size += (size_t)original.nav_tri_count * IR_NAV_TRI_RECORD_SIZE;
  expected_size += original.string_table_bytes;
  CHECK((size_t)info.st_size == expected_size);

  CHECK(read_all(path, &file_bytes, &file_size));
  CHECK(file_size == expected_size);
  CHECK(memcmp(file_bytes, IR_MAP_MAGIC, IR_MAP_MAGIC_BYTES) == 0);
  CHECK(get_u32(file_bytes + H_VERSION) == IR_MAP_VERSION);
  CHECK(get_u32(file_bytes + H_FLAGS) == 0u);
  CHECK(get_u32(file_bytes + H_FLOOR_COUNT) == IR_MAX_FLOORS);
  CHECK(get_u32(file_bytes + H_WALL_COUNT) == original.wall_count);
  CHECK(get_u32(file_bytes + H_DOOR_COUNT) == original.door_count);
  CHECK(get_u32(file_bytes + H_SHUTTER_COUNT) == original.shutter_count);
  CHECK(get_u32(file_bytes + H_STAIR_COUNT) == original.stair_count);
  CHECK(get_u32(file_bytes + H_PORTAL_COUNT) == original.portal_count);
  CHECK(get_u32(file_bytes + H_LABEL_COUNT) == original.label_count);
  CHECK(get_u32(file_bytes + H_NAV_VERT_COUNT) == original.nav_vert_count);
  CHECK(get_u32(file_bytes + H_NAV_TRI_COUNT) == original.nav_tri_count);
  CHECK(get_u32(file_bytes + H_STRING_BYTES) == original.string_table_bytes);
  CHECK(get_u32(file_bytes + H_SPAWN_FLOOR) == original.player_spawn_floor);
  CHECK(get_u32(file_bytes + H_RESERVED) == 0u);
  CHECK(get_u32(file_bytes + H_CRC) ==
        ir_crc32(file_bytes + 12, file_size - 12));

  CHECK(ir_map_load(&loaded, path));
  CHECK(!loaded.modified);
  CHECK(loaded.flags == original.flags);
  CHECK(loaded.floor_count == original.floor_count);
  CHECK(loaded.wall_count == original.wall_count);
  CHECK(loaded.door_count == original.door_count);
  CHECK(loaded.shutter_count == original.shutter_count);
  CHECK(loaded.stair_count == original.stair_count);
  CHECK(loaded.portal_count == original.portal_count);
  CHECK(loaded.label_count == original.label_count);
  CHECK(loaded.nav_vert_count == original.nav_vert_count);
  CHECK(loaded.nav_tri_count == original.nav_tri_count);
  CHECK(loaded.string_table_bytes == original.string_table_bytes);
  CHECK(loaded.player_spawn_x == original.player_spawn_x);
  CHECK(loaded.player_spawn_y == original.player_spawn_y);
  CHECK(loaded.player_spawn_floor == original.player_spawn_floor);
  CHECK(memcmp(loaded.floors, original.floors, sizeof original.floors) == 0);
  CHECK(memcmp(loaded.walls, original.walls,
               (size_t)original.wall_count * sizeof(IrWall)) == 0);
  CHECK(memcmp(loaded.doors, original.doors,
               (size_t)original.door_count * sizeof(IrDoor)) == 0);
  CHECK(memcmp(loaded.shutters, original.shutters,
               (size_t)original.shutter_count * sizeof(IrShutter)) == 0);
  CHECK(memcmp(loaded.stairs, original.stairs,
               (size_t)original.stair_count * sizeof(IrStair)) == 0);
  CHECK(memcmp(loaded.portals, original.portals,
               (size_t)original.portal_count * sizeof(IrPortal)) == 0);
  CHECK(memcmp(loaded.labels, original.labels,
               (size_t)original.label_count * sizeof(IrLabel)) == 0);
  CHECK(memcmp(loaded.nav_verts, original.nav_verts,
               (size_t)original.nav_vert_count * sizeof(IrNavVert)) == 0);
  CHECK(memcmp(loaded.nav_tris, original.nav_tris,
               (size_t)original.nav_tri_count * sizeof(IrNavTri)) == 0);
  CHECK(memcmp(loaded.string_table, original.string_table,
               original.string_table_bytes) == 0);

  CHECK(ir_map_save(&loaded, path2));
  CHECK(read_all(path2, &resaved_bytes, &resaved_size));
  CHECK(resaved_size == file_size);
  CHECK(memcmp(resaved_bytes, file_bytes, file_size) == 0);

  free(resaved_bytes);
  free(file_bytes);
  ir_map_free(&loaded);
  ir_map_free(&original);
  remove(path);
  remove(path2);
}

static void test_empty_map_round_trip(void) {
  static const char* const short_names[IR_MAX_FLOORS] = {"B", "1F", "2F", "3F"};
  char path[256];
  IrMap empty;
  IrMap loaded = {0};
  uint32_t i;

  snprintf(path, sizeof path, "%s/empty.irmap", g_test_dir);
  memset(&empty, 0, sizeof empty);
  empty.floor_count = IR_MAX_FLOORS;
  empty.player_spawn_x = 1.0f;
  empty.player_spawn_y = 2.0f;
  empty.player_spawn_floor = 0;
  empty.modified = true;
  for (i = 0; i < IR_MAX_FLOORS; ++i) {
    empty.floors[i].id = (uint8_t)i;
    memcpy(empty.floors[i].short_name, short_names[i], strlen(short_names[i]));
    empty.floors[i].bounds_min_x = -1.0f;
    empty.floors[i].bounds_min_y = -1.0f;
    empty.floors[i].bounds_max_x = 1.0f;
    empty.floors[i].bounds_max_y = 1.0f;
    empty.floors[i].first_nav_tri = 0;
    empty.floors[i].nav_tri_count = 0;
  }

  CHECK(ir_map_save(&empty, path));
  CHECK(!empty.modified);
  CHECK(ir_map_load(&loaded, path));
  CHECK(!loaded.modified);
  CHECK(loaded.floor_count == IR_MAX_FLOORS);
  CHECK(loaded.wall_count == 0u);
  CHECK(loaded.door_count == 0u);
  CHECK(loaded.string_table == NULL);
  CHECK(loaded.string_table_bytes == 0u);
  CHECK(loaded.walls == NULL && loaded.nav_tris == NULL);
  CHECK(memcmp(loaded.floors, empty.floors, sizeof empty.floors) == 0);
  ir_map_free(&loaded);
  remove(path);
}

static void test_door_color_mutation_round_trip(void) {
  char path[256];
  IrMap map;
  IrMap loaded = {0};

  snprintf(path, sizeof path, "%s/door-color.irmap", g_test_dir);
  CHECK(save_valid_map(path));
  CHECK(ir_map_load(&map, path));
  CHECK(map.doors[0].color == IR_DOOR_WHITE);
  CHECK(map.doors[1].color == IR_DOOR_BLUE);

  map.doors[0].color = IR_DOOR_RED;
  map.modified = true;
  CHECK(ir_map_save(&map, path));
  CHECK(!map.modified);
  ir_map_free(&map);

  CHECK(ir_map_load(&loaded, path));
  CHECK(!loaded.modified);
  CHECK(loaded.doors[0].color == IR_DOOR_RED);
  CHECK(loaded.doors[1].color == IR_DOOR_BLUE);
  ir_map_free(&loaded);
  remove(path);
}

static void test_crc_corruption_rejected(void) {
  char path[256];
  uint8_t* data = NULL;
  size_t size = 0;
  size_t wall_x0;
  IrMap rejected = {0};

  snprintf(path, sizeof path, "%s/crc-payload.irmap", g_test_dir);
  CHECK(save_valid_map(path));
  CHECK(read_all(path, &data, &size));
  CHECK(size > IR_MAP_HEADER_SIZE);
  wall_x0 = walls_start(data) + 4u;
  data[wall_x0] = (uint8_t)(data[wall_x0] ^ 0x01u);
  CHECK(write_all(path, data, size));
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);
  free(data);
  remove(path);

  snprintf(path, sizeof path, "%s/crc-field.irmap", g_test_dir);
  CHECK(save_valid_map(path));
  CHECK(read_all(path, &data, &size));
  put_u32(data + H_CRC, get_u32(data + H_CRC) ^ 0xFFFFFFFFu);
  CHECK(write_all(path, data, size));
  memset(&rejected, 0, sizeof rejected);
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);
  free(data);
  remove(path);
}

static void mut_magic(uint8_t* data, size_t size) {
  (void)size;
  data[0] = 'X';
}

static void mut_version(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_VERSION, 1u);
}

static void mut_flags(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_FLAGS, 1u);
}

static void mut_header_reserved(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_RESERVED, 1u);
}

static void mut_floor_count(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_FLOOR_COUNT, 3u);
}

static void mut_wall_count_limit(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_WALL_COUNT, IR_MAX_WALLS + 1u);
}

static void mut_spawn_floor(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_SPAWN_FLOOR, 4u);
}

static void mut_nan_spawn(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_SPAWN_X, 0x7FC00000u);
}

static void mut_string_bytes(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + H_STRING_BYTES, get_u32(data + H_STRING_BYTES) + 1u);
}

static void mut_bad_floor_id(uint8_t* data, size_t size) {
  (void)size;
  data[IR_MAP_HEADER_SIZE] = 9u;
}

static void mut_bad_floor_pad(uint8_t* data, size_t size) {
  (void)size;
  data[IR_MAP_HEADER_SIZE + 5u] = 1u;
}

static void mut_bad_floor_nav_range(uint8_t* data, size_t size) {
  (void)size;
  put_u32(
      data + IR_MAP_HEADER_SIZE + 24u, get_u32(data + H_NAV_TRI_COUNT));
}

static void mut_bad_wall_reserved(uint8_t* data, size_t size) {
  (void)size;
  put_u32(data + walls_start(data) + 20u, 1u);
}

static void mut_bad_door_color(uint8_t* data, size_t size) {
  (void)size;
  data[doors_start(data) + 3u] = 3u;
}

static void mut_bad_name_offset(uint8_t* data, size_t size) {
  (void)size;
  put_u32(
      data + doors_start(data) + 4u, get_u32(data + H_STRING_BYTES));
}

static void mut_unterminated_string(uint8_t* data, size_t size) {
  const uint32_t string_bytes = get_u32(data + H_STRING_BYTES);
  if (string_bytes == 0u || size == 0u) {
    return;
  }
  put_u32(data + doors_start(data) + 4u, string_bytes - 1u);
  data[size - 1u] = 'X';
}

static void mut_bad_nav_vert_index(uint8_t* data, size_t size) {
  (void)size;
  put_u32(
      data + nav_tris_start(data), get_u32(data + H_NAV_VERT_COUNT));
}

static void mut_bad_neighbor(uint8_t* data, size_t size) {
  (void)size;
  put_u16(data + nav_tris_start(data) + 12u, 127u);
}

static void mut_bad_edge_kind(uint8_t* data, size_t size) {
  (void)size;
  data[nav_tris_start(data) + 18u] = 4u;
}

static void mut_bad_edge_ref(uint8_t* data, size_t size) {
  (void)size;
  put_u16(data + nav_tris_start(data) + IR_NAV_TRI_RECORD_SIZE + 22u, 2u);
}

typedef void (*IrMutation)(uint8_t* data, size_t size);

static void expect_rejected(const char* name, IrMutation mutate) {
  char path[256];
  uint8_t* data = NULL;
  size_t size = 0;
  IrMap rejected = {0};

  snprintf(path, sizeof path, "%s/%s.irmap", g_test_dir, name);
  CHECK(save_valid_map(path));
  CHECK(read_all(path, &data, &size));
  mutate(data, size);
  fix_crc(data, size);
  CHECK(write_all(path, data, size));
  free(data);
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  CHECK(rejected.wall_count == 0u);
  CHECK(rejected.string_table == NULL);
  ir_map_free(&rejected);
  remove(path);
}

static void test_malformed_rejections(void) {
  expect_rejected("bad-magic", mut_magic);
  expect_rejected("bad-version", mut_version);
  expect_rejected("bad-flags", mut_flags);
  expect_rejected("bad-header-reserved", mut_header_reserved);
  expect_rejected("bad-floor-count", mut_floor_count);
  expect_rejected("bad-wall-count-limit", mut_wall_count_limit);
  expect_rejected("bad-spawn-floor", mut_spawn_floor);
  expect_rejected("bad-spawn-nan", mut_nan_spawn);
  expect_rejected("bad-string-bytes", mut_string_bytes);
  expect_rejected("bad-floor-id", mut_bad_floor_id);
  expect_rejected("bad-floor-pad", mut_bad_floor_pad);
  expect_rejected("bad-floor-nav-range", mut_bad_floor_nav_range);
  expect_rejected("bad-wall-reserved", mut_bad_wall_reserved);
  expect_rejected("bad-door-color", mut_bad_door_color);
  expect_rejected("bad-name-offset", mut_bad_name_offset);
  expect_rejected("unterminated-string", mut_unterminated_string);
  expect_rejected("bad-nav-vert-index", mut_bad_nav_vert_index);
  expect_rejected("bad-neighbor", mut_bad_neighbor);
  expect_rejected("bad-edge-kind", mut_bad_edge_kind);
  expect_rejected("bad-edge-ref", mut_bad_edge_ref);
}

static void test_truncated_and_oversized_rejected(void) {
  char path[256];
  uint8_t* data = NULL;
  size_t size = 0;
  uint8_t* bigger;
  IrMap rejected = {0};

  snprintf(path, sizeof path, "%s/size-mismatch.irmap", g_test_dir);
  CHECK(save_valid_map(path));
  CHECK(read_all(path, &data, &size));
  CHECK(size > IR_MAP_HEADER_SIZE);

  CHECK(write_all(path, data, size - 1u));
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);

  bigger = (uint8_t*)malloc(size + 1u);
  CHECK(bigger != NULL);
  memcpy(bigger, data, size);
  bigger[size] = 0u;
  CHECK(write_all(path, bigger, size + 1u));
  free(bigger);
  memset(&rejected, 0, sizeof rejected);
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);

  CHECK(write_all(path, data, 71u));
  memset(&rejected, 0, sizeof rejected);
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);

  CHECK(write_all(path, data, 0u));
  memset(&rejected, 0, sizeof rejected);
  CHECK(!ir_map_load(&rejected, path));
  CHECK(rejected.floor_count == 0u);
  ir_map_free(&rejected);

  free(data);
  remove(path);
}

static void test_atomic_tmp_cleanup(void) {
  char path[256];
  char tmp_path[272];
  IrMap map;

  snprintf(path, sizeof path, "%s/atomic.irmap", g_test_dir);
  snprintf(tmp_path, sizeof tmp_path, "%s.tmp", path);

  CHECK(save_valid_map(path));
  CHECK(!file_exists(tmp_path));
  CHECK(remove(path) == 0);

  CHECK(mkdir(path, 0700) == 0);
  CHECK(make_valid_map(&map));
  map.modified = true;
  CHECK(!ir_map_save(&map, path));
  CHECK(map.modified);
  CHECK(!file_exists(tmp_path));
  ir_map_free(&map);
  CHECK(rmdir(path) == 0);
}

static void test_invalid_map_save_rejected(void) {
  char path[256];
  char tmp_path[272];
  IrMap map;

  snprintf(path, sizeof path, "%s/invalid-save.irmap", g_test_dir);
  snprintf(tmp_path, sizeof tmp_path, "%s.tmp", path);
  CHECK(make_valid_map(&map));
  map.nav_tris[0].v[0] = map.nav_vert_count;
  map.modified = true;
  CHECK(!ir_map_save(&map, path));
  CHECK(map.modified);
  CHECK(!file_exists(path));
  CHECK(!file_exists(tmp_path));
  ir_map_free(&map);
}

static void test_bad_arguments(void) {
  char path[256];
  IrMap map = {0};

  snprintf(path, sizeof path, "%s/never-created.irmap", g_test_dir);
  CHECK(!ir_map_load(&map, path));
  CHECK(map.floor_count == 0u);
  CHECK(!ir_map_load(NULL, path));
  CHECK(!ir_map_load(&map, NULL));
  CHECK(map.floor_count == 0u);
  CHECK(!ir_map_save(NULL, path));
  CHECK(!ir_map_save(&map, path));
  CHECK(!ir_map_save(&map, NULL));
  CHECK(!file_exists(path));
  ir_map_free(&map);
  ir_map_free(NULL);
}

int main(void) {
  char dir_template[] = "/tmp/ir_map_io_test_XXXXXX";
  char* created = mkdtemp(dir_template);

  if (created == NULL) {
    perror("mkdtemp");
    return 1;
  }
  snprintf(g_test_dir, sizeof g_test_dir, "%s", created);

  test_crc32_vectors();
  test_round_trip();
  test_empty_map_round_trip();
  test_door_color_mutation_round_trip();
  test_crc_corruption_rejected();
  test_malformed_rejections();
  test_truncated_and_oversized_rejected();
  test_atomic_tmp_cleanup();
  test_invalid_map_save_rejected();
  test_bad_arguments();

  if (rmdir(g_test_dir) != 0) {
    perror("rmdir");
    g_failures += 1;
  }
  if (g_failures == 0) {
    printf("test_map_io: all tests passed\n");
    return 0;
  }
  printf("test_map_io: %d check(s) failed\n", g_failures);
  return 1;
}
