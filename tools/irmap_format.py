"""Shared IRMP v2 binary reader/validator used by the offline tools."""

from __future__ import annotations

import math
import struct
import zlib

MAGIC = b"IRMP"
VERSION = 2
HEADER_SIZE = 72

FLOOR_SIZE = 32
WALL_SIZE = 24
DOOR_SIZE = 36
SHUTTER_SIZE = 24
STAIR_SIZE = 104
PORTAL_SIZE = 48
LABEL_SIZE = 20
NAV_VERT_SIZE = 8
NAV_TRI_SIZE = 28

HEADER = struct.Struct("<4s13I2f2I")
FLOOR = struct.Struct("<B4s3B4f2I")
WALL = struct.Struct("<BBH4fI")
DOOR = struct.Struct("<HBBI6fHH")
SHUTTER = struct.Struct("<HBB5f")
STAIR = struct.Struct("<HBBBBBBHH8f6f2f2ff16s")
PORTAL = struct.Struct("<HBBBBH9fI")
LABEL = struct.Struct("<BBHI3f")
NAV_VERT = struct.Struct("<2f")
NAV_TRI = struct.Struct("<3I3h3BB3h")

IR_NO_ID = 0xFFFF

WALL_OUTLINE = 0
WALL_STAIR_RAILING = 1
DOOR_WHITE = 0
DOOR_RED = 1
DOOR_BLUE = 2
STAIR_STRAIGHT = 0
STAIR_CURVED_ARC = 1
PORTAL_ELEVATOR = 0
PORTAL_LADDER = 1
EDGE_OPEN = 0
EDGE_DOOR = 1
EDGE_STAIR_PORTAL = 2
EDGE_VERTICAL_PORTAL = 3
LABEL_SMALL = 0
LABEL_NORMAL = 1
LABEL_MAJOR = 2


class IrmapError(Exception):
  pass


def _finite(value: float, what: str) -> None:
  if not math.isfinite(value):
    raise IrmapError(f"{what} is not finite")


def load(path: str) -> dict:
  with open(path, "rb") as f:
    data = f.read()
  if len(data) < HEADER_SIZE:
    raise IrmapError("file is shorter than the 72-byte header")
  fields = HEADER.unpack_from(data, 0)
  magic, version, crc, flags, floor_count = fields[:5]
  if magic != MAGIC:
    raise IrmapError("bad magic (expected IRMP)")
  if version != VERSION:
    raise IrmapError(f"unsupported version {version} (expected 2)")
  if flags != 0:
    raise IrmapError("header flags must be zero")
  if floor_count < 1 or floor_count > 4:
    raise IrmapError("floor_count must be between 1 and 4")
  (wall_count, door_count, shutter_count, stair_count, portal_count,
   label_count, nav_vert_count, nav_tri_count, string_bytes) = fields[5:14]
  spawn_x, spawn_y, spawn_floor, reserved = fields[14:]
  if reserved != 0:
    raise IrmapError("header reserved field must be zero")
  if not 0 <= spawn_floor < 4:
    raise IrmapError("player_spawn_floor out of range")
  for value, what in ((spawn_x, "spawn_x"), (spawn_y, "spawn_y")):
    _finite(value, what)
  expected = (HEADER_SIZE + floor_count * FLOOR_SIZE + wall_count * WALL_SIZE +
              door_count * DOOR_SIZE + shutter_count * SHUTTER_SIZE +
              stair_count * STAIR_SIZE + portal_count * PORTAL_SIZE +
              label_count * LABEL_SIZE + nav_vert_count * NAV_VERT_SIZE +
              nav_tri_count * NAV_TRI_SIZE + string_bytes)
  if len(data) != expected:
    raise IrmapError(f"file size {len(data)} != expected {expected}")
  actual_crc = zlib.crc32(data[12:]) & 0xFFFFFFFF
  if actual_crc != crc:
    raise IrmapError(f"CRC mismatch: header 0x{crc:08x}, computed 0x{actual_crc:08x}")
  if string_bytes > 262144:
    raise IrmapError("string table too large")

  off = HEADER_SIZE
  floors = []
  for i in range(floor_count):
    (fid, short, p0, p1, p2, min_x, min_y, max_x, max_y,
     first_tri, tri_count) = FLOOR.unpack_from(data, off)
    off += FLOOR_SIZE
    if fid != i:
      raise IrmapError(f"floors[{i}].id = {fid}, expected {i}")
    if b"\x00" not in short:
      raise IrmapError(f"floors[{i}].short_name is not NUL-terminated")
    if p0 or p1 or p2:
      raise IrmapError(f"floors[{i}].pad must be zero")
    for v, what in ((min_x, "min_x"), (min_y, "min_y"), (max_x, "max_x"), (max_y, "max_y")):
      _finite(v, f"floors[{i}].{what}")
    if first_tri + tri_count > nav_tri_count:
      raise IrmapError(f"floors[{i}] nav range out of bounds")
    floors.append({
        "id": fid, "short_name": short.split(b"\x00", 1)[0].decode("utf-8", "replace"),
        "min_x": min_x, "min_y": min_y, "max_x": max_x, "max_y": max_y,
        "first_nav_tri": first_tri, "nav_tri_count": tri_count,
    })

  walls = []
  for _ in range(wall_count):
    (fid, kind, wflags, x0, y0, x1, y1, wres) = WALL.unpack_from(data, off)
    off += WALL_SIZE
    if fid >= floor_count or kind > WALL_STAIR_RAILING or wres != 0:
      raise IrmapError("invalid wall record")
    for v in (x0, y0, x1, y1):
      _finite(v, "wall coordinate")
    walls.append({"floor_id": fid, "wall_kind": kind, "flags": wflags,
                  "x0": x0, "y0": y0, "x1": x1, "y1": y1})

  doors = []
  for _ in range(door_count):
    (did, fid, color, name_off, x0, y0, x1, y1,
     nx, ny, room_a, room_b) = DOOR.unpack_from(data, off)
    off += DOOR_SIZE
    if did >= door_count or fid >= floor_count or color > DOOR_BLUE:
      raise IrmapError("invalid door record")
    for v in (x0, y0, x1, y1, nx, ny):
      _finite(v, "door coordinate")
    doors.append({"id": did, "floor_id": fid, "color": color, "name_offset": name_off,
                  "x0": x0, "y0": y0, "x1": x1, "y1": y1, "nx": nx, "ny": ny,
                  "room_a_label_id": room_a, "room_b_label_id": room_b})

  shutters = []
  for _ in range(shutter_count):
    (sid, fid, sres, x0, y0, x1, y1, thickness) = SHUTTER.unpack_from(data, off)
    off += SHUTTER_SIZE
    if sid >= shutter_count or fid >= floor_count or sres != 0:
      raise IrmapError("invalid shutter record")
    for v in (x0, y0, x1, y1, thickness):
      _finite(v, "shutter coordinate")
    shutters.append({"id": sid, "floor_id": fid, "x0": x0, "y0": y0,
                     "x1": x1, "y1": y1, "thickness": thickness})

  stairs = []
  for _ in range(stair_count):
    vals = STAIR.unpack_from(data, off)
    off += STAIR_SIZE
    (sid, fid, tgt, shape, sflags, treads, sres8, paired, sres16) = vals[:9]
    qx = vals[9:13]
    qy = vals[13:17]
    arc = vals[17:23]
    exit_x, exit_y, dir_x, dir_y, travel = vals[23:28]
    tail = vals[28]
    if sid >= stair_count or fid >= floor_count or tgt >= floor_count:
      raise IrmapError("invalid stair record")
    if shape > STAIR_CURVED_ARC or sres8 != 0 or sres16 != 0 or tail != b"\x00" * 16:
      raise IrmapError("invalid stair reserved fields")
    for v in list(qx) + list(qy) + list(arc) + [exit_x, exit_y, dir_x, dir_y, travel]:
      _finite(v, "stair coordinate")
    stairs.append({"id": sid, "floor_id": fid, "target_floor_id": tgt, "shape": shape,
                   "flags": sflags, "tread_count": treads, "paired_stair_id": paired,
                   "quad": list(zip(qx, qy)), "arc_cx": arc[0], "arc_cy": arc[1],
                   "arc_inner_r": arc[2], "arc_outer_r": arc[3],
                   "arc_angle_start": arc[4], "arc_angle_end": arc[5],
                   "exit_x": exit_x, "exit_y": exit_y,
                   "exit_dir_x": dir_x, "exit_dir_y": dir_y, "travel_cost": travel})

  portals = []
  for _ in range(portal_count):
    (pid, fid, tgt, kind, pres, paired, x, y, radius, ex, ey,
     dx, dy, travel, icon_angle, name_off) = PORTAL.unpack_from(data, off)
    off += PORTAL_SIZE
    if pid >= portal_count or fid >= floor_count or tgt >= floor_count or kind > PORTAL_LADDER or pres != 0:
      raise IrmapError("invalid portal record")
    for v in (x, y, radius, ex, ey, dx, dy, travel, icon_angle):
      _finite(v, "portal coordinate")
    portals.append({"id": pid, "floor_id": fid, "target_floor_id": tgt, "portal_kind": kind,
                    "paired_portal_id": paired, "x": x, "y": y, "radius": radius,
                    "exit_x": ex, "exit_y": ey, "exit_dir_x": dx, "exit_dir_y": dy,
                    "travel_cost": travel, "icon_angle": icon_angle, "name_offset": name_off})

  labels = []
  for _ in range(label_count):
    (fid, size_class, lflags, text_off, x, y, max_width) = LABEL.unpack_from(data, off)
    off += LABEL_SIZE
    if fid >= floor_count or size_class > LABEL_MAJOR:
      raise IrmapError("invalid label record")
    for v in (x, y, max_width):
      _finite(v, "label coordinate")
    labels.append({"floor_id": fid, "size_class": size_class, "flags": lflags,
                   "text_offset": text_off, "x": x, "y": y, "max_width": max_width})

  nav_verts = []
  for _ in range(nav_vert_count):
    x, y = NAV_VERT.unpack_from(data, off)
    off += NAV_VERT_SIZE
    _finite(x, "nav vertex")
    _finite(y, "nav vertex")
    nav_verts.append((x, y))

  nav_tris = []
  for _ in range(nav_tri_count):
    (v0, v1, v2, n0, n1, n2, k0, k1, k2, fid, r0, r1, r2) = NAV_TRI.unpack_from(data, off)
    off += NAV_TRI_SIZE
    if fid >= floor_count:
      raise IrmapError("nav triangle floor out of range")
    for v in (v0, v1, v2):
      if v >= nav_vert_count:
        raise IrmapError("nav triangle vertex index out of range")
    for n in (n0, n1, n2):
      if n != -1 and not 0 <= n < nav_tri_count:
        raise IrmapError("nav triangle neighbour index out of range")
    for k in (k0, k1, k2):
      if k > EDGE_VERTICAL_PORTAL:
        raise IrmapError("nav edge kind out of range")
    nav_tris.append({"v": [v0, v1, v2], "neighbor": [n0, n1, n2],
                     "edge_kind": [k0, k1, k2], "floor_id": fid,
                     "edge_ref": [r0, r1, r2]})

  strings = data[off:off + string_bytes]
  if len(strings) != string_bytes:
    raise IrmapError("truncated string table")

  def get_string(offset: int, what: str) -> str:
    if offset >= string_bytes:
      raise IrmapError(f"{what} string offset out of range")
    end = strings.find(b"\x00", offset)
    if end < 0:
      raise IrmapError(f"{what} string is not NUL-terminated")
    return strings[offset:end].decode("utf-8", "replace")

  for d in doors:
    get_string(d["name_offset"], "door")
    for key in ("room_a_label_id", "room_b_label_id"):
      v = d[key]
      if v != IR_NO_ID and v >= label_count:
        raise IrmapError("door room label id out of range")
  for p in portals:
    get_string(p["name_offset"], "portal")
    if p["paired_portal_id"] != IR_NO_ID and p["paired_portal_id"] >= portal_count:
      raise IrmapError("portal paired id out of range")
  for s in stairs:
    if s["paired_stair_id"] != IR_NO_ID and s["paired_stair_id"] >= stair_count:
      raise IrmapError("stair paired id out of range")
  for lab in labels:
    get_string(lab["text_offset"], "label")

  return {
      "version": version, "flags": flags, "spawn": (spawn_x, spawn_y, spawn_floor),
      "floors": floors, "walls": walls, "doors": doors, "shutters": shutters,
      "stairs": stairs, "portals": portals, "labels": labels,
      "nav_verts": nav_verts, "nav_tris": nav_tris,
      "strings": strings, "get_string": get_string,
  }
