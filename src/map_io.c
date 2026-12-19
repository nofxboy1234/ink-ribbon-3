#define _POSIX_C_SOURCE 200809L

#include "map_io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
  Byte-level little-endian serializer/deserializer for the v2 .irmap format.
  No runtime struct is ever written or read as a raw object: every field is
  encoded field-by-field so padding, host endianness and compiler layout cannot
  leak into the file.
*/

typedef struct IrWriter {
  uint8_t* data;
  size_t capacity;
  size_t pos;
  bool ok;
} IrWriter;

typedef struct IrReader {
  const uint8_t* data;
  size_t size;
  size_t pos;
  bool ok;
} IrReader;

static uint32_t ir_get_u32(const uint8_t* bytes) {
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static void ir_put_u32(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)(value & 0xFFu);
  bytes[1] = (uint8_t)((value >> 8) & 0xFFu);
  bytes[2] = (uint8_t)((value >> 16) & 0xFFu);
  bytes[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static float ir_get_f32(const uint8_t* bytes) {
  const uint32_t bits = ir_get_u32(bytes);
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static void ir_w_bytes(IrWriter* writer, const void* source, size_t count) {
  if (!writer->ok || count > writer->capacity - writer->pos) {
    writer->ok = false;
    return;
  }
  if (count > 0) {
    memcpy(writer->data + writer->pos, source, count);
  }
  writer->pos += count;
}

static void ir_w_u8(IrWriter* writer, uint8_t value) {
  if (!writer->ok || writer->pos >= writer->capacity) {
    writer->ok = false;
    return;
  }
  writer->data[writer->pos] = value;
  writer->pos += 1;
}

static void ir_w_u16(IrWriter* writer, uint16_t value) {
  uint8_t bytes[2];
  bytes[0] = (uint8_t)(value & 0xFFu);
  bytes[1] = (uint8_t)((value >> 8) & 0xFFu);
  ir_w_bytes(writer, bytes, sizeof bytes);
}

static void ir_w_u32(IrWriter* writer, uint32_t value) {
  uint8_t bytes[4];
  ir_put_u32(bytes, value);
  ir_w_bytes(writer, bytes, sizeof bytes);
}

static void ir_w_i16(IrWriter* writer, int16_t value) {
  uint16_t raw;
  memcpy(&raw, &value, sizeof raw);
  ir_w_u16(writer, raw);
}

static inline void ir_w_i32(IrWriter* writer, int32_t value) {
  uint32_t raw;
  memcpy(&raw, &value, sizeof raw);
  ir_w_u32(writer, raw);
}

static void ir_w_f32(IrWriter* writer, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  ir_w_u32(writer, bits);
}

static void ir_r_bytes(IrReader* reader, void* destination, size_t count) {
  if (!reader->ok || count > reader->size - reader->pos) {
    reader->ok = false;
    return;
  }
  if (count > 0) {
    memcpy(destination, reader->data + reader->pos, count);
  }
  reader->pos += count;
}

static uint8_t ir_r_u8(IrReader* reader) {
  uint8_t value;
  if (!reader->ok || reader->pos >= reader->size) {
    reader->ok = false;
    return 0;
  }
  value = reader->data[reader->pos];
  reader->pos += 1;
  return value;
}

static uint16_t ir_r_u16(IrReader* reader) {
  uint8_t bytes[2] = {0, 0};
  ir_r_bytes(reader, bytes, sizeof bytes);
  return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
}

static uint32_t ir_r_u32(IrReader* reader) {
  uint8_t bytes[4] = {0, 0, 0, 0};
  ir_r_bytes(reader, bytes, sizeof bytes);
  return ir_get_u32(bytes);
}

static int16_t ir_r_i16(IrReader* reader) {
  const uint16_t raw = ir_r_u16(reader);
  int16_t value;
  memcpy(&value, &raw, sizeof value);
  return value;
}

static inline int32_t ir_r_i32(IrReader* reader) {
  const uint32_t raw = ir_r_u32(reader);
  int32_t value;
  memcpy(&value, &raw, sizeof value);
  return value;
}

static float ir_r_f32(IrReader* reader) {
  const uint32_t bits = ir_r_u32(reader);
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static void ir_write_floor(IrWriter* writer, const IrFloor* floor) {
  ir_w_u8(writer, floor->id);
  ir_w_bytes(writer, floor->short_name, sizeof floor->short_name);
  ir_w_bytes(writer, floor->pad, sizeof floor->pad);
  ir_w_f32(writer, floor->bounds_min_x);
  ir_w_f32(writer, floor->bounds_min_y);
  ir_w_f32(writer, floor->bounds_max_x);
  ir_w_f32(writer, floor->bounds_max_y);
  ir_w_u32(writer, floor->first_nav_tri);
  ir_w_u32(writer, floor->nav_tri_count);
}

static void ir_read_floor(IrReader* reader, IrFloor* floor) {
  floor->id = ir_r_u8(reader);
  ir_r_bytes(reader, floor->short_name, sizeof floor->short_name);
  ir_r_bytes(reader, floor->pad, sizeof floor->pad);
  floor->bounds_min_x = ir_r_f32(reader);
  floor->bounds_min_y = ir_r_f32(reader);
  floor->bounds_max_x = ir_r_f32(reader);
  floor->bounds_max_y = ir_r_f32(reader);
  floor->first_nav_tri = ir_r_u32(reader);
  floor->nav_tri_count = ir_r_u32(reader);
}

static void ir_write_wall(IrWriter* writer, const IrWall* wall) {
  ir_w_u8(writer, wall->floor_id);
  ir_w_u8(writer, wall->wall_kind);
  ir_w_u16(writer, wall->flags);
  ir_w_f32(writer, wall->x0);
  ir_w_f32(writer, wall->y0);
  ir_w_f32(writer, wall->x1);
  ir_w_f32(writer, wall->y1);
  ir_w_u32(writer, wall->reserved);
}

static void ir_read_wall(IrReader* reader, IrWall* wall) {
  wall->floor_id = ir_r_u8(reader);
  wall->wall_kind = ir_r_u8(reader);
  wall->flags = ir_r_u16(reader);
  wall->x0 = ir_r_f32(reader);
  wall->y0 = ir_r_f32(reader);
  wall->x1 = ir_r_f32(reader);
  wall->y1 = ir_r_f32(reader);
  wall->reserved = ir_r_u32(reader);
}

static void ir_write_door(IrWriter* writer, const IrDoor* door) {
  ir_w_u16(writer, door->id);
  ir_w_u8(writer, door->floor_id);
  ir_w_u8(writer, door->color);
  ir_w_u32(writer, door->name_offset);
  ir_w_f32(writer, door->x0);
  ir_w_f32(writer, door->y0);
  ir_w_f32(writer, door->x1);
  ir_w_f32(writer, door->y1);
  ir_w_f32(writer, door->nx);
  ir_w_f32(writer, door->ny);
  ir_w_u16(writer, door->room_a_label_id);
  ir_w_u16(writer, door->room_b_label_id);
}

static void ir_read_door(IrReader* reader, IrDoor* door) {
  door->id = ir_r_u16(reader);
  door->floor_id = ir_r_u8(reader);
  door->color = ir_r_u8(reader);
  door->name_offset = ir_r_u32(reader);
  door->x0 = ir_r_f32(reader);
  door->y0 = ir_r_f32(reader);
  door->x1 = ir_r_f32(reader);
  door->y1 = ir_r_f32(reader);
  door->nx = ir_r_f32(reader);
  door->ny = ir_r_f32(reader);
  door->room_a_label_id = ir_r_u16(reader);
  door->room_b_label_id = ir_r_u16(reader);
}

static void ir_write_shutter(IrWriter* writer, const IrShutter* shutter) {
  ir_w_u16(writer, shutter->id);
  ir_w_u8(writer, shutter->floor_id);
  ir_w_u8(writer, shutter->reserved_u8);
  ir_w_f32(writer, shutter->x0);
  ir_w_f32(writer, shutter->y0);
  ir_w_f32(writer, shutter->x1);
  ir_w_f32(writer, shutter->y1);
  ir_w_f32(writer, shutter->thickness);
}

static void ir_read_shutter(IrReader* reader, IrShutter* shutter) {
  shutter->id = ir_r_u16(reader);
  shutter->floor_id = ir_r_u8(reader);
  shutter->reserved_u8 = ir_r_u8(reader);
  shutter->x0 = ir_r_f32(reader);
  shutter->y0 = ir_r_f32(reader);
  shutter->x1 = ir_r_f32(reader);
  shutter->y1 = ir_r_f32(reader);
  shutter->thickness = ir_r_f32(reader);
}

static void ir_write_stair(IrWriter* writer, const IrStair* stair) {
  uint32_t i;
  ir_w_u16(writer, stair->id);
  ir_w_u8(writer, stair->floor_id);
  ir_w_u8(writer, stair->target_floor_id);
  ir_w_u8(writer, stair->shape);
  ir_w_u8(writer, stair->flags);
  ir_w_u8(writer, stair->tread_count);
  ir_w_u8(writer, stair->reserved_u8);
  ir_w_u16(writer, stair->paired_stair_id);
  ir_w_u16(writer, stair->reserved_u16);
  for (i = 0; i < 4; ++i) {
    ir_w_f32(writer, stair->quad_x[i]);
  }
  for (i = 0; i < 4; ++i) {
    ir_w_f32(writer, stair->quad_y[i]);
  }
  ir_w_f32(writer, stair->arc_cx);
  ir_w_f32(writer, stair->arc_cy);
  ir_w_f32(writer, stair->arc_inner_r);
  ir_w_f32(writer, stair->arc_outer_r);
  ir_w_f32(writer, stair->arc_angle_start);
  ir_w_f32(writer, stair->arc_angle_end);
  ir_w_f32(writer, stair->exit_x);
  ir_w_f32(writer, stair->exit_y);
  ir_w_f32(writer, stair->exit_dir_x);
  ir_w_f32(writer, stair->exit_dir_y);
  ir_w_f32(writer, stair->travel_cost);
  ir_w_bytes(writer, stair->reserved_pad, sizeof stair->reserved_pad);
}

static void ir_read_stair(IrReader* reader, IrStair* stair) {
  uint32_t i;
  stair->id = ir_r_u16(reader);
  stair->floor_id = ir_r_u8(reader);
  stair->target_floor_id = ir_r_u8(reader);
  stair->shape = ir_r_u8(reader);
  stair->flags = ir_r_u8(reader);
  stair->tread_count = ir_r_u8(reader);
  stair->reserved_u8 = ir_r_u8(reader);
  stair->paired_stair_id = ir_r_u16(reader);
  stair->reserved_u16 = ir_r_u16(reader);
  for (i = 0; i < 4; ++i) {
    stair->quad_x[i] = ir_r_f32(reader);
  }
  for (i = 0; i < 4; ++i) {
    stair->quad_y[i] = ir_r_f32(reader);
  }
  stair->arc_cx = ir_r_f32(reader);
  stair->arc_cy = ir_r_f32(reader);
  stair->arc_inner_r = ir_r_f32(reader);
  stair->arc_outer_r = ir_r_f32(reader);
  stair->arc_angle_start = ir_r_f32(reader);
  stair->arc_angle_end = ir_r_f32(reader);
  stair->exit_x = ir_r_f32(reader);
  stair->exit_y = ir_r_f32(reader);
  stair->exit_dir_x = ir_r_f32(reader);
  stair->exit_dir_y = ir_r_f32(reader);
  stair->travel_cost = ir_r_f32(reader);
  ir_r_bytes(reader, stair->reserved_pad, sizeof stair->reserved_pad);
}

static void ir_write_portal(IrWriter* writer, const IrPortal* portal) {
  ir_w_u16(writer, portal->id);
  ir_w_u8(writer, portal->floor_id);
  ir_w_u8(writer, portal->target_floor_id);
  ir_w_u8(writer, portal->portal_kind);
  ir_w_u8(writer, portal->reserved_u8);
  ir_w_u16(writer, portal->paired_portal_id);
  ir_w_f32(writer, portal->x);
  ir_w_f32(writer, portal->y);
  ir_w_f32(writer, portal->radius);
  ir_w_f32(writer, portal->exit_x);
  ir_w_f32(writer, portal->exit_y);
  ir_w_f32(writer, portal->exit_dir_x);
  ir_w_f32(writer, portal->exit_dir_y);
  ir_w_f32(writer, portal->travel_cost);
  ir_w_f32(writer, portal->icon_angle);
  ir_w_u32(writer, portal->name_offset);
}

static void ir_read_portal(IrReader* reader, IrPortal* portal) {
  portal->id = ir_r_u16(reader);
  portal->floor_id = ir_r_u8(reader);
  portal->target_floor_id = ir_r_u8(reader);
  portal->portal_kind = ir_r_u8(reader);
  portal->reserved_u8 = ir_r_u8(reader);
  portal->paired_portal_id = ir_r_u16(reader);
  portal->x = ir_r_f32(reader);
  portal->y = ir_r_f32(reader);
  portal->radius = ir_r_f32(reader);
  portal->exit_x = ir_r_f32(reader);
  portal->exit_y = ir_r_f32(reader);
  portal->exit_dir_x = ir_r_f32(reader);
  portal->exit_dir_y = ir_r_f32(reader);
  portal->travel_cost = ir_r_f32(reader);
  portal->icon_angle = ir_r_f32(reader);
  portal->name_offset = ir_r_u32(reader);
}

static void ir_write_label(IrWriter* writer, const IrLabel* label) {
  ir_w_u8(writer, label->floor_id);
  ir_w_u8(writer, label->size_class);
  ir_w_u16(writer, label->flags);
  ir_w_u32(writer, label->text_offset);
  ir_w_f32(writer, label->x);
  ir_w_f32(writer, label->y);
  ir_w_f32(writer, label->max_width);
}

static void ir_read_label(IrReader* reader, IrLabel* label) {
  label->floor_id = ir_r_u8(reader);
  label->size_class = ir_r_u8(reader);
  label->flags = ir_r_u16(reader);
  label->text_offset = ir_r_u32(reader);
  label->x = ir_r_f32(reader);
  label->y = ir_r_f32(reader);
  label->max_width = ir_r_f32(reader);
}

static void ir_write_nav_vert(IrWriter* writer, const IrNavVert* vert) {
  ir_w_f32(writer, vert->x);
  ir_w_f32(writer, vert->y);
}

static void ir_read_nav_vert(IrReader* reader, IrNavVert* vert) {
  vert->x = ir_r_f32(reader);
  vert->y = ir_r_f32(reader);
}

static void ir_write_nav_tri(IrWriter* writer, const IrNavTri* tri) {
  uint32_t i;
  for (i = 0; i < 3; ++i) {
    ir_w_u32(writer, tri->v[i]);
  }
  for (i = 0; i < 3; ++i) {
    ir_w_i16(writer, tri->neighbor[i]);
  }
  for (i = 0; i < 3; ++i) {
    ir_w_u8(writer, tri->edge_kind[i]);
  }
  ir_w_u8(writer, tri->floor_id);
  for (i = 0; i < 3; ++i) {
    ir_w_i16(writer, tri->edge_ref[i]);
  }
}

static void ir_read_nav_tri(IrReader* reader, IrNavTri* tri) {
  uint32_t i;
  for (i = 0; i < 3; ++i) {
    tri->v[i] = ir_r_u32(reader);
  }
  for (i = 0; i < 3; ++i) {
    tri->neighbor[i] = ir_r_i16(reader);
  }
  for (i = 0; i < 3; ++i) {
    tri->edge_kind[i] = ir_r_u8(reader);
  }
  tri->floor_id = ir_r_u8(reader);
  for (i = 0; i < 3; ++i) {
    tri->edge_ref[i] = ir_r_i16(reader);
  }
}

static void ir_write_header(IrWriter* writer, const IrMap* map) {
  ir_w_bytes(writer, IR_MAP_MAGIC, IR_MAP_MAGIC_BYTES);
  ir_w_u32(writer, IR_MAP_VERSION);
  ir_w_u32(writer, 0u); /* crc32, patched after the payload is serialized */
  ir_w_u32(writer, map->flags);
  ir_w_u32(writer, map->floor_count);
  ir_w_u32(writer, map->wall_count);
  ir_w_u32(writer, map->door_count);
  ir_w_u32(writer, map->shutter_count);
  ir_w_u32(writer, map->stair_count);
  ir_w_u32(writer, map->portal_count);
  ir_w_u32(writer, map->label_count);
  ir_w_u32(writer, map->nav_vert_count);
  ir_w_u32(writer, map->nav_tri_count);
  ir_w_u32(writer, map->string_table_bytes);
  ir_w_f32(writer, map->player_spawn_x);
  ir_w_f32(writer, map->player_spawn_y);
  ir_w_u32(writer, map->player_spawn_floor);
  ir_w_u32(writer, 0u); /* reserved */
}

static bool ir_is_finite(float value) {
  return isfinite(value) != 0;
}

static bool ir_all_finite(const float* values, size_t count) {
  size_t i;
  for (i = 0; i < count; ++i) {
    if (!ir_is_finite(values[i])) {
      return false;
    }
  }
  return true;
}

static bool ir_valid_string(const IrMap* map, uint32_t offset) {
  if (map->string_table == NULL || map->string_table_bytes == 0u) {
    return false;
  }
  if (offset >= map->string_table_bytes) {
    return false;
  }
  return memchr(
      map->string_table + offset,
      '\0',
      (size_t)(map->string_table_bytes - offset)) != NULL;
}

static bool ir_counts_within_limits(const IrMap* map) {
  return map->floor_count >= 1u &&
         map->floor_count <= IR_MAX_FLOORS &&
         map->wall_count <= IR_MAX_WALLS &&
         map->door_count <= IR_MAX_DOORS &&
         map->shutter_count <= IR_MAX_SHUTTERS &&
         map->stair_count <= IR_MAX_STAIRS &&
         map->portal_count <= IR_MAX_PORTALS &&
         map->label_count <= IR_MAX_LABELS &&
         map->nav_vert_count <= IR_MAX_NAV_VERTS &&
         map->nav_tri_count <= IR_MAX_NAV_TRIS &&
         map->string_table_bytes <= IR_MAX_STRING_TABLE_BYTES;
}

static bool ir_validate_map(const IrMap* map) {
  uint32_t i;
  uint32_t k;

  if (map == NULL) {
    return false;
  }
  if (map->flags != 0u || !ir_counts_within_limits(map)) {
    return false;
  }
  if (map->player_spawn_floor >= map->floor_count ||
      !ir_is_finite(map->player_spawn_x) ||
      !ir_is_finite(map->player_spawn_y)) {
    return false;
  }
  if ((map->wall_count > 0u && map->walls == NULL) ||
      (map->door_count > 0u && map->doors == NULL) ||
      (map->shutter_count > 0u && map->shutters == NULL) ||
      (map->stair_count > 0u && map->stairs == NULL) ||
      (map->portal_count > 0u && map->portals == NULL) ||
      (map->label_count > 0u && map->labels == NULL) ||
      (map->nav_vert_count > 0u && map->nav_verts == NULL) ||
      (map->nav_tri_count > 0u && map->nav_tris == NULL) ||
      (map->string_table_bytes > 0u && map->string_table == NULL)) {
    return false;
  }

  for (i = 0; i < map->floor_count; ++i) {
    const IrFloor* floor = &map->floors[i];
    if ((uint32_t)floor->id != i) {
      return false;
    }
    if (memchr(floor->short_name, '\0', sizeof floor->short_name) == NULL) {
      return false;
    }
    if (floor->pad[0] != 0 || floor->pad[1] != 0 || floor->pad[2] != 0) {
      return false;
    }
    if (!ir_is_finite(floor->bounds_min_x) ||
        !ir_is_finite(floor->bounds_min_y) ||
        !ir_is_finite(floor->bounds_max_x) ||
        !ir_is_finite(floor->bounds_max_y)) {
      return false;
    }
    if ((uint64_t)floor->first_nav_tri + (uint64_t)floor->nav_tri_count >
        (uint64_t)map->nav_tri_count) {
      return false;
    }
  }

  for (i = 0; i < map->wall_count; ++i) {
    const IrWall* wall = &map->walls[i];
    if ((uint32_t)wall->floor_id >= map->floor_count ||
        wall->wall_kind > IR_WALL_STAIR_RAILING ||
        !ir_is_finite(wall->x0) || !ir_is_finite(wall->y0) ||
        !ir_is_finite(wall->x1) || !ir_is_finite(wall->y1) ||
        wall->reserved != 0u) {
      return false;
    }
  }

  for (i = 0; i < map->door_count; ++i) {
    const IrDoor* door = &map->doors[i];
    if ((uint32_t)door->id >= map->door_count ||
        (uint32_t)door->floor_id >= map->floor_count ||
        door->color > IR_DOOR_BLUE ||
        !ir_is_finite(door->x0) || !ir_is_finite(door->y0) ||
        !ir_is_finite(door->x1) || !ir_is_finite(door->y1) ||
        !ir_is_finite(door->nx) || !ir_is_finite(door->ny) ||
        !ir_valid_string(map, door->name_offset)) {
      return false;
    }
    if (door->room_a_label_id != (uint16_t)IR_NO_ID &&
        (uint32_t)door->room_a_label_id >= map->label_count) {
      return false;
    }
    if (door->room_b_label_id != (uint16_t)IR_NO_ID &&
        (uint32_t)door->room_b_label_id >= map->label_count) {
      return false;
    }
  }

  for (i = 0; i < map->shutter_count; ++i) {
    const IrShutter* shutter = &map->shutters[i];
    if ((uint32_t)shutter->id >= map->shutter_count ||
        (uint32_t)shutter->floor_id >= map->floor_count ||
        !ir_is_finite(shutter->x0) || !ir_is_finite(shutter->y0) ||
        !ir_is_finite(shutter->x1) || !ir_is_finite(shutter->y1) ||
        !ir_is_finite(shutter->thickness) ||
        shutter->reserved_u8 != 0) {
      return false;
    }
  }

  for (i = 0; i < map->stair_count; ++i) {
    const IrStair* stair = &map->stairs[i];
    if ((uint32_t)stair->id >= map->stair_count ||
        (uint32_t)stair->floor_id >= map->floor_count ||
        (uint32_t)stair->target_floor_id >= map->floor_count ||
        stair->shape > IR_STAIR_CURVED_ARC ||
        (stair->flags & (uint8_t)~IR_STAIR_FLAG_FLOOR_TRANSITION) != 0 ||
        stair->reserved_u8 != 0 ||
        stair->reserved_u16 != 0u ||
        !ir_all_finite(stair->quad_x, 4) ||
        !ir_all_finite(stair->quad_y, 4) ||
        !ir_is_finite(stair->arc_cx) ||
        !ir_is_finite(stair->arc_cy) ||
        !ir_is_finite(stair->arc_inner_r) ||
        !ir_is_finite(stair->arc_outer_r) ||
        !ir_is_finite(stair->arc_angle_start) ||
        !ir_is_finite(stair->arc_angle_end) ||
        !ir_is_finite(stair->exit_x) ||
        !ir_is_finite(stair->exit_y) ||
        !ir_is_finite(stair->exit_dir_x) ||
        !ir_is_finite(stair->exit_dir_y) ||
        !ir_is_finite(stair->travel_cost)) {
      return false;
    }
    if (stair->paired_stair_id != (uint16_t)IR_NO_ID &&
        (uint32_t)stair->paired_stair_id >= map->stair_count) {
      return false;
    }
    for (k = 0; k < (uint32_t)sizeof stair->reserved_pad; ++k) {
      if (stair->reserved_pad[k] != 0) {
        return false;
      }
    }
  }

  for (i = 0; i < map->portal_count; ++i) {
    const IrPortal* portal = &map->portals[i];
    if ((uint32_t)portal->id >= map->portal_count ||
        (uint32_t)portal->floor_id >= map->floor_count ||
        (uint32_t)portal->target_floor_id >= map->floor_count ||
        portal->portal_kind > IR_PORTAL_LADDER ||
        portal->reserved_u8 != 0 ||
        !ir_is_finite(portal->x) ||
        !ir_is_finite(portal->y) ||
        !ir_is_finite(portal->radius) ||
        !ir_is_finite(portal->exit_x) ||
        !ir_is_finite(portal->exit_y) ||
        !ir_is_finite(portal->exit_dir_x) ||
        !ir_is_finite(portal->exit_dir_y) ||
        !ir_is_finite(portal->travel_cost) ||
        !ir_is_finite(portal->icon_angle) ||
        !ir_valid_string(map, portal->name_offset)) {
      return false;
    }
    if (portal->paired_portal_id != (uint16_t)IR_NO_ID &&
        (uint32_t)portal->paired_portal_id >= map->portal_count) {
      return false;
    }
  }

  for (i = 0; i < map->label_count; ++i) {
    const IrLabel* label = &map->labels[i];
    if ((uint32_t)label->floor_id >= map->floor_count ||
        label->size_class > IR_LABEL_MAJOR ||
        !ir_is_finite(label->x) ||
        !ir_is_finite(label->y) ||
        !ir_is_finite(label->max_width) ||
        !ir_valid_string(map, label->text_offset)) {
      return false;
    }
  }

  for (i = 0; i < map->nav_vert_count; ++i) {
    if (!ir_is_finite(map->nav_verts[i].x) ||
        !ir_is_finite(map->nav_verts[i].y)) {
      return false;
    }
  }

  for (i = 0; i < map->nav_tri_count; ++i) {
    const IrNavTri* tri = &map->nav_tris[i];
    if ((uint32_t)tri->floor_id >= map->floor_count) {
      return false;
    }
    for (k = 0; k < 3; ++k) {
      const int16_t neighbor = tri->neighbor[k];
      const int16_t ref = tri->edge_ref[k];
      if (tri->v[k] >= map->nav_vert_count) {
        return false;
      }
      if (neighbor < -1 ||
          (neighbor >= 0 && (uint32_t)neighbor >= map->nav_tri_count)) {
        return false;
      }
      if (tri->edge_kind[k] > IR_EDGE_VERTICAL_PORTAL) {
        return false;
      }
      switch (tri->edge_kind[k]) {
        case IR_EDGE_OPEN:
          if (ref != -1) {
            return false;
          }
          break;
        case IR_EDGE_DOOR:
          if (ref < 0 || (uint32_t)ref >= map->door_count) {
            return false;
          }
          break;
        case IR_EDGE_STAIR_PORTAL:
          if (ref < 0 || (uint32_t)ref >= map->stair_count) {
            return false;
          }
          break;
        case IR_EDGE_VERTICAL_PORTAL:
          if (ref < 0 || (uint32_t)ref >= map->portal_count) {
            return false;
          }
          break;
        default:
          return false;
      }
    }
  }

  return true;
}

static bool ir_expected_file_size(const IrMap* map, size_t* out_size) {
  uint64_t total = IR_MAP_HEADER_SIZE;
  total += (uint64_t)map->floor_count * IR_FLOOR_RECORD_SIZE;
  total += (uint64_t)map->wall_count * IR_WALL_RECORD_SIZE;
  total += (uint64_t)map->door_count * IR_DOOR_RECORD_SIZE;
  total += (uint64_t)map->shutter_count * IR_SHUTTER_RECORD_SIZE;
  total += (uint64_t)map->stair_count * IR_STAIR_RECORD_SIZE;
  total += (uint64_t)map->portal_count * IR_PORTAL_RECORD_SIZE;
  total += (uint64_t)map->label_count * IR_LABEL_RECORD_SIZE;
  total += (uint64_t)map->nav_vert_count * IR_NAV_VERT_RECORD_SIZE;
  total += (uint64_t)map->nav_tri_count * IR_NAV_TRI_RECORD_SIZE;
  total += (uint64_t)map->string_table_bytes;
  if (total > IR_MAP_MAX_FILE_BYTES) {
    return false;
  }
  *out_size = (size_t)total;
  return true;
}

static void* ir_alloc_array(size_t count, size_t element_size) {
  if (count == 0) {
    return NULL;
  }
  if (element_size != 0 && count > SIZE_MAX / element_size) {
    return NULL;
  }
  return calloc(count, element_size);
}

static bool ir_parse_map_arrays(
    IrMap* map, const uint8_t* data, size_t file_size) {
  IrReader reader;
  uint32_t i;

  reader.data = data;
  reader.size = file_size;
  reader.pos = IR_MAP_HEADER_SIZE;
  reader.ok = true;

  for (i = 0; i < map->floor_count; ++i) {
    ir_read_floor(&reader, &map->floors[i]);
  }
  for (i = 0; i < map->wall_count; ++i) {
    ir_read_wall(&reader, &map->walls[i]);
  }
  for (i = 0; i < map->door_count; ++i) {
    ir_read_door(&reader, &map->doors[i]);
  }
  for (i = 0; i < map->shutter_count; ++i) {
    ir_read_shutter(&reader, &map->shutters[i]);
  }
  for (i = 0; i < map->stair_count; ++i) {
    ir_read_stair(&reader, &map->stairs[i]);
  }
  for (i = 0; i < map->portal_count; ++i) {
    ir_read_portal(&reader, &map->portals[i]);
  }
  for (i = 0; i < map->label_count; ++i) {
    ir_read_label(&reader, &map->labels[i]);
  }
  for (i = 0; i < map->nav_vert_count; ++i) {
    ir_read_nav_vert(&reader, &map->nav_verts[i]);
  }
  for (i = 0; i < map->nav_tri_count; ++i) {
    ir_read_nav_tri(&reader, &map->nav_tris[i]);
  }

  if (!reader.ok) {
    return false;
  }
  if (map->string_table_bytes > 0u) {
    if ((size_t)map->string_table_bytes > file_size - reader.pos) {
      return false;
    }
    map->string_table = (char*)malloc((size_t)map->string_table_bytes);
    if (map->string_table == NULL) {
      return false;
    }
    memcpy(
        map->string_table,
        data + reader.pos,
        (size_t)map->string_table_bytes);
    reader.pos += map->string_table_bytes;
  }
  return reader.pos == file_size;
}

static char* ir_make_tmp_path(const char* path) {
  const size_t path_length = strlen(path);
  char* tmp_path;
  if (path_length > SIZE_MAX - 5u) {
    return NULL;
  }
  tmp_path = (char*)malloc(path_length + 5u);
  if (tmp_path == NULL) {
    return NULL;
  }
  memcpy(tmp_path, path, path_length);
  memcpy(tmp_path + path_length, ".tmp", 5u);
  return tmp_path;
}

static uint8_t* ir_read_file(const char* path, size_t* out_size) {
  FILE* file = fopen(path, "rb");
  long end;
  size_t file_size;
  uint8_t* data;

  if (file == NULL) {
    return NULL;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return NULL;
  }
  end = ftell(file);
  if (end < 0 || (uint64_t)end > IR_MAP_MAX_FILE_BYTES) {
    fclose(file);
    return NULL;
  }
  if (fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return NULL;
  }
  file_size = (size_t)end;
  data = (uint8_t*)malloc(file_size > 0u ? file_size : 1u);
  if (data == NULL) {
    fclose(file);
    return NULL;
  }
  if (file_size > 0u && fread(data, 1, file_size, file) != file_size) {
    free(data);
    fclose(file);
    return NULL;
  }
  if (fclose(file) != 0) {
    free(data);
    return NULL;
  }
  *out_size = file_size;
  return data;
}

uint32_t ir_crc32(const void* data, size_t size) {
  const uint8_t* bytes = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  size_t i;

  if (data == NULL) {
    return 0u;
  }
  for (i = 0; i < size; ++i) {
    unsigned bit;
    crc ^= (uint32_t)bytes[i];
    for (bit = 0; bit < 8u; ++bit) {
      const uint32_t mask = 0u - (crc & 1u);
      crc = (crc >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

void ir_map_free(IrMap* map) {
  if (map == NULL) {
    return;
  }
  free(map->walls);
  free(map->doors);
  free(map->shutters);
  free(map->stairs);
  free(map->portals);
  free(map->labels);
  free(map->nav_verts);
  free(map->nav_tris);
  free(map->string_table);
  memset(map, 0, sizeof *map);
}

bool ir_map_load(IrMap* out, const char* path) {
  uint8_t* data = NULL;
  size_t file_size = 0;
  size_t expected_size = 0;
  uint32_t version;
  uint32_t stored_crc;
  uint32_t header_reserved;
  IrMap map;
  bool loaded = false;

  if (out == NULL) {
    return false;
  }
  memset(out, 0, sizeof *out);
  memset(&map, 0, sizeof map);
  if (path == NULL) {
    return false;
  }

  data = ir_read_file(path, &file_size);
  if (data == NULL) {
    return false;
  }

  if (file_size < IR_MAP_HEADER_SIZE) {
    goto cleanup;
  }
  if (memcmp(data, IR_MAP_MAGIC, IR_MAP_MAGIC_BYTES) != 0) {
    goto cleanup;
  }
  version = ir_get_u32(data + 4);
  if (version != IR_MAP_VERSION) {
    goto cleanup;
  }
  stored_crc = ir_get_u32(data + 8);
  map.flags = ir_get_u32(data + 12);
  map.floor_count = ir_get_u32(data + 16);
  map.wall_count = ir_get_u32(data + 20);
  map.door_count = ir_get_u32(data + 24);
  map.shutter_count = ir_get_u32(data + 28);
  map.stair_count = ir_get_u32(data + 32);
  map.portal_count = ir_get_u32(data + 36);
  map.label_count = ir_get_u32(data + 40);
  map.nav_vert_count = ir_get_u32(data + 44);
  map.nav_tri_count = ir_get_u32(data + 48);
  map.string_table_bytes = ir_get_u32(data + 52);
  map.player_spawn_x = ir_get_f32(data + 56);
  map.player_spawn_y = ir_get_f32(data + 60);
  map.player_spawn_floor = ir_get_u32(data + 64);
  header_reserved = ir_get_u32(data + 68);

  if (map.flags != 0u || header_reserved != 0u) {
    goto cleanup;
  }
  if (!ir_counts_within_limits(&map)) {
    goto cleanup;
  }
  if (map.player_spawn_floor >= map.floor_count ||
      !ir_is_finite(map.player_spawn_x) ||
      !ir_is_finite(map.player_spawn_y)) {
    goto cleanup;
  }
  if (!ir_expected_file_size(&map, &expected_size) ||
      expected_size != file_size) {
    goto cleanup;
  }
  if (ir_crc32(data + 12, file_size - 12) != stored_crc) {
    goto cleanup;
  }

  map.walls = (IrWall*)ir_alloc_array(map.wall_count, sizeof(IrWall));
  map.doors = (IrDoor*)ir_alloc_array(map.door_count, sizeof(IrDoor));
  map.shutters =
      (IrShutter*)ir_alloc_array(map.shutter_count, sizeof(IrShutter));
  map.stairs = (IrStair*)ir_alloc_array(map.stair_count, sizeof(IrStair));
  map.portals = (IrPortal*)ir_alloc_array(map.portal_count, sizeof(IrPortal));
  map.labels = (IrLabel*)ir_alloc_array(map.label_count, sizeof(IrLabel));
  map.nav_verts =
      (IrNavVert*)ir_alloc_array(map.nav_vert_count, sizeof(IrNavVert));
  map.nav_tris =
      (IrNavTri*)ir_alloc_array(map.nav_tri_count, sizeof(IrNavTri));
  if ((map.wall_count > 0u && map.walls == NULL) ||
      (map.door_count > 0u && map.doors == NULL) ||
      (map.shutter_count > 0u && map.shutters == NULL) ||
      (map.stair_count > 0u && map.stairs == NULL) ||
      (map.portal_count > 0u && map.portals == NULL) ||
      (map.label_count > 0u && map.labels == NULL) ||
      (map.nav_vert_count > 0u && map.nav_verts == NULL) ||
      (map.nav_tri_count > 0u && map.nav_tris == NULL)) {
    goto cleanup;
  }

  if (!ir_parse_map_arrays(&map, data, file_size)) {
    goto cleanup;
  }
  if (!ir_validate_map(&map)) {
    goto cleanup;
  }

  map.modified = false;
  *out = map;
  memset(&map, 0, sizeof map);
  loaded = true;

cleanup:
  ir_map_free(&map);
  free(data);
  return loaded;
}

bool ir_map_save(IrMap* map, const char* path) {
  size_t total_size = 0;
  uint8_t* data;
  IrWriter writer;
  char* tmp_path;
  FILE* file;
  bool ok = true;
  uint32_t i;

  if (map == NULL || path == NULL || path[0] == '\0') {
    return false;
  }
  if (!ir_validate_map(map)) {
    return false;
  }
  if (!ir_expected_file_size(map, &total_size)) {
    return false;
  }

  data = (uint8_t*)malloc(total_size);
  if (data == NULL) {
    return false;
  }
  writer.data = data;
  writer.capacity = total_size;
  writer.pos = 0;
  writer.ok = true;

  ir_write_header(&writer, map);
  for (i = 0; i < map->floor_count; ++i) {
    ir_write_floor(&writer, &map->floors[i]);
  }
  for (i = 0; i < map->wall_count; ++i) {
    ir_write_wall(&writer, &map->walls[i]);
  }
  for (i = 0; i < map->door_count; ++i) {
    ir_write_door(&writer, &map->doors[i]);
  }
  for (i = 0; i < map->shutter_count; ++i) {
    ir_write_shutter(&writer, &map->shutters[i]);
  }
  for (i = 0; i < map->stair_count; ++i) {
    ir_write_stair(&writer, &map->stairs[i]);
  }
  for (i = 0; i < map->portal_count; ++i) {
    ir_write_portal(&writer, &map->portals[i]);
  }
  for (i = 0; i < map->label_count; ++i) {
    ir_write_label(&writer, &map->labels[i]);
  }
  for (i = 0; i < map->nav_vert_count; ++i) {
    ir_write_nav_vert(&writer, &map->nav_verts[i]);
  }
  for (i = 0; i < map->nav_tri_count; ++i) {
    ir_write_nav_tri(&writer, &map->nav_tris[i]);
  }
  if (map->string_table_bytes > 0u) {
    ir_w_bytes(
        &writer, map->string_table, (size_t)map->string_table_bytes);
  }

  if (!writer.ok || writer.pos != total_size) {
    free(data);
    return false;
  }
  ir_put_u32(data + 8, ir_crc32(data + 12, total_size - 12));

  tmp_path = ir_make_tmp_path(path);
  if (tmp_path == NULL) {
    free(data);
    return false;
  }
  file = fopen(tmp_path, "wb");
  if (file == NULL) {
    free(tmp_path);
    free(data);
    return false;
  }

  if (fwrite(data, 1, total_size, file) != total_size) {
    ok = false;
  }
  if (ok && fflush(file) != 0) {
    ok = false;
  }
  if (ok) {
    const int fd = fileno(file);
    if (fd < 0 || fsync(fd) != 0) {
      ok = false;
    }
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  if (ok && rename(tmp_path, path) != 0) {
    ok = false;
  }
  if (!ok) {
    unlink(tmp_path);
  }
  free(tmp_path);
  free(data);

  if (!ok) {
    return false;
  }
  map->modified = false;
  return true;
}
