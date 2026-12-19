#ifndef IR_MAP_TYPES_H
#define IR_MAP_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
  Ink Ribbon binary map (.irmap) version 2 types.

  ---------------------------------------------------------------------------
  Layout decisions and PLAN.md reconciliation
  ---------------------------------------------------------------------------
  PLAN.md contains two record-size inconsistencies. This header resolves them
  as follows; map_io.c serializes exactly this layout.

  1. Header is exactly 72 bytes as listed:
       offset  0: char magic[4]           = "IRMP"
       offset  4: uint32_t version        = 2
       offset  8: uint32_t crc32          (CRC-32/IEEE over bytes [12, EOF))
       offset 12: uint32_t flags          = 0
       offset 16: uint32_t floor_count    = 1..4 (Care Center map uses 3: 0=1F, 1=2F, 2=3F)
       offset 20: uint32_t wall_count
       offset 24: uint32_t door_count
       offset 28: uint32_t shutter_count
       offset 32: uint32_t stair_count
       offset 36: uint32_t portal_count
       offset 40: uint32_t label_count
       offset 44: uint32_t nav_vert_count
       offset 48: uint32_t nav_tri_count
       offset 52: uint32_t string_table_bytes
       offset 56: float player_spawn_x
       offset 60: float player_spawn_y
       offset 64: uint32_t player_spawn_floor (must be < 4)
       offset 68: uint32_t reserved           = 0

  2. IrStair: the fields listed in PLAN.md total 88 bytes, not 104. This header
     appends an explicit 16-byte `reserved_pad[16]` so the serialized record is
     exactly 104 bytes. Those 16 bytes are written as zero and rejected by the
     loader if non-zero.

  3. IrNavTri: PLAN.md lists v[3] uint32, neighbor[3] int32, edge_kind[3] uint8,
     floor_id uint8, edge_ref[3] int16 and a uint16 reserved field, which does
     not fit in the stated 28 bytes. To honor both the stated 28-byte record and
     every meaningful field, this header uses:
       uint32_t v[3]          12 bytes
       int16_t  neighbor[3]    6 bytes   (IR_MAX_NAV_TRIS is 8192, so int16
                                          comfortably holds -1 or a triangle
                                          index)
       uint8_t  edge_kind[3]   3 bytes
       uint8_t  floor_id       1 byte
       int16_t  edge_ref[3]    6 bytes
     = 28 bytes. The redundant uint16 reserved field is omitted.

  All other record sizes match PLAN.md exactly: floor 32, wall 24, door 36,
  shutter 24, portal 48, label 20, nav vertex 8.

  The file contains, in order: the 72-byte header, IrFloor[floor_count],
  IrWall[wall_count], IrDoor[door_count], IrShutter[shutter_count],
  IrStair[stair_count], IrPortal[portal_count], IrLabel[label_count],
  IrNavVert[nav_vert_count], IrNavTri[nav_tri_count], then
  char string_table[string_table_bytes].

  All integers are little-endian on disk; floats are IEEE-754 binary32 and are
  stored as their bit pattern in little-endian order. The runtime structs below
  are never written to disk as raw objects. Their sizes are asserted only to
  keep the in-memory representation compact and predictable.

  Validation conventions used by map_io.c:
  - Every floor_id/target_floor_id is < floor_count.
  - floors[i].id == i; floor short_name is NUL-terminated within its 4 bytes.
  - Header flags/reserved, floor pad bytes, and every explicitly named
    reserved field (including the IrStair tail pad) must be zero. Wall flags
    and label flags are currently free-form.
  - Every string offset is inside string_table and finds a NUL before EOF.
  - All floats must be finite (no NaN, no infinity).
  - IDs are range-checked (< the corresponding count); by convention they are
    array indices, which is what nav edge_ref values index.
  - IR_NO_ID (0xFFFF) is accepted for an optional paired stair/portal ID and for
    an absent door room label ID; otherwise those IDs must be in range.
  - The file size must match the header-derived size exactly: no truncation
    and no trailing bytes.
*/

#define IR_MAP_MAGIC "IRMP"
#define IR_MAP_MAGIC_BYTES 4u
#define IR_MAP_VERSION 2u
#define IR_MAP_HEADER_SIZE 72u

/* Record sizes as serialized on disk. */
#define IR_FLOOR_RECORD_SIZE 32u
#define IR_WALL_RECORD_SIZE 24u
#define IR_DOOR_RECORD_SIZE 36u
#define IR_SHUTTER_RECORD_SIZE 24u
#define IR_STAIR_RECORD_SIZE 104u
#define IR_PORTAL_RECORD_SIZE 48u
#define IR_LABEL_RECORD_SIZE 20u
#define IR_NAV_VERT_RECORD_SIZE 8u
#define IR_NAV_TRI_RECORD_SIZE 28u

/* Hard load-time limits. A file exceeding any of these is rejected. */
#define IR_MAX_FLOORS 4u
#define IR_MAX_WALLS 4096u
#define IR_MAX_DOORS 1024u
#define IR_MAX_SHUTTERS 256u
#define IR_MAX_STAIRS 256u
#define IR_MAX_PORTALS 256u
#define IR_MAX_LABELS 1024u
#define IR_MAX_NAV_VERTS 16384u
#define IR_MAX_NAV_TRIS 8192u
#define IR_MAX_STRING_TABLE_BYTES 262144u
#define IR_MAP_MAX_FILE_BYTES (4u * 1024u * 1024u)

/* Sentinel for an optional u16 ID (paired stair/portal, room label). */
#define IR_NO_ID 0xFFFFu

/*
  Enum constant spellings follow PLAN.md (OUTLINE_WALL, DOOR_RED, ...) so the
  renderer/collision/nav modules can use the names from the specification. The
  IR_-prefixed aliases are the preferred names for new code.
*/

typedef enum IrWallKind {
  IR_WALL_OUTLINE = 0,
  IR_WALL_STAIR_RAILING = 1,
  OUTLINE_WALL = IR_WALL_OUTLINE,
  STAIR_RAILING = IR_WALL_STAIR_RAILING
} IrWallKind;

typedef enum IrDoorColor {
  IR_DOOR_WHITE = 0,
  IR_DOOR_RED = 1,
  IR_DOOR_BLUE = 2,
  DOOR_WHITE = IR_DOOR_WHITE,
  DOOR_RED = IR_DOOR_RED,
  DOOR_BLUE = IR_DOOR_BLUE
} IrDoorColor;

typedef enum IrStairShape {
  IR_STAIR_STRAIGHT = 0,
  IR_STAIR_CURVED_ARC = 1,
  STAIR_STRAIGHT = IR_STAIR_STRAIGHT,
  STAIR_CURVED_ARC = IR_STAIR_CURVED_ARC
} IrStairShape;

typedef enum IrStairFlags {
  IR_STAIR_FLAG_FLOOR_TRANSITION = 1 << 0,
  IS_FLOOR_TRANSITION = IR_STAIR_FLAG_FLOOR_TRANSITION
} IrStairFlags;

typedef enum IrPortalKind {
  IR_PORTAL_ELEVATOR = 0,
  IR_PORTAL_LADDER = 1,
  PORTAL_ELEVATOR = IR_PORTAL_ELEVATOR,
  PORTAL_LADDER = IR_PORTAL_LADDER
} IrPortalKind;

typedef enum IrEdgeKind {
  IR_EDGE_OPEN = 0,
  IR_EDGE_DOOR = 1,
  IR_EDGE_STAIR_PORTAL = 2,
  IR_EDGE_VERTICAL_PORTAL = 3,
  EDGE_OPEN = IR_EDGE_OPEN,
  EDGE_DOOR = IR_EDGE_DOOR,
  EDGE_STAIR_PORTAL = IR_EDGE_STAIR_PORTAL,
  EDGE_VERTICAL_PORTAL = IR_EDGE_VERTICAL_PORTAL
} IrEdgeKind;

typedef enum IrLabelSizeClass {
  IR_LABEL_SMALL = 0,
  IR_LABEL_NORMAL = 1,
  IR_LABEL_MAJOR = 2,
  LABEL_SMALL = IR_LABEL_SMALL,
  LABEL_NORMAL = IR_LABEL_NORMAL,
  LABEL_MAJOR = IR_LABEL_MAJOR
} IrLabelSizeClass;

/* One of the four fixed floors: 0 = B, 1 = 1F, 2 = 2F, 3 = 3F. */
typedef struct IrFloor {
  uint8_t id;               /* must equal this floor's array index */
  char short_name[4];       /* "B", "1F", "2F", "3F"; NUL within 4 bytes */
  uint8_t pad[3];           /* serialized as zero */
  float bounds_min_x;
  float bounds_min_y;
  float bounds_max_x;
  float bounds_max_y;
  uint32_t first_nav_tri;
  uint32_t nav_tri_count;
} IrFloor;

/* A single clean wall/railing segment (curves are tessellated polylines). */
typedef struct IrWall {
  uint8_t floor_id;
  uint8_t wall_kind;        /* IrWallKind */
  uint16_t flags;
  float x0;
  float y0;
  float x1;
  float y1;
  uint32_t reserved;        /* serialized as zero */
} IrWall;

/* Editable doorway. color is the only gameplay-mutable field. */
typedef struct IrDoor {
  uint16_t id;
  uint8_t floor_id;
  uint8_t color;            /* IrDoorColor */
  uint32_t name_offset;     /* into string_table */
  float x0;
  float y0;
  float x1;
  float y1;
  float nx;
  float ny;
  uint16_t room_a_label_id; /* IR_NO_ID or < label_count */
  uint16_t room_b_label_id; /* IR_NO_ID or < label_count */
} IrDoor;

/* Permanent impassable striped shutter barrier. */
typedef struct IrShutter {
  uint16_t id;
  uint8_t floor_id;
  uint8_t reserved_u8;      /* serialized as zero */
  float x0;
  float y0;
  float x1;
  float y1;
  float thickness;
} IrShutter;

/*
  Straight or curved stair flight. The serialized record is 104 bytes: the 88
  bytes of named fields below plus reserved_pad[16] of explicit zero padding
  (see the reconciliation comment at the top of this file).
*/
typedef struct IrStair {
  uint16_t id;
  uint8_t floor_id;
  uint8_t target_floor_id;  /* == floor_id for an internal step flight */
  uint8_t shape;            /* IrStairShape */
  uint8_t flags;            /* IrStairFlags bitmask */
  uint8_t tread_count;
  uint8_t reserved_u8;      /* serialized as zero */
  uint16_t paired_stair_id; /* IR_NO_ID or < stair_count */
  uint16_t reserved_u16;    /* serialized as zero */
  float quad_x[4];
  float quad_y[4];
  float arc_cx;
  float arc_cy;
  float arc_inner_r;
  float arc_outer_r;
  float arc_angle_start;
  float arc_angle_end;
  float exit_x;
  float exit_y;
  float exit_dir_x;
  float exit_dir_y;
  float travel_cost;
  uint8_t reserved_pad[16]; /* serialized as zero (104-byte record) */
} IrStair;

/* Elevator or ladder connecting two floors. */
typedef struct IrPortal {
  uint16_t id;
  uint8_t floor_id;
  uint8_t target_floor_id;
  uint8_t portal_kind;      /* IrPortalKind */
  uint8_t reserved_u8;      /* serialized as zero */
  uint16_t paired_portal_id;/* IR_NO_ID or < portal_count */
  float x;
  float y;
  float radius;
  float exit_x;
  float exit_y;
  float exit_dir_x;
  float exit_dir_y;
  float travel_cost;
  float icon_angle;
  uint32_t name_offset;     /* into string_table */
} IrPortal;

/* Centered room/area label. */
typedef struct IrLabel {
  uint8_t floor_id;
  uint8_t size_class;       /* IrLabelSizeClass */
  uint16_t flags;
  uint32_t text_offset;     /* into string_table */
  float x;
  float y;
  float max_width;
} IrLabel;

typedef struct IrNavVert {
  float x;
  float y;
} IrNavVert;

/*
  Navmesh triangle. Serialized as exactly 28 bytes; see the reconciliation
  comment at the top of this file for why neighbor/edge_ref are int16 and why
  there is no reserved u16.
*/
typedef struct IrNavTri {
  uint32_t v[3];            /* counter-clockwise indices into nav_verts */
  int16_t neighbor[3];      /* -1 or adjacent triangle index */
  uint8_t edge_kind[3];     /* IrEdgeKind */
  uint8_t floor_id;
  int16_t edge_ref[3];      /* -1, door_id, stair_id or portal_id */
} IrNavTri;

/*
  Fully owned in-memory map. Arrays and string_table are heap allocations made
  by ir_map_load(); release them with ir_map_free(). A fresh map must be
  zero-initialized before loading. map_io.c never allocates during a frame.
*/
typedef struct IrMap {
  uint32_t flags;           /* must be 0 in v2 */
  uint32_t floor_count;     /* 1..IR_MAX_FLOORS (4); Care Center uses 3 */
  uint32_t wall_count;
  uint32_t door_count;
  uint32_t shutter_count;
  uint32_t stair_count;
  uint32_t portal_count;
  uint32_t label_count;
  uint32_t nav_vert_count;
  uint32_t nav_tri_count;
  uint32_t string_table_bytes;

  IrFloor floors[IR_MAX_FLOORS];

  IrWall* walls;
  IrDoor* doors;
  IrShutter* shutters;
  IrStair* stairs;
  IrPortal* portals;
  IrLabel* labels;
  IrNavVert* nav_verts;
  IrNavTri* nav_tris;
  char* string_table;

  float player_spawn_x;
  float player_spawn_y;
  uint32_t player_spawn_floor; /* < floor_count */
  bool modified;               /* cleared by a successful load or save */
} IrMap;

_Static_assert(sizeof(float) == 4, "irmap requires 32-bit IEEE-754 floats");
_Static_assert(sizeof(IrFloor) == IR_FLOOR_RECORD_SIZE, "IrFloor must be 32 bytes");
_Static_assert(sizeof(IrWall) == IR_WALL_RECORD_SIZE, "IrWall must be 24 bytes");
_Static_assert(sizeof(IrDoor) == IR_DOOR_RECORD_SIZE, "IrDoor must be 36 bytes");
_Static_assert(sizeof(IrShutter) == IR_SHUTTER_RECORD_SIZE, "IrShutter must be 24 bytes");
_Static_assert(sizeof(IrStair) == IR_STAIR_RECORD_SIZE, "IrStair must be 104 bytes");
_Static_assert(sizeof(IrPortal) == IR_PORTAL_RECORD_SIZE, "IrPortal must be 48 bytes");
_Static_assert(sizeof(IrLabel) == IR_LABEL_RECORD_SIZE, "IrLabel must be 20 bytes");
_Static_assert(sizeof(IrNavVert) == IR_NAV_VERT_RECORD_SIZE, "IrNavVert must be 8 bytes");
_Static_assert(sizeof(IrNavTri) == IR_NAV_TRI_RECORD_SIZE, "IrNavTri must be 28 bytes");
_Static_assert(offsetof(IrStair, reserved_pad) == 88, "IrStair tail pad at byte 88");
_Static_assert(offsetof(IrNavTri, neighbor) == 12, "IrNavTri neighbors at byte 12");
_Static_assert(offsetof(IrNavTri, edge_kind) == 18, "IrNavTri edge kinds at byte 18");
_Static_assert(offsetof(IrNavTri, floor_id) == 21, "IrNavTri floor at byte 21");
_Static_assert(offsetof(IrNavTri, edge_ref) == 22, "IrNavTri edge refs at byte 22");

#endif
