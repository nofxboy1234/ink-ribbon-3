#!/usr/bin/env python3
"""Compile tools/map_source.json into data/care_center.irmap (IRMP v2).

This tool is deliberately dependency-free (Python standard library only). It
validates the digitized source, converts floor-pixel coordinates to shared
world units using each floor's calibration, triangulates the walkable areas,
links doors / stairs / vertical portals into the NavMesh, and writes the
little-endian binary file described by src/map_types.h.
"""

from __future__ import annotations

import json
import math
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "tools", "map_source.json")
OUTPUT = os.path.join(ROOT, "data", "care_center.irmap")

IR_MAGIC = b"IRMP"
IR_VERSION = 2
HEADER_SIZE = 72

IR_MAX_WALLS = 4096
IR_MAX_DOORS = 1024
IR_MAX_SHUTTERS = 256
IR_MAX_STAIRS = 256
IR_MAX_PORTALS = 256
IR_MAX_LABELS = 1024
IR_MAX_NAV_VERTS = 16384
IR_MAX_NAV_TRIS = 8192
IR_MAX_STRING_BYTES = 262144
IR_NO_ID = 0xFFFF

WALL_OUTLINE = 0
WALL_STAIR_RAILING = 1
DOOR_WHITE = 0
DOOR_RED = 1
DOOR_BLUE = 2
STAIR_STRAIGHT = 0
STAIR_CURVED_ARC = 1
STAIR_FLAG_FLOOR_TRANSITION = 1
PORTAL_ELEVATOR = 0
PORTAL_LADDER = 1
EDGE_OPEN = 0
EDGE_DOOR = 1
EDGE_STAIR_PORTAL = 2
EDGE_VERTICAL_PORTAL = 3
LABEL_SMALL = 0
LABEL_NORMAL = 1
LABEL_MAJOR = 2


class CompileError(Exception):
  pass


def fail(message: str) -> None:
  raise CompileError(message)


def load_source() -> dict:
  with open(SOURCE, "r", encoding="utf-8") as f:
    return json.load(f)


def finite(value, what: str) -> float:
  if not isinstance(value, (int, float)) or not math.isfinite(float(value)):
    fail(f"{what} is not a finite number: {value!r}")
  return float(value)


def calibration(floor: dict) -> tuple[float, float, float]:
  cal = floor.get("calibration", {})
  ox = finite(cal.get("px_origin_x"), "calibration.px_origin_x")
  oy = finite(cal.get("px_origin_y"), "calibration.px_origin_y")
  ppu = finite(cal.get("px_per_world_unit"), "calibration.px_per_world_unit")
  if ppu <= 0.0:
    fail("calibration.px_per_world_unit must be positive")
  return ox, oy, ppu


def to_world(px: float, py: float, cal: tuple[float, float, float]) -> tuple[float, float]:
  ox, oy, ppu = cal
  return ((px - ox) / ppu, (py - oy) / ppu)


def polygon_area(poly: list[tuple[float, float]]) -> float:
  area = 0.0
  for i, (x0, y0) in enumerate(poly):
    x1, y1 = poly[(i + 1) % len(poly)]
    area += x0 * y1 - x1 * y0
  return area * 0.5


def clean_polygon(poly: list[tuple[float, float]]) -> list[tuple[float, float]]:
  out: list[tuple[float, float]] = []
  for p in poly:
    if not out or abs(p[0] - out[-1][0]) > 1e-6 or abs(p[1] - out[-1][1]) > 1e-6:
      out.append(p)
  if len(out) > 1 and abs(out[0][0] - out[-1][0]) <= 1e-6 and abs(out[0][1] - out[-1][1]) <= 1e-6:
    out.pop()
  if abs(polygon_area(out)) < 1e-4:
    fail("walkable polygon has zero area")
  return out


def point_in_triangle(p, a, b, c) -> bool:
  d1 = (p[0] - b[0]) * (a[1] - b[1]) - (a[0] - b[0]) * (p[1] - b[1])
  d2 = (p[0] - c[0]) * (b[1] - c[1]) - (b[0] - c[0]) * (p[1] - c[1])
  d3 = (p[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (p[1] - a[1])
  has_neg = d1 < -1e-9 or d2 < -1e-9 or d3 < -1e-9
  has_pos = d1 > 1e-9 or d2 > 1e-9 or d3 > 1e-9
  return not (has_neg and has_pos)


def triangulate(poly: list[tuple[float, float]]) -> list[tuple[float, float, float]]:
  """Ear-clip a simple polygon into triangles (world coords)."""
  poly = clean_polygon(poly)
  if polygon_area(poly) < 0.0:
    poly = list(reversed(poly))
  n = len(poly)
  indices = list(range(n))
  triangles: list[tuple[float, float, float]] = []
  guard = 0
  while len(indices) > 3:
    guard += 1
    if guard > n * n + 64:
      fail("ear clipping failed (polygon may be self-intersecting)")
    ear = None
    for k in range(len(indices)):
      i0 = indices[k - 1]
      i1 = indices[k]
      i2 = indices[(k + 1) % len(indices)]
      a, b, c = poly[i0], poly[i1], poly[i2]
      cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
      if cross <= 1e-9:
        continue
      inside = False
      for j in indices:
        if j in (i0, i1, i2):
          continue
        if point_in_triangle(poly[j], a, b, c):
          inside = True
          break
      if not inside:
        ear = (k, i0, i1, i2)
        break
    if ear is None:
      # Drop a collinear/degenerate vertex and retry; otherwise the polygon
      # genuinely self-intersects and we refuse to emit a broken NavMesh.
      removed = False
      for k in range(len(indices)):
        i0 = indices[k - 1]
        i1 = indices[k]
        i2 = indices[(k + 1) % len(indices)]
        a, b, c = poly[i0], poly[i1], poly[i2]
        cross = abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]))
        if cross <= 1e-6:
          indices.pop(k)
          removed = True
          break
      if not removed:
        fail("ear clipping failed (polygon may be self-intersecting)")
      continue
    _, i0, i1, i2 = ear
    triangles.append((poly[i0], poly[i1], poly[i2]))
    indices.pop(ear[0])
  if len(indices) == 3:
    a, b, c = (poly[i] for i in indices)
    cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    if abs(cross) > 1e-9:
      triangles.append((a, b, c))
  return triangles


def point_in_polygon(x: float, y: float, poly: list[tuple[float, float]]) -> bool:
  inside = False
  j = len(poly) - 1
  for i, (xi, yi) in enumerate(poly):
    xj, yj = poly[j]
    if ((yi > y) != (yj > y)) and (x < (xj - xi) * (y - yi) / (yj - yi + 1e-300) + xi):
      inside = not inside
    j = i
  return inside


def segment_distance(px: float, py: float, a: tuple[float, float], b: tuple[float, float]) -> float:
  ax, ay = a
  bx, by = b
  dx = bx - ax
  dy = by - ay
  denom = dx * dx + dy * dy
  if denom <= 1e-12:
    return math.hypot(px - ax, py - ay)
  t = ((px - ax) * dx + (py - ay) * dy) / denom
  t = max(0.0, min(1.0, t))
  return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


class StringTable:
  def __init__(self) -> None:
    self.data = bytearray()
    self.offsets: dict[str, int] = {}

  def add(self, text: str) -> int:
    if text in self.offsets:
      return self.offsets[text]
    encoded = text.encode("utf-8")
    if b"\x00" in encoded:
      fail("string table entries may not contain NUL")
    offset = len(self.data)
    self.data.extend(encoded)
    self.data.append(0)
    self.offsets[text] = offset
    return offset


class NavBuilder:
  def __init__(self) -> None:
    self.verts: list[tuple[float, float]] = []
    self.vert_index: dict[tuple[float, float], int] = {}
    self.tris: list[dict] = []
    self.area_tris: list[list[int]] = []

  def vertex(self, p: tuple[float, float]) -> int:
    key = (round(p[0], 3), round(p[1], 3))
    if key in self.vert_index:
      return self.vert_index[key]
    idx = len(self.verts)
    self.verts.append((float(p[0]), float(p[1])))
    self.vert_index[key] = idx
    return idx

  def add_area(self, polygon: list[tuple[float, float]], floor_id: int) -> list[int]:
    triangles = triangulate(polygon)
    tri_ids: list[int] = []
    for tri in triangles:
      ids = [self.vertex(p) for p in tri]
      if len(set(ids)) < 3:
        continue
      tri_id = len(self.tris)
      self.tris.append({
          "v": ids,
          "neighbor": [-1, -1, -1],
          "edge_kind": [EDGE_OPEN, EDGE_OPEN, EDGE_OPEN],
          "edge_ref": [-1, -1, -1],
          "floor_id": floor_id,
      })
      tri_ids.append(tri_id)
    if not tri_ids:
      fail("area triangulation produced no triangles")
    self.area_tris.append(tri_ids)
    return tri_ids

  def boundary_edge_near(self, tri_ids: list[int], point: tuple[float, float]) -> tuple[int, int] | None:
    best = None
    best_d = float("inf")
    for tri_id in tri_ids:
      tri = self.tris[tri_id]
      v = tri["v"]
      for edge in range(3):
        if tri["neighbor"][edge] != -1:
          continue
        a = self.verts[v[edge]]
        b = self.verts[v[(edge + 1) % 3]]
        mid = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5)
        d = math.hypot(mid[0] - point[0], mid[1] - point[1])
        if d < best_d:
          best_d = d
          best = (tri_id, edge)
    return best

  def link(self, tri_a: int, edge_a: int, tri_b: int, edge_b: int,
           kind: int, ref: int) -> bool:
    a = self.tris[tri_a]
    b = self.tris[tri_b]
    if a["neighbor"][edge_a] != -1 or b["neighbor"][edge_b] != -1:
      return False
    a["neighbor"][edge_a] = tri_b
    a["edge_kind"][edge_a] = kind
    a["edge_ref"][edge_a] = ref
    b["neighbor"][edge_b] = tri_a
    b["edge_kind"][edge_b] = kind
    b["edge_ref"][edge_b] = ref
    return True


def area_side(area_polys: list[list[tuple[float, float]]], p: tuple[float, float]) -> int | None:
  for i, poly in enumerate(area_polys):
    if point_in_polygon(p[0], p[1], poly):
      return i
  return None


def nearest_area(area_polys: list[list[tuple[float, float]]], p: tuple[float, float]) -> int | None:
  idx = area_side(area_polys, p)
  if idx is not None:
    return idx
  best = None
  best_d = float("inf")
  for i, poly in enumerate(area_polys):
    for j, a in enumerate(poly):
      b = poly[(j + 1) % len(poly)]
      d = segment_distance(p[0], p[1], a, b)
      if d < best_d:
        best_d = d
        best = i
  return best


def resolve_door_side(area_polys: list[list[tuple[float, float]]], mid: tuple[float, float],
                      nx: float, ny: float, sign: float) -> int | None:
  """Find the walkable area on one side of a doorway.

  Walkable polygons are inset by the wall stroke, so the first few pixels on
  the far side of a door can still be wall/background. Probe progressively
  farther into the room before falling back to the nearest polygon.
  """
  for offset in (5.0, 8.0, 12.0, 16.0, 21.0, 27.0, 34.0, 42.0, 52.0):
    p = (mid[0] + sign * nx * offset, mid[1] + sign * ny * offset)
    idx = area_side(area_polys, p)
    if idx is not None:
      return idx
  return nearest_area(area_polys, (mid[0] + sign * nx * 34.0, mid[1] + sign * ny * 34.0))


def arc_point(cx: float, cy: float, r: float, angle_deg: float) -> tuple[float, float]:
  a = math.radians(angle_deg)
  return (cx + r * math.cos(a), cy + r * math.sin(a))


def compile_map(source: dict) -> tuple[bytes, dict]:
  floors_src = source.get("floors", [])
  if len(floors_src) != 4:
    fail(f"source must contain exactly 4 floors, got {len(floors_src)}")
  floors_src.sort(key=lambda f: int(f["id"]))
  for i, floor in enumerate(floors_src):
    if int(floor["id"]) != i:
      fail("floor ids must be 0,1,2,3 in order")

  strings = StringTable()
  labels: list[dict] = []
  label_global: list[list[int]] = []
  floor_cal: list[tuple[float, float, float]] = []
  floor_area_label_text: list[list[list[str]]] = []
  walls: list[dict] = []
  shutters: list[dict] = []
  doors: list[dict] = []
  nav = NavBuilder()

  # Labels, walls, areas, shutters: per-floor geometry.
  for floor in floors_src:
    fid = int(floor["id"])
    cal = calibration(floor)
    floor_cal.append(cal)
    local_labels = floor.get("labels", [])
    globals_for_floor: list[int] = []
    for label in local_labels:
      x, y = to_world(finite(label["x"], "label.x"), finite(label["y"], "label.y"), cal)
      size = {"small": LABEL_SMALL, "normal": LABEL_NORMAL, "major": LABEL_MAJOR}[label.get("size", "normal")]
      text = str(label["text"])
      labels.append({
          "floor_id": fid,
          "size_class": size,
          "text_offset": strings.add(text),
          "x": x,
          "y": y,
          "max_width": finite(label.get("max_width", 160.0), "label.max_width") / cal[2],
      })
      globals_for_floor.append(len(labels) - 1)
    label_global.append(globals_for_floor)

    for wall in floor.get("walls", []):
      x0, y0 = to_world(finite(wall[0], "wall.x0"), finite(wall[1], "wall.y0"), cal)
      x1, y1 = to_world(finite(wall[2], "wall.x1"), finite(wall[3], "wall.y1"), cal)
      if math.hypot(x1 - x0, y1 - y0) <= 0.05:
        continue
      walls.append({"floor_id": fid, "wall_kind": WALL_OUTLINE, "x0": x0, "y0": y0, "x1": x1, "y1": y1})

    # Areas (walkable polygons) become NavMesh triangles.
    area_polys_world: list[list[tuple[float, float]]] = []
    area_tri_ids: list[list[int]] = []
    area_label_text: list[list[str]] = []
    for area in floor.get("areas", []):
      poly_px = area.get("polygon", [])
      if len(poly_px) < 3:
        fail("area polygon has fewer than 3 points")
      poly = [to_world(finite(p[0], "area.x"), finite(p[1], "area.y"), cal) for p in poly_px]
      tri_ids = nav.add_area(poly, fid)
      area_polys_world.append(clean_polygon(poly))
      area_tri_ids.append(tri_ids)
      names = []
      for local_id in area.get("label_ids", []):
        if 0 <= int(local_id) < len(local_labels):
          names.append(str(local_labels[int(local_id)]["text"]))
      area_label_text.append(names)
    floor_area_label_text.append(area_label_text)
    # Store per-floor area data for the linking pass.
    floor["_world_areas"] = area_polys_world
    floor["_area_tris"] = area_tri_ids
    floor["_area_names"] = area_label_text

  # Doors.
  door_color_names = {"white": DOOR_WHITE, "red": DOOR_RED, "blue": DOOR_BLUE}
  for door_id, door in enumerate(source.get("doors", [])):
    fid = int(door["floor"])
    if not 0 <= fid < 4:
      fail("door floor out of range")
    cal = floor_cal[fid]
    p0 = to_world(finite(door["p0"][0], "door.p0.x"), finite(door["p0"][1], "door.p0.y"), cal)
    p1 = to_world(finite(door["p1"][0], "door.p1.x"), finite(door["p1"][1], "door.p1.y"), cal)
    dx = p1[0] - p0[0]
    dy = p1[1] - p0[1]
    length = math.hypot(dx, dy)
    if length <= 0.1:
      fail("door has zero length")
    nx = -dy / length
    ny = dx / length
    mid = ((p0[0] + p1[0]) * 0.5, (p0[1] + p1[1]) * 0.5)
    floor = floors_src[fid]
    areas = floor["_world_areas"]
    area_a = resolve_door_side(areas, mid, nx, ny, 1.0)
    area_b = resolve_door_side(areas, mid, nx, ny, -1.0)
    names = floor["_area_names"]
    lab_a = IR_NO_ID
    lab_b = IR_NO_ID
    if area_a is not None and names[area_a]:
      lab_a = label_global[fid][floor["areas"][area_a]["label_ids"][0]]
    if area_b is not None and names[area_b]:
      lab_b = label_global[fid][floor["areas"][area_b]["label_ids"][0]]
    name = str(door.get("name", "")).strip()
    if not name:
      a_txt = labels[lab_a]["text_offset"] if lab_a != IR_NO_ID else ""
      b_txt = labels[lab_b]["text_offset"] if lab_b != IR_NO_ID else ""
      a_name = next((k for k, v in strings.offsets.items() if v == a_txt), "")
      b_name = next((k for k, v in strings.offsets.items() if v == b_txt), "")
      if a_name and b_name and a_name != b_name:
        name = f"{a_name} <-> {b_name}"
      else:
        name = f"Door {door_id}"
    doors.append({
        "id": door_id,
        "floor_id": fid,
        "color": door_color_names.get(str(door.get("color", "white")), DOOR_WHITE),
        "name_offset": strings.add(name),
        "x0": p0[0], "y0": p0[1], "x1": p1[0], "y1": p1[1],
        "nx": nx, "ny": ny,
        "room_a": lab_a, "room_b": lab_b,
        "_area_a": area_a, "_area_b": area_b,
    })

  # Shutters.
  for shutter_id, shutter in enumerate(source.get("shutters", [])):
    fid = int(shutter["floor"])
    cal = floor_cal[fid]
    p0 = to_world(finite(shutter["x0"], "shutter.x0"), finite(shutter["y0"], "shutter.y0"), cal)
    p1 = to_world(finite(shutter["x1"], "shutter.x1"), finite(shutter["y1"], "shutter.y1"), cal)
    shutters.append({
        "id": shutter_id, "floor_id": fid,
        "x0": p0[0], "y0": p0[1], "x1": p1[0], "y1": p1[1],
        "thickness": finite(shutter.get("thickness", 12.0), "shutter.thickness") / cal[2],
    })

  # Stairs.
  stairs: list[dict] = []
  stair_src = source.get("stairs", [])
  for stair_id, stair in enumerate(stair_src):
    fid = int(stair["floor"])
    tgt = int(stair.get("target_floor", fid))
    if not 0 <= fid < 4 or not 0 <= tgt < 4:
      fail("stair floor out of range")
    cal = floor_cal[fid]
    shape = STAIR_CURVED_ARC if stair.get("shape") == "curved" else STAIR_STRAIGHT
    quad = stair.get("quad") or [[0, 0], [0, 0], [0, 0], [0, 0]]
    if len(quad) != 4:
      fail("stair quad must have 4 points")
    qx = []
    qy = []
    for p in quad:
      wx, wy = to_world(finite(p[0], "stair.quad.x"), finite(p[1], "stair.quad.y"), cal)
      qx.append(wx)
      qy.append(wy)
    arc = stair.get("arc") or {}
    if shape == STAIR_CURVED_ARC:
      cx, cy = to_world(finite(arc.get("cx"), "arc.cx"), finite(arc.get("cy"), "arc.cy"), cal)
      ri = finite(arc.get("inner_r"), "arc.inner_r") / cal[2]
      ro = finite(arc.get("outer_r"), "arc.outer_r") / cal[2]
      a0 = finite(arc.get("angle_start"), "arc.angle_start")
      a1 = finite(arc.get("angle_end"), "arc.angle_end")
      # Curved stair quad holds the entry/exit chord endpoints.
      qx = [arc_point(cx, cy, ri, a0)[0], arc_point(cx, cy, ro, a0)[0],
            arc_point(cx, cy, ri, a1)[0], arc_point(cx, cy, ro, a1)[0]]
      qy = [arc_point(cx, cy, ri, a0)[1], arc_point(cx, cy, ro, a0)[1],
            arc_point(cx, cy, ri, a1)[1], arc_point(cx, cy, ro, a1)[1]]
    else:
      cx = cy = ri = ro = a0 = a1 = 0.0
    exit_px = stair.get("exit")
    if exit_px:
      ex, ey = to_world(finite(exit_px[0], "stair.exit.x"), finite(exit_px[1], "stair.exit.y"), floor_cal[tgt])
    else:
      ex, ey = (qx[2] + qx[3]) * 0.5, (qy[2] + qy[3]) * 0.5
    edir = stair.get("exit_dir", [0.0, 1.0])
    edx = finite(edir[0], "stair.exit_dir.x")
    edy = finite(edir[1], "stair.exit_dir.y")
    elen = math.hypot(edx, edy)
    if elen <= 1e-9:
      edx, edy = 0.0, 1.0
    else:
      edx, edy = edx / elen, edy / elen
    if stair.get("travel_cost") is not None:
      travel = finite(stair["travel_cost"], "stair.travel_cost") / cal[2]
    elif shape == STAIR_CURVED_ARC:
      travel = abs(math.radians(a1 - a0)) * (ri + ro) * 0.5
    else:
      travel = math.hypot((qx[2] + qx[3]) * 0.5 - (qx[0] + qx[1]) * 0.5,
                          (qy[2] + qy[3]) * 0.5 - (qy[0] + qy[1]) * 0.5)
    stairs.append({
        "id": stair_id, "floor_id": fid, "target_floor_id": tgt,
        "shape": shape,
        "flags": STAIR_FLAG_FLOOR_TRANSITION if bool(stair.get("floor_transition", tgt != fid)) else 0,
        "tread_count": max(1, min(255, int(stair.get("tread_count", 12)))),
        "paired": int(stair.get("paired_id", IR_NO_ID)),
        "qx": qx, "qy": qy,
        "cx": cx, "cy": cy, "ri": ri, "ro": ro, "a0": a0, "a1": a1,
        "exit_x": ex, "exit_y": ey, "exit_dx": edx, "exit_dy": edy,
        "travel_cost": travel,
    })
    # Stair railings become tessellated wall segments.
    if shape == STAIR_STRAIGHT:
      for a_idx, b_idx in ((0, 3), (1, 2)):
        p0 = (qx[a_idx], qy[a_idx])
        p1 = (qx[b_idx], qy[b_idx])
        walls.append({"floor_id": fid, "wall_kind": WALL_STAIR_RAILING,
                      "x0": p0[0], "y0": p0[1], "x1": p1[0], "y1": p1[1]})
    else:
      for radius in (ri, ro):
        steps = 24
        for k in range(steps):
          ang0 = a0 + (a1 - a0) * k / steps
          ang1 = a0 + (a1 - a0) * (k + 1) / steps
          p0 = arc_point(cx, cy, radius, ang0)
          p1 = arc_point(cx, cy, radius, ang1)
          walls.append({"floor_id": fid, "wall_kind": WALL_STAIR_RAILING,
                        "x0": p0[0], "y0": p0[1], "x1": p1[0], "y1": p1[1]})

  # Portals.
  portals: list[dict] = []
  for portal_id, portal in enumerate(source.get("portals", [])):
    fid = int(portal["floor"])
    tgt = int(portal["target_floor"])
    if not 0 <= fid < 4 or not 0 <= tgt < 4:
      fail("portal floor out of range")
    cal = floor_cal[fid]
    x, y = to_world(finite(portal["x"], "portal.x"), finite(portal["y"], "portal.y"), cal)
    ex, ey = to_world(finite(portal["exit"][0], "portal.exit.x"),
                      finite(portal["exit"][1], "portal.exit.y"), floor_cal[tgt])
    edir = portal.get("exit_dir", [0.0, 1.0])
    edx = finite(edir[0], "portal.exit_dir.x")
    edy = finite(edir[1], "portal.exit_dir.y")
    elen = math.hypot(edx, edy)
    if elen <= 1e-9:
      edx, edy = 0.0, 1.0
    else:
      edx, edy = edx / elen, edy / elen
    radius = finite(portal.get("radius", 12.0), "portal.radius") / cal[2]
    name = str(portal.get("name", f"Portal {portal_id}"))
    portals.append({
        "id": portal_id, "floor_id": fid, "target_floor_id": tgt,
        "kind": PORTAL_ELEVATOR if portal.get("kind", "elevator") == "elevator" else PORTAL_LADDER,
        "paired": int(portal.get("paired_id", IR_NO_ID)),
        "x": x, "y": y, "radius": radius,
        "exit_x": ex, "exit_y": ey, "exit_dx": edx, "exit_dy": edy,
        "travel_cost": finite(portal.get("travel_cost", 24.0), "portal.travel_cost") / cal[2],
        "icon_angle": finite(portal.get("icon_angle", 0.0), "portal.icon_angle"),
        "name_offset": strings.add(name),
    })

  # Link doors into the NavMesh.
  # First connect triangles inside each walkable area through their shared
  # edges (EDGE_OPEN). Without this the A* graph would have no interior
  # adjacency and only reach the triangle containing the player.
  for tri_ids in nav.area_tris:
    edge_map: dict[tuple[int, int], list[tuple[int, int]]] = {}
    for tri_id in tri_ids:
      tri = nav.tris[tri_id]
      v = tri["v"]
      for edge in range(3):
        a = v[edge]
        b = v[(edge + 1) % 3]
        key = (a, b) if a < b else (b, a)
        edge_map.setdefault(key, []).append((tri_id, edge))
    for uses in edge_map.values():
      if len(uses) != 2:
        continue
      (ta, ea), (tb, eb) = uses
      if nav.link(ta, ea, tb, eb, EDGE_OPEN, -1):
        pass

  door_links = 0
  unlinked_ids = []
  linked_door_ids: set[int] = set()
  for door in doors:
    fid = door["floor_id"]
    floor = floors_src[fid]
    areas = floor["_world_areas"]
    area_a = door["_area_a"]
    area_b = door["_area_b"]
    if area_a is None or area_b is None or area_a == area_b:
      unlinked_ids.append(door["id"])
      continue
    mid = ((door["x0"] + door["x1"]) * 0.5, (door["y0"] + door["y1"]) * 0.5)
    edge_a = nav.boundary_edge_near(floor["_area_tris"][area_a], mid)
    edge_b = nav.boundary_edge_near(floor["_area_tris"][area_b], mid)
    if edge_a is None or edge_b is None:
      continue
    if nav.link(edge_a[0], edge_a[1], edge_b[0], edge_b[1], EDGE_DOOR, door["id"]):
      door_links += 1
      linked_door_ids.add(door["id"])

  # Link stairs into the NavMesh.
  stair_links = 0
  for stair in stairs:
    fid = stair["floor_id"]
    tgt = stair["target_floor_id"]
    if fid == tgt:
      continue
    if stair["shape"] == STAIR_CURVED_ARC:
      mid_angle = math.radians((stair["a0"] + stair["a1"]) * 0.5)
      mid_r = (stair["ri"] + stair["ro"]) * 0.5
      entry = (stair["cx"] + mid_r * math.cos(mid_angle),
               stair["cy"] + mid_r * math.sin(mid_angle))
    else:
      entry = ((stair["qx"][0] + stair["qx"][1]) * 0.5,
               (stair["qy"][0] + stair["qy"][1]) * 0.5)
    src_floor = floors_src[fid]
    dst_floor = floors_src[tgt]
    a = nearest_area(src_floor["_world_areas"], entry)
    b = nearest_area(dst_floor["_world_areas"], (stair["exit_x"], stair["exit_y"]))
    if a is None or b is None:
      continue
    edge_a = nav.boundary_edge_near(src_floor["_area_tris"][a], entry)
    edge_b = nav.boundary_edge_near(dst_floor["_area_tris"][b], (stair["exit_x"], stair["exit_y"]))
    if edge_a and edge_b and nav.link(edge_a[0], edge_a[1], edge_b[0], edge_b[1],
                                      EDGE_STAIR_PORTAL, stair["id"]):
      stair_links += 1

  # Link vertical portals.
  portal_links = 0
  for portal in portals:
    fid = portal["floor_id"]
    tgt = portal["target_floor_id"]
    src_floor = floors_src[fid]
    dst_floor = floors_src[tgt]
    a = nearest_area(src_floor["_world_areas"], (portal["x"], portal["y"]))
    b = nearest_area(dst_floor["_world_areas"], (portal["exit_x"], portal["exit_y"]))
    if a is None or b is None:
      continue
    edge_a = nav.boundary_edge_near(src_floor["_area_tris"][a], (portal["x"], portal["y"]))
    edge_b = nav.boundary_edge_near(dst_floor["_area_tris"][b], (portal["exit_x"], portal["exit_y"]))
    if edge_a and edge_b and nav.link(edge_a[0], edge_a[1], edge_b[0], edge_b[1],
                                      EDGE_VERTICAL_PORTAL, portal["id"]):
      portal_links += 1

  # Repair remaining inter-area gaps. The digitized fill regions are inset by
  # the wall stroke, so two genuinely adjacent walkable areas can be a dozen
  # world units apart. Connect the closest boundary edges when the connecting
  # segment does not cross a wall or a shutter. A nearby editable door is used
  # as the edge reference so its color still gates navigation; otherwise the
  # link is EDGE_OPEN.
  def segments_intersect(a, b, c, d) -> bool:
    def orient(p, q, r):
      return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
    o1 = orient(a, b, c)
    o2 = orient(a, b, d)
    o3 = orient(c, d, a)
    o4 = orient(c, d, b)
    return (o1 * o2 < -1e-9) and (o3 * o4 < -1e-9)

  def point_segment_distance(p, a, b):
    return segment_distance(p[0], p[1], a, b)

  def nearest_between(poly_a, poly_b):
    best = (float("inf"), None, None)
    for p in poly_a:
      for i, a in enumerate(poly_b):
        b = poly_b[(i + 1) % len(poly_b)]
        d = point_segment_distance(p, a, b)
        if d < best[0]:
          ax, ay = a
          bx, by = b
          den = (bx - ax) ** 2 + (by - ay) ** 2
          if den <= 1e-12:
            q = a
          else:
            t = max(0.0, min(1.0, ((p[0] - ax) * (bx - ax) + (p[1] - ay) * (by - ay)) / den))
            q = (ax + t * (bx - ax), ay + t * (by - ay))
          best = (d, p, q)
    for p in poly_b:
      for i, a in enumerate(poly_a):
        b = poly_a[(i + 1) % len(poly_a)]
        d = point_segment_distance(p, a, b)
        if d < best[0]:
          ax, ay = a
          bx, by = b
          den = (bx - ax) ** 2 + (by - ay) ** 2
          if den <= 1e-12:
            q = a
          else:
            t = max(0.0, min(1.0, ((p[0] - ax) * (bx - ax) + (p[1] - ay) * (by - ay)) / den))
            q = (ax + t * (bx - ax), ay + t * (by - ay))
          best = (d, q, p)
    return best

  repair_links = 0
  for fid, floor in enumerate(floors_src):
    wall_segments = [(w["x0"], w["y0"], w["x1"], w["y1"]) for w in walls
                     if w["floor_id"] == fid and w["wall_kind"] == WALL_OUTLINE]
    shutter_segments = [(s["x0"], s["y0"], s["x1"], s["y1"]) for s in shutters
                        if s["floor_id"] == fid]
    floor_doors = [d for d in doors if d["floor_id"] == fid]
    area_list = floor["_world_areas"]
    tri_list = floor["_area_tris"]
    for ai in range(len(area_list)):
      for bi in range(ai + 1, len(area_list)):
        pa = area_list[ai]
        pb = area_list[bi]
        axs = [p[0] for p in pa]
        ays = [p[1] for p in pa]
        bxs = [p[0] for p in pb]
        bys = [p[1] for p in pb]
        dx = max(0.0, max(min(bxs) - max(axs), min(axs) - max(bxs)))
        dy = max(0.0, max(min(bys) - max(ays), min(ays) - max(bys)))
        if math.hypot(dx, dy) > 30.0:
          continue
        dist, p, q = nearest_between(pa, pb)
        if dist > 28.0:
          continue
        crossed = False
        for w in wall_segments:
          if segments_intersect(p, q, (w[0], w[1]), (w[2], w[3])):
            crossed = True
            break
        if crossed:
          continue
        for s in shutter_segments:
          if segments_intersect(p, q, (s[0], s[1]), (s[2], s[3])):
            crossed = True
            break
        if crossed:
          continue
        kind = EDGE_OPEN
        ref = -1
        for door in floor_doors:
          dmid = ((door["x0"] + door["x1"]) * 0.5, (door["y0"] + door["y1"]) * 0.5)
          if (segment_distance(dmid[0], dmid[1], p, q) <= 12.0 and
              math.hypot(dmid[0] - (p[0] + q[0]) * 0.5,
                         dmid[1] - (p[1] + q[1]) * 0.5) <= 28.0):
            kind = EDGE_DOOR
            ref = door["id"]
            break
        edge_a = nav.boundary_edge_near(tri_list[ai], p)
        edge_b = nav.boundary_edge_near(tri_list[bi], q)
        if edge_a is None or edge_b is None:
          continue
        if nav.link(edge_a[0], edge_a[1], edge_b[0], edge_b[1], kind, ref):
          repair_links += 1
          if kind == EDGE_DOOR and ref >= 0:
            linked_door_ids.add(ref)

  # Doors in open-plan regions may resolve to the same walkable area on both
  # sides. Still create an explicit EDGE_DOOR portal between the closest
  # boundary triangles on each side so every editable doorway is represented.
  for door in doors:
    if door["id"] in linked_door_ids:
      continue
    floor = floors_src[door["floor_id"]]
    areas = floor["_world_areas"]
    mid = ((door["x0"] + door["x1"]) * 0.5, (door["y0"] + door["y1"]) * 0.5)
    nx = door["nx"]
    ny = door["ny"]
    side_a = None
    side_b = None
    for offset in (8.0, 14.0, 20.0, 28.0, 36.0, 46.0):
      if side_a is None:
        side_a = area_side(areas, (mid[0] + nx * offset, mid[1] + ny * offset))
      if side_b is None:
        side_b = area_side(areas, (mid[0] - nx * offset, mid[1] - ny * offset))
    if side_a is None:
      side_a = nearest_area(areas, (mid[0] + nx * 22.0, mid[1] + ny * 22.0))
    if side_b is None:
      side_b = nearest_area(areas, (mid[0] - nx * 22.0, mid[1] - ny * 22.0))
    if side_a is None or side_b is None:
      continue
    edge_a = nav.boundary_edge_near(floor["_area_tris"][side_a],
                                    (mid[0] + nx * 10.0, mid[1] + ny * 10.0))
    edge_b = nav.boundary_edge_near(floor["_area_tris"][side_b],
                                    (mid[0] - nx * 10.0, mid[1] - ny * 10.0))
    if edge_a is None or edge_b is None or edge_a == edge_b:
      continue
    if nav.link(edge_a[0], edge_a[1], edge_b[0], edge_b[1], EDGE_DOOR, door["id"]):
      door_links += 1
      linked_door_ids.add(door["id"])

  # Anchor alignment checks.
  def stair_entry_world(entry_stair: dict) -> tuple[float, float]:
    if entry_stair["shape"] == STAIR_CURVED_ARC:
      return arc_point(entry_stair["cx"], entry_stair["cy"],
                       (entry_stair["ri"] + entry_stair["ro"]) * 0.5,
                       entry_stair["a0"])
    return ((entry_stair["qx"][0] + entry_stair["qx"][1]) * 0.5,
            (entry_stair["qy"][0] + entry_stair["qy"][1]) * 0.5)

  stair_by_id = {s["id"]: s for s in stairs}
  for stair in stairs:
    paired = stair["paired"]
    if paired == IR_NO_ID or paired not in stair_by_id or paired <= stair["id"]:
      continue
    other = stair_by_id[paired]
    if stair["target_floor_id"] != other["floor_id"] or other["target_floor_id"] != stair["floor_id"]:
      fail(f"paired stairs {stair['id']}/{paired} do not link their floors")
    entry = stair_entry_world(stair)
    other_entry = stair_entry_world(other)
    d1 = math.hypot(stair["exit_x"] - other_entry[0], stair["exit_y"] - other_entry[1])
    d2 = math.hypot(other["exit_x"] - entry[0], other["exit_y"] - entry[1])
    if max(d1, d2) > 12.0:
      fail(f"paired stairs {stair['id']}/{paired} misaligned: {d1:.2f}/{d2:.2f} world units (max 12)")
  portal_by_id = {p["id"]: p for p in portals}
  for portal in portals:
    paired = portal["paired"]
    if paired == IR_NO_ID or paired not in portal_by_id or paired <= portal["id"]:
      continue
    other = portal_by_id[paired]
    d = math.hypot(portal["x"] - other["x"], portal["y"] - other["y"])
    if d > 2.0:
      fail(f"paired portals {portal['id']}/{paired} shafts misaligned by {d:.2f} world units (max 2)")

  spawn = source.get("player_spawn", {"floor": 1, "x": 1338.0, "y": 820.0})
  spawn_floor = int(spawn["floor"])
  spawn_x, spawn_y = to_world(finite(spawn["x"], "spawn.x"),
                              finite(spawn["y"], "spawn.y"), floor_cal[spawn_floor])

  # Multi-floor reachability with every editable door treated as White. This is
  # the NavMesh sanity gate from the plan: the compiled graph must reach all
  # four floors from the spawn point. (Red doors are intentionally passable for
  # this check; runtime A* still consults door colors.)
  spawn_tri = None
  for tri_id, tri in enumerate(nav.tris):
    if tri["floor_id"] != spawn_floor:
      continue
    a = nav.verts[tri["v"][0]]
    b = nav.verts[tri["v"][1]]
    c = nav.verts[tri["v"][2]]
    if point_in_triangle((spawn_x, spawn_y), a, b, c):
      spawn_tri = tri_id
      break
  if spawn_tri is None:
    best_d = float("inf")
    for tri_id, tri in enumerate(nav.tris):
      if tri["floor_id"] != spawn_floor:
        continue
      cx = sum(nav.verts[i][0] for i in tri["v"]) / 3.0
      cy = sum(nav.verts[i][1] for i in tri["v"]) / 3.0
      d = math.hypot(cx - spawn_x, cy - spawn_y)
      if d < best_d:
        best_d = d
        spawn_tri = tri_id
  if spawn_tri is None:
    fail("could not find a NavMesh triangle for player_spawn")
  reachable = {spawn_tri}
  stack = [spawn_tri]
  while stack:
    tri_id = stack.pop()
    tri = nav.tris[tri_id]
    for neighbour in tri["neighbor"]:
      if neighbour >= 0 and neighbour not in reachable:
        reachable.add(neighbour)
        stack.append(neighbour)
  reachable_floors = sorted({nav.tris[i]["floor_id"] for i in reachable})
  if reachable_floors != [0, 1, 2, 3]:
    fail(f"multi-floor NavMesh reachability failed: reachable floors {reachable_floors}")
  unlinked_ids = [door["id"] for door in doors if door["id"] not in linked_door_ids]

  # Counts and final bounds.
  if len(walls) > IR_MAX_WALLS:
    fail(f"too many walls: {len(walls)} > {IR_MAX_WALLS}")
  if len(doors) > IR_MAX_DOORS:
    fail(f"too many doors: {len(doors)} > {IR_MAX_DOORS}")
  if len(shutters) > IR_MAX_SHUTTERS:
    fail(f"too many shutters: {len(shutters)} > {IR_MAX_SHUTTERS}")
  if len(stairs) > IR_MAX_STAIRS:
    fail(f"too many stairs: {len(stairs)} > {IR_MAX_STAIRS}")
  if len(portals) > IR_MAX_PORTALS:
    fail(f"too many portals: {len(portals)} > {IR_MAX_PORTALS}")
  if len(labels) > IR_MAX_LABELS:
    fail(f"too many labels: {len(labels)} > {IR_MAX_LABELS}")
  if len(nav.verts) > IR_MAX_NAV_VERTS:
    fail(f"too many nav vertices: {len(nav.verts)} > {IR_MAX_NAV_VERTS}")
  if len(nav.tris) > IR_MAX_NAV_TRIS:
    fail(f"too many nav triangles: {len(nav.tris)} > {IR_MAX_NAV_TRIS}")
  if len(strings.data) > IR_MAX_STRING_BYTES:
    fail("string table too large")

  # Floors with world bounds and nav ranges.
  floor_out = []
  for floor in floors_src:
    fid = int(floor["id"])
    xs: list[float] = []
    ys: list[float] = []
    for wall in walls:
      if wall["floor_id"] == fid:
        xs.extend((wall["x0"], wall["x1"]))
        ys.extend((wall["y0"], wall["y1"]))
    for area in floor["_world_areas"]:
      for p in area:
        xs.append(p[0])
        ys.append(p[1])
    if not xs or not ys:
      fail(f"floor {fid} has no geometry")
    first = 0
    for tri_id, tri in enumerate(nav.tris):
      if tri["floor_id"] == fid:
        first = tri_id
        break
    count = sum(1 for tri in nav.tris if tri["floor_id"] == fid)
    floor_out.append({
        "id": fid, "short_name": str(floor["short_name"]),
        "min_x": min(xs), "min_y": min(ys), "max_x": max(xs), "max_y": max(ys),
        "first_nav_tri": first, "nav_tri_count": count,
    })

  # Serialize header and records.
  string_table_bytes = len(strings.data)
  counts = {
      "wall": len(walls), "door": len(doors), "shutter": len(shutters),
      "stair": len(stairs), "portal": len(portals), "label": len(labels),
      "nav_vert": len(nav.verts), "nav_tri": len(nav.tris),
  }
  header = bytearray(struct.pack(
      "<4s13I2f2I", IR_MAGIC, IR_VERSION, 0, 0, 4,
      counts["wall"], counts["door"], counts["shutter"], counts["stair"],
      counts["portal"], counts["label"], counts["nav_vert"], counts["nav_tri"],
      string_table_bytes,
      float(spawn_x), float(spawn_y), spawn_floor, 0))
  if len(header) != HEADER_SIZE:
    fail("internal header size mismatch")
  body = bytearray()
  for floor in floor_out:
    short = floor["short_name"].encode("ascii")[:4]
    short = short + b"\x00" * (4 - len(short))
    body += struct.pack("<B4s3B4f2I", floor["id"], short, 0, 0, 0,
                        floor["min_x"], floor["min_y"], floor["max_x"], floor["max_y"],
                        floor["first_nav_tri"], floor["nav_tri_count"])
  for wall in walls:
    body += struct.pack("<BBH4fI", wall["floor_id"], wall["wall_kind"], 0,
                        wall["x0"], wall["y0"], wall["x1"], wall["y1"], 0)
  for door in doors:
    body += struct.pack("<HBBI6fHH", door["id"], door["floor_id"], door["color"],
                        door["name_offset"], door["x0"], door["y0"], door["x1"], door["y1"],
                        door["nx"], door["ny"], door["room_a"], door["room_b"])
  for shutter in shutters:
    body += struct.pack("<HBB5f", shutter["id"], shutter["floor_id"], 0,
                        shutter["x0"], shutter["y0"], shutter["x1"], shutter["y1"],
                        shutter["thickness"])
  for stair in stairs:
    body += struct.pack("<HBBBBBBHH8f6f2f2ff16s",
                        stair["id"], stair["floor_id"], stair["target_floor_id"],
                        stair["shape"], stair["flags"], stair["tread_count"], 0,
                        stair["paired"], 0,
                        stair["qx"][0], stair["qx"][1], stair["qx"][2], stair["qx"][3],
                        stair["qy"][0], stair["qy"][1], stair["qy"][2], stair["qy"][3],
                        stair["cx"], stair["cy"], stair["ri"], stair["ro"],
                        stair["a0"], stair["a1"],
                        stair["exit_x"], stair["exit_y"],
                        stair["exit_dx"], stair["exit_dy"],
                        stair["travel_cost"],
                        b"\x00" * 16)
  for portal in portals:
    body += struct.pack("<HBBBBH9fI", portal["id"], portal["floor_id"], portal["target_floor_id"],
                        portal["kind"], 0, portal["paired"],
                        portal["x"], portal["y"], portal["radius"],
                        portal["exit_x"], portal["exit_y"],
                        portal["exit_dx"], portal["exit_dy"],
                        portal["travel_cost"], portal["icon_angle"],
                        portal["name_offset"])
  for label in labels:
    body += struct.pack("<BBHI3f", label["floor_id"], label["size_class"], 0,
                        label["text_offset"], label["x"], label["y"], label["max_width"])
  for vert in nav.verts:
    body += struct.pack("<2f", vert[0], vert[1])
  for tri in nav.tris:
    body += struct.pack("<3I3h3BB3h", tri["v"][0], tri["v"][1], tri["v"][2],
                        tri["neighbor"][0], tri["neighbor"][1], tri["neighbor"][2],
                        tri["edge_kind"][0], tri["edge_kind"][1], tri["edge_kind"][2],
                        tri["floor_id"],
                        tri["edge_ref"][0], tri["edge_ref"][1], tri["edge_ref"][2])
  body += strings.data
  blob = bytes(header) + bytes(body)
  crc = zlib.crc32(blob[12:]) & 0xFFFFFFFF
  blob = blob[:8] + struct.pack("<I", crc) + blob[12:]
  stats = {
      "floors": len(floor_out), "walls": len(walls), "doors": len(doors),
      "shutters": len(shutters), "stairs": len(stairs), "portals": len(portals),
      "labels": len(labels), "nav_verts": len(nav.verts), "nav_tris": len(nav.tris),
      "door_links": door_links, "stair_links": stair_links,
      "portal_links": portal_links, "repair_links": repair_links,
      "reachable_tris": len(reachable),
      "reachable_floors": reachable_floors,
      "bytes": len(blob),
      "unlinked_doors": len(unlinked_ids), "unlinked_ids": unlinked_ids,
  }
  return blob, stats


def main() -> int:
  try:
    source = load_source()
    blob, stats = compile_map(source)
  except CompileError as exc:
    print(f"compile_map: error: {exc}", file=sys.stderr)
    return 1
  os.makedirs(os.path.dirname(OUTPUT), exist_ok=True)
  tmp = OUTPUT + ".tmp"
  with open(tmp, "wb") as f:
    f.write(blob)
    f.flush()
    os.fsync(f.fileno())
  os.replace(tmp, OUTPUT)
  print("compile_map: wrote", OUTPUT)
  print("  floors={floors} walls={walls} doors={doors} shutters={shutters} labels={labels}".format(**stats))
  print("  stairs={stairs} portals={portals} nav_verts={nav_verts} nav_tris={nav_tris} bytes={bytes}".format(**stats))
  print("  door_links={door_links} stair_links={stair_links} portal_links={portal_links}"
        " repair_links={repair_links}".format(**stats))
  print("  reachable {reachable_tris}/{nav_tris} triangles across floors {reachable_floors}".format(**stats))
  if stats["unlinked_doors"]:
    print(f"  note: {stats['unlinked_doors']} doors have no two-sided NavMesh link:"
          f" {stats['unlinked_ids']}")
  return 0


if __name__ == "__main__":
  sys.exit(main())
