#!/usr/bin/env python3
"""Ink Ribbon offline map compiler.

Pipeline
--------
  map_source.json (per-floor calibrated pixel/world geometry)
    -> planar wall network (DCEL, deduplicated, door/shutter gaps preserved)
    -> watertight walkable faces with enclosed voids as holes
    -> constrained triangulated NavMesh (door / opening / stair / portal links)
    -> data/care_center.irmap (IRMP v2, byte-exact with src/map_types.h)

The compiler is intentionally strict: any unlinked door, unreachable NavMesh
triangle, missing room label, bad vertical anchor or invalid geometry aborts
the build.
"""

from __future__ import annotations

import ast
import json
import math
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "tools", "map_source.json")
OUTPUT = os.path.join(ROOT, "data", "care_center.irmap")
AUDIT = os.path.join(ROOT, "build", "audit")

SNAP = 0.05
EPS = 1e-7
compiled_cross_links = []

# IRMP v2 constants (mirrored from src/map_types.h)
IR_NO_ID = 0xFFFF
WALL_OUTLINE = 0
WALL_RAILING = 1
DOOR_WHITE, DOOR_RED, DOOR_BLUE = 0, 1, 2
STAIR_STRAIGHT, STAIR_CURVED_ARC = 0, 1
PORTAL_ELEVATOR, PORTAL_LADDER = 0, 1
EDGE_OPEN, EDGE_DOOR, EDGE_STAIR_PORTAL, EDGE_VERTICAL_PORTAL = 0, 1, 2, 3
LABEL_SMALL, LABEL_NORMAL, LABEL_MAJOR = 0, 1, 2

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


class MapError(Exception):
    pass


def fail(msg: str) -> None:
    raise MapError(msg)


# ---------------------------------------------------------------------------
# Small computational geometry helpers
# ---------------------------------------------------------------------------

def area2(poly) -> float:
    s = 0.0
    for i, (x0, y0) in enumerate(poly):
        x1, y1 = poly[(i + 1) % len(poly)]
        s += x0 * y1 - x1 * y0
    return s


def cross(a, b, c) -> float:
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def dist2(a, b) -> float:
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2


def snap(p, tol=SNAP):
    return (round(p[0] / tol) * tol, round(p[1] / tol) * tol)


def on_segment(a, b, p, eps=1e-6) -> bool:
    if abs(cross(a, b, p)) > eps:
        return False
    return (min(a[0], b[0]) - eps <= p[0] <= max(a[0], b[0]) + eps and
            min(a[1], b[1]) - eps <= p[1] <= max(a[1], b[1]) + eps)


def segment_intersection(a, b, c, d, eps=1e-9):
    """Proper crossing or T-junction point, else None (parallel -> None)."""
    r = (b[0] - a[0], b[1] - a[1])
    s = (d[0] - c[0], d[1] - c[1])
    den = r[0] * s[1] - r[1] * s[0]
    if abs(den) < eps:
        return None
    t = ((c[0] - a[0]) * s[1] - (c[1] - a[1]) * s[0]) / den
    u = ((c[0] - a[0]) * r[1] - (c[1] - a[1]) * r[0]) / den
    if -1e-9 <= t <= 1.0 + 1e-9 and -1e-9 <= u <= 1.0 + 1e-9:
        return (a[0] + t * r[0], a[1] + t * r[1])
    return None


def point_in_poly(p, poly) -> bool:
    inside = False
    j = len(poly) - 1
    for i, (xi, yi) in enumerate(poly):
        xj, yj = poly[j]
        if ((yi > p[1]) != (yj > p[1])) and (
                p[0] < (xj - xi) * (p[1] - yi) / (yj - yi + 1e-300) + xi):
            inside = not inside
        j = i
    return inside


def point_in_tri(p, a, b, c, eps=1e-9) -> bool:
    d1 = cross(a, b, p)
    d2 = cross(b, c, p)
    d3 = cross(c, a, p)
    neg = d1 < -eps or d2 < -eps or d3 < -eps
    pos = d1 > eps or d2 > eps or d3 > eps
    return not (neg and pos)


def point_in_tri_strict(p, a, b, c, eps=1e-9) -> bool:
    d1 = cross(a, b, p)
    d2 = cross(b, c, p)
    d3 = cross(c, a, p)
    return ((d1 > eps and d2 > eps and d3 > eps) or
            (d1 < -eps and d2 < -eps and d3 < -eps))


def polygon_interior_point(poly):
    """A point strictly inside a simple polygon (robust for concave shapes)."""
    n = len(poly)
    if n < 3:
        return poly[0] if poly else (0.0, 0.0)
    ar = area2(poly)
    sgn = 1.0 if ar >= 0 else -1.0
    # try the centroid first
    cx = sum(p[0] for p in poly) / n
    cy = sum(p[1] for p in poly) / n
    if point_in_poly((cx, cy), poly):
        return (cx, cy)
    # fan triangulation from vertex 0: use the centroid of the largest triangle
    best = None
    for i in range(1, n - 1):
        a, b, c = poly[0], poly[i], poly[i + 1]
        t = abs(cross(a, b, c)) * 0.5
        if t > 1e-12 and (best is None or t > best[0]):
            best = (t, ((a[0] + b[0] + c[0]) / 3.0, (a[1] + b[1] + c[1]) / 3.0))
    if best and point_in_poly(best[1], poly):
        return best[1]
    # offset an edge midpoint toward the interior
    for i in range(n):
        a, b = poly[i], poly[(i + 1) % n]
        m = ((a[0] + b[0]) / 2.0, (a[1] + b[1]) / 2.0)
        nx, ny = -(b[1] - a[1]), b[0] - a[0]
        ln = math.hypot(nx, ny)
        if ln < 1e-12:
            continue
        for s in (1.0, -1.0):
            p = (m[0] + s * nx / ln * 0.05, m[1] + s * ny / ln * 0.05)
            if point_in_poly(p, poly):
                return p
    return (cx, cy)


# ---------------------------------------------------------------------------
# Geometry hygiene (strict source + compiled assertions / report)
# ---------------------------------------------------------------------------

# Documented genuine curved / angled corridors. Everything else must be
# strictly horizontal or vertical (and 3F must be 100% orthogonal).
GEOMETRY_ZONES_SOURCE_PX = {
    "B": [
        ("Collection Pool SE curve", (1378.5, 918.0, 1511.0, 1052.0)),
        ("NE angled/curved corridor", (1990.0, 250.0, 2236.0, 493.0)),
    ],
    "1F": [
        ("Central Hall left curved bay", (1255.0, 670.0, 1286.0, 756.0)),
        ("Central Hall right curved bay", (1387.0, 670.0, 1420.0, 765.0)),
    ],
    "2F": [
        ("Bar & Lounge east scalloped bay", (744.0, 382.0, 760.0, 601.0)),
        ("Gallery north curved bay", (742.0, 605.0, 856.0, 622.0)),
        ("Lead Researcher's Office west bay", (1706.0, 1083.0, 1743.0, 1168.0)),
    ],
    "3F": [],
}

GEOMETRY_ZONES_WORLD = {
    "B": [
        ("Collection Pool SE curve", (1169.0, 1110.0, 1256.0, 1197.0)),
        ("NE angled/curved corridor", (1560.0, 682.0, 1720.0, 840.0)),
    ],
    "1F": [
        ("Central Hall left curved bay", (1255.0, 670.0, 1286.0, 756.0)),
        ("Central Hall right curved bay", (1387.0, 670.0, 1420.0, 765.0)),
    ],
    "2F": [
        ("Bar & Lounge east scalloped bay", (1045.0, 348.5, 1062.0, 541.5)),
        ("Gallery north curved bay", (1043.0, 542.5, 1145.5, 560.0)),
        ("Lead Researcher's Office west bay", (1883.0, 959.0, 1918.0, 1035.0)),
    ],
    "3F": [],
}


def _geom_angle_dev(a, b) -> float:
    dx = abs(b[0] - a[0])
    dy = abs(b[1] - a[1])
    if dx < 1e-9 and dy < 1e-9:
        return 0.0
    return math.degrees(math.atan2(min(dx, dy), max(dx, dy)))


def _geom_in_zones(p, zones) -> bool:
    return any(x0 <= p[0] <= x1 and y0 <= p[1] <= y1
               for _, (x0, y0, x1, y1) in zones)


def _geom_closest(p, a, b):
    dx = b[0] - a[0]
    dy = b[1] - a[1]
    l2 = dx * dx + dy * dy
    if l2 <= 1e-18:
        return a, math.hypot(p[0] - a[0], p[1] - a[1])
    t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l2))
    q = (a[0] + t * dx, a[1] + t * dy)
    return q, math.hypot(p[0] - q[0], p[1] - q[1])


def _geometry_source_counts(src_floor):
    name = str(src_floor["short_name"])
    zones = GEOMETRY_ZONES_SOURCE_PX.get(name, [])
    loops = list(src_floor.get("outline", [])) + list(src_floor.get("outline_holes", []))
    walls = src_floor.get("walls", [])
    outline_skew = 0
    wall_skew = 0
    curve_zone_edges = 0
    for loop in loops:
        n = len(loop)
        for i in range(n):
            a = loop[i]; b = loop[(i + 1) % n]
            if _geom_angle_dev(a, b) > 0.01:
                mid = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5)
                if _geom_in_zones(mid, zones):
                    curve_zone_edges += 1
                else:
                    outline_skew += 1
    for w in walls:
        if _geom_angle_dev((w[0], w[1]), (w[2], w[3])) > 0.01:
            wall_skew += 1
    door_skew = sum(
        1 for d in src_floor.get("doors", [])
        if _geom_angle_dev(d["p0"], d["p1"]) > 0.01
    )
    shutter_skew = sum(
        1 for s in src_floor.get("shutters", [])
        if _geom_angle_dev((s["x0"], s["y0"]), (s["x1"], s["y1"])) > 0.01
    )
    segs = []
    for loop in loops:
        n = len(loop)
        for i in range(n):
            a = (float(loop[i][0]), float(loop[i][1]))
            b = (float(loop[(i + 1) % n][0]), float(loop[(i + 1) % n][1]))
            if math.hypot(a[0] - b[0], a[1] - b[1]) > 1e-9:
                segs.append((a, b))
    for w in walls:
        a = (float(w[0]), float(w[1])); b = (float(w[2]), float(w[3]))
        if math.hypot(a[0] - b[0], a[1] - b[1]) > 1e-9:
            segs.append((a, b))
    gaps = 0
    for si, (a, b) in enumerate(segs):
        for p in (a, b):
            connected = False
            best = 1e18
            for sj, (a2, b2) in enumerate(segs):
                if sj == si:
                    continue
                _, d = _geom_closest(p, a2, b2)
                if d <= 1e-4:
                    connected = True
                    break
                if d < best:
                    best = d
            if not connected and 0.5 <= best <= 12.0:
                gaps += 1
    axis = []
    for a, b in segs:
        if abs(a[1] - b[1]) <= 0.05 and abs(a[0] - b[0]) > 0.05:
            axis.append(("H", a[1], min(a[0], b[0]), max(a[0], b[0])))
        elif abs(a[0] - b[0]) <= 0.05 and abs(a[1] - b[1]) > 0.05:
            axis.append(("V", a[0], min(a[1], b[1]), max(a[1], b[1])))
    slivers = 0
    duplicate_overlaps = 0
    for i in range(len(axis)):
        o1, c1, lo1, hi1 = axis[i]
        for j in range(i + 1, len(axis)):
            o2, c2, lo2, hi2 = axis[j]
            if o1 != o2:
                continue
            if min(hi1, hi2) - max(lo1, lo2) <= 1.0:
                continue
            d = abs(c1 - c2)
            if d < 0.1:
                duplicate_overlaps += 1
            elif d <= 3.5:
                slivers += 1
    return {
        "outline_skew": outline_skew,
        "wall_skew": wall_skew,
        "curve_zone_edges": curve_zone_edges,
        "door_skew": door_skew,
        "shutter_skew": shutter_skew,
        "near_miss_gaps": gaps,
        "parallel_slivers": slivers,
        "duplicate_overlaps": duplicate_overlaps,
    }


def _geometry_compiled_counts(floor: FloorData, dcel):
    zones = GEOMETRY_ZONES_WORLD.get(floor.name, [])
    outline_skew = 0
    curve_zone_edges = 0
    door_skew = 0
    shutter_skew = 0
    for e in dcel.edges:
        a = dcel.vertices[e["a"]]
        b = dcel.vertices[e["b"]]
        if _geom_angle_dev(a, b) <= 0.01:
            continue
        if e["kind"] == "wall":
            mid = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5)
            if _geom_in_zones(mid, zones):
                curve_zone_edges += 1
            else:
                outline_skew += 1
        elif e["kind"] == "door":
            door_skew += 1
        elif e["kind"] == "shutter":
            shutter_skew += 1
    return {
        "outline_skew": outline_skew,
        "curve_zone_edges": curve_zone_edges,
        "door_skew": door_skew,
        "shutter_skew": shutter_skew,
    }


def assert_source_geometry_hygiene(floor: FloorData) -> dict:
    counts = _geometry_source_counts(floor.src)
    problems = []
    if counts["outline_skew"]:
        problems.append(f"{counts['outline_skew']} skewed outline wall(s) outside zones")
    if counts["wall_skew"]:
        problems.append(f"{counts['wall_skew']} skewed interior wall(s)")
    if counts["door_skew"]:
        problems.append(f"{counts['door_skew']} skewed door(s)")
    if counts["shutter_skew"]:
        problems.append(f"{counts['shutter_skew']} skewed shutter(s)")
    if counts["near_miss_gaps"]:
        problems.append(f"{counts['near_miss_gaps']} near-miss gap(s) (0.5-12)")
    if counts["parallel_slivers"]:
        problems.append(f"{counts['parallel_slivers']} parallel sliver(s) (0.1-3.5)")
    if counts["duplicate_overlaps"]:
        problems.append(f"{counts['duplicate_overlaps']} exact duplicate overlap(s)")
    if floor.name == "3F" and counts["curve_zone_edges"]:
        problems.append(f"{counts['curve_zone_edges']} non-orthogonal edge(s) on 3F")
    if problems:
        fail(f"{floor.name}: geometry hygiene failed: " + "; ".join(problems))
    return counts


def assert_compiled_geometry_hygiene(floor: FloorData, dcel) -> dict:
    counts = _geometry_compiled_counts(floor, dcel)
    problems = []
    if counts["outline_skew"]:
        problems.append(f"{counts['outline_skew']} compiled skewed outline wall(s) outside zones")
    if counts["door_skew"]:
        problems.append(f"{counts['door_skew']} compiled skewed door(s)")
    if counts["shutter_skew"]:
        problems.append(f"{counts['shutter_skew']} compiled skewed shutter(s)")
    if floor.name == "3F" and counts["curve_zone_edges"]:
        problems.append(f"{counts['curve_zone_edges']} compiled non-orthogonal wall(s) on 3F")
    if problems:
        fail(f"{floor.name}: compiled geometry hygiene failed: " + "; ".join(problems))
    return counts


# ---------------------------------------------------------------------------
# Calibration / source loading
# ---------------------------------------------------------------------------

def load_source() -> dict:
    with open(SOURCE, "r", encoding="utf-8") as f:
        return json.load(f)


class FloorData:
    def __init__(self, src: dict):
        self.src = src
        self.id = int(src["id"])
        self.name = str(src["short_name"])
        cal = src["calibration"]
        self.ox = float(cal["px_origin_x"])
        self.oy = float(cal["px_origin_y"])
        self.scale = float(cal["px_per_world_unit"])
        if self.scale <= 0:
            fail(f"{self.name}: px_per_world_unit must be positive")
        self.px_space = str(src.get("coord_space", "world")) == "px"
        self.outline = [self.to_world_loop(l) for l in src.get("outline", [])]
        self.outline_holes = [self.to_world_loop(l) for l in src.get("outline_holes", [])]
        self.walls = [self.to_world_seg(w) for w in src.get("walls", [])]
        self.arcs = [self.to_world_arc(a) for a in src.get("arcs", [])]
        self.openings = [self.to_world_seg(w) for w in src.get("openings", [])]
        self.doors = []
        for i, d in enumerate(src.get("doors", [])):
            p0 = self.to_world(d["p0"])
            p1 = self.to_world(d["p1"])
            dx, dy = p1[0] - p0[0], p1[1] - p0[1]
            ln = math.hypot(dx, dy)
            if ln < 1e-6:
                fail(f"{self.name}: door {i} has zero length")
            self.doors.append({
                "id": i,
                "p0": p0, "p1": p1,
                "nx": -dy / ln, "ny": dx / ln,
                "color": self.door_color(d.get("color", "white")),
                "name": str(d.get("name", "")),
                "room_a": d.get("room_a"),
                "room_b": d.get("room_b"),
            })
        self.shutters = []
        for i, s in enumerate(src.get("shutters", [])):
            self.shutters.append({
                "id": i,
                "p0": self.to_world((s["x0"], s["y0"])),
                "p1": self.to_world((s["x1"], s["y1"])),
                "thickness": float(s.get("thickness", 10.0)),
            })
        self.seeds = [{"x": self.to_world((s["x"], s["y"]))[0],
                       "y": self.to_world((s["x"], s["y"]))[1],
                       "name": s.get("name", "")} for s in src.get("seeds", [])]
        self.labels = []
        for lab in src.get("labels", []):
            p = self.to_world((lab["x"], lab["y"]))
            self.labels.append({
                "text": str(lab["text"]), "x": p[0], "y": p[1],
                "size": str(lab.get("size", "normal")),
                "max_width": float(lab.get("max_width", 160.0)),
            })
        self.stairs = src.get("stairs", [])
        self.portals = src.get("portals", [])

    def door_color(self, c) -> int:
        if isinstance(c, int):
            return c
        return {"white": DOOR_WHITE, "red": DOOR_RED, "blue": DOOR_BLUE}.get(str(c).lower(), DOOR_WHITE)

    def to_world(self, p):
        if self.px_space:
            return ((float(p[0]) - self.ox) / self.scale,
                    (float(p[1]) - self.oy) / self.scale)
        return (float(p[0]), float(p[1]))

    def to_world_loop(self, loop):
        return [self.to_world(p) for p in loop]

    def to_world_seg(self, w):
        a = self.to_world((w[0], w[1]))
        b = self.to_world((w[2], w[3]))
        return [a[0], a[1], b[0], b[1]]

    def to_world_arc(self, a):
        c = self.to_world((a["cx"], a["cy"]))
        return {
            "cx": c[0], "cy": c[1],
            "r": float(a["r"]) / (self.scale if self.px_space else 1.0),
            "a0": float(a.get("angle_start", 0.0)),
            "a1": float(a.get("angle_end", 360.0)),
            "steps": int(a.get("steps", 24)),
            "kind": str(a.get("kind", "wall")),
        }

    def to_px(self, p):
        return (p[0] * self.scale + self.ox, p[1] * self.scale + self.oy)

    def to_px_loop(self, loop):
        return [self.to_px(p) for p in loop]

    def bounds(self):
        pts = []
        for loop in self.outline:
            pts.extend(loop)
        if not pts:
            return (0.0, 0.0, 0.0, 0.0)
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        return (min(xs), min(ys), max(xs), max(ys))


# ---------------------------------------------------------------------------
# Segment network: door/shutter/opening gaps, snapping and splitting
# ---------------------------------------------------------------------------

def arc_segments(arc: dict):
    out = []
    cx, cy, r = arc["cx"], arc["cy"], arc["r"]
    a0, a1 = arc["a0"], arc["a1"]
    if a1 < a0:
        a0, a1 = a1, a0
    steps = max(4, int(arc["steps"]))
    for i in range(steps):
        t0 = a0 + (a1 - a0) * i / steps
        t1 = a0 + (a1 - a0) * (i + 1) / steps
        out.append((
            (cx + r * math.cos(math.radians(t0)), cy + r * math.sin(math.radians(t0))),
            (cx + r * math.cos(math.radians(t1)), cy + r * math.sin(math.radians(t1))),
        ))
    return out


def stair_railing_segments(floor: FloorData, st: dict):
    shape = str(st.get("shape", "straight"))
    if shape == "curved":
        cx, cy = floor.to_world((float(st["cx"]), float(st["cy"])))
        r_in = float(st["r_inner"]) / (floor.scale if floor.px_space else 1.0)
        r_out = float(st["r_outer"]) / (floor.scale if floor.px_space else 1.0)
        a0 = math.radians(float(st["angle_start"]))
        a1 = math.radians(float(st["angle_end"]))
        steps = max(8, int(st.get("tessellation", 24)))
        out = []
        for r in (r_in, r_out):
            for i in range(steps):
                t0 = a0 + (a1 - a0) * i / steps
                t1 = a0 + (a1 - a0) * (i + 1) / steps
                out.append(((cx + r * math.cos(t0), cy + r * math.sin(t0)),
                            (cx + r * math.cos(t1), cy + r * math.sin(t1))))
        return out
    q = [floor.to_world(p) for p in st["quad"]]
    return [(q[0], q[3]), (q[1], q[2])]


def collect_base_segments(floor: FloorData):
    segs = []
    for loop in floor.outline + floor.outline_holes:
        n = len(loop)
        for i in range(n):
            a, b = loop[i], loop[(i + 1) % n]
            if dist2(a, b) > 1e-12:
                segs.append({"a": a, "b": b, "kind": "wall", "ref": -1})
    for w in floor.walls:
        a, b = (w[0], w[1]), (w[2], w[3])
        if dist2(a, b) > 1e-12:
            segs.append({"a": a, "b": b, "kind": "wall", "ref": -1})
    for arc in floor.arcs:
        for a, b in arc_segments(arc):
            segs.append({"a": a, "b": b, "kind": "wall" if arc["kind"] != "railing" else "railing",
                         "ref": -1})
    wall_lines = [(s["a"], s["b"]) for s in segs if s["kind"] in ("wall", "railing")]
    for st in floor.stairs:
        is_straight = st["shape"] == "straight"
        tol_rail = 5.0 if is_straight else 3.5
        for a, b in stair_railing_segments(floor, st):
            # skip railing pieces that lie on or parallel-flush to an existing wall
            redundant = False
            abx, aby = b[0] - a[0], b[1] - a[1]
            ablen = math.hypot(abx, aby)
            for wa, wb in wall_lines:
                da = _closest_on_segment(a, wa, wb)[1]
                db = _closest_on_segment(b, wa, wb)[1]
                if da < tol_rail and db < tol_rail:
                    if not is_straight:
                        redundant = True
                        break
                    wlen = math.hypot(wb[0] - wa[0], wb[1] - wa[1])
                    if ablen > 1e-6 and wlen > 1e-6:
                        dot = abs((abx * (wb[0] - wa[0]) + aby * (wb[1] - wa[1])) / (ablen * wlen))
                        if dot > 0.98:
                            redundant = True
                            break
            if not redundant:
                segs.append({"a": a, "b": b, "kind": "railing", "ref": -1})
    for d in floor.doors:
        segs.append({"a": d["p0"], "b": d["p1"], "kind": "door", "ref": d["id"]})
    for s in floor.shutters:
        segs.append({"a": s["p0"], "b": s["p1"], "kind": "shutter", "ref": s["id"]})
    for o in floor.openings:
        segs.append({"a": (o[0], o[1]), "b": (o[2], o[3]), "kind": "open", "ref": -1})
    return segs


def _cut_params(a, b, c, d, tol=1e-4):
    """If segment cd lies on ab, return (t0,t1) parameter interval of cd."""
    abx, aby = b[0] - a[0], b[1] - a[1]
    ln = math.hypot(abx, aby)
    if ln < 1e-12:
        return None
    ux, uy = abx / ln, aby / ln
    # endpoints of cd must lie on the infinite line of ab
    for p in (c, d):
        if abs((p[0] - a[0]) * uy - (p[1] - a[1]) * ux) > 0.15:
            return None
    # and cd must be parallel to ab
    cdx, cdy = d[0] - c[0], d[1] - c[1]
    if abs(ux * cdy - uy * cdx) > 0.15 * max(1.0, math.hypot(cdx, cdy)):
        return None
    t0 = ((c[0] - a[0]) * ux + (c[1] - a[1]) * uy) / ln
    t1 = ((d[0] - a[0]) * ux + (d[1] - a[1]) * uy) / ln
    if t0 > t1:
        t0, t1 = t1, t0
    t0 = max(0.0, t0)
    t1 = min(1.0, t1)
    if t1 - t0 <= 1e-5:
        return None
    return (t0, t1)


def cut_segments(segs):
    """Remove wall portions covered by collinear door / opening / shutter edges."""
    cutters = [s for s in segs if s["kind"] in ("door", "open", "shutter")]
    out = []
    for s in segs:
        if s["kind"] != "wall" and s["kind"] != "railing":
            out.append(s)
            continue
        a, b = s["a"], s["b"]
        intervals = []
        for c in cutters:
            iv = _cut_params(a, b, c["a"], c["b"])
            if iv:
                intervals.append(iv)
        if not intervals:
            out.append(s)
            continue
        intervals.sort()
        merged = []
        for t0, t1 in intervals:
            if not merged or t0 > merged[-1][1] + 1e-6:
                merged.append([t0, t1])
            else:
                merged[-1][1] = max(merged[-1][1], t1)
        dx, dy = b[0] - a[0], b[1] - a[1]
        cur = 0.0
        for t0, t1 in merged:
            if t0 > cur + 1e-6:
                out.append({**s, "a": (a[0] + dx * cur, a[1] + dy * cur),
                            "b": (a[0] + dx * t0, a[1] + dy * t0)})
            cur = max(cur, t1)
        if cur < 1.0 - 1e-6:
            out.append({**s, "a": (a[0] + dx * cur, a[1] + dy * cur), "b": b})
    return out


def _seg_grid(segs, cell=32.0):
    grid = {}
    for i, s in enumerate(segs):
        x0, x1 = sorted((s["a"][0], s["b"][0]))
        y0, y1 = sorted((s["a"][1], s["b"][1]))
        gx0, gx1 = int(math.floor(x0 / cell)), int(math.floor(x1 / cell))
        gy0, gy1 = int(math.floor(y0 / cell)), int(math.floor(y1 / cell))
        for gx in range(gx0, gx1 + 1):
            for gy in range(gy0, gy1 + 1):
                grid.setdefault((gx, gy), []).append(i)
    return grid


def weld_segments(segs, tol=0.2):
    """Snap near-miss endpoints onto nearby segments so T-junctions close."""
    for _ in range(2):
        grid = _seg_grid(segs)
        changed = False
        cell = 32.0
        for i, s in enumerate(segs):
            for key in ("a", "b"):
                p = s[key]
                gx, gy = int(math.floor(p[0] / cell)), int(math.floor(p[1] / cell))
                cand = set()
                for dx in (-1, 0, 1):
                    for dy in (-1, 0, 1):
                        cand.update(grid.get((gx + dx, gy + dy), ()))
                best = None
                for j in cand:
                    if i == j:
                        continue
                    t = segs[j]
                    q, d = _closest_on_segment(p, t["a"], t["b"])
                    if d <= tol and d > 1e-9 and (best is None or d < best[0]):
                        best = (d, q)
                if best is not None:
                    s[key] = best[1]
                    changed = True
        if not changed:
            break
    return segs


def cluster_segment_vertices(segs, tol=0.12):
    """Merge endpoints that are within tol into one canonical vertex."""
    cells = {}
    def canon(p):
        gx, gy = int(math.floor(p[0] / tol)), int(math.floor(p[1] / tol))
        best = None
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for q in cells.get((gx + dx, gy + dy), ()):
                    d = dist2(p, q)
                    if d <= tol * tol and (best is None or d < best[0]):
                        best = (d, q)
        if best is not None:
            return best[1]
        cells.setdefault((gx, gy), []).append(p)
        return p
    for s in segs:
        s["a"] = canon(s["a"])
        s["b"] = canon(s["b"])
    return [s for s in segs if dist2(s["a"], s["b"]) > 1e-9]


def split_segments(segs):
    """Snap and split every segment at every intersection / T-junction."""
    snapped = []
    for s in segs:
        a = snap(s["a"])
        b = snap(s["b"])
        if a == b:
            continue
        snapped.append({**s, "a": a, "b": b})
    snapped = weld_segments(snapped)
    for _ in range(4):
        split_points = [[s["a"], s["b"]] for s in snapped]
        grid = _seg_grid(snapped, cell=40.0)
        pairs = set()
        for ids in grid.values():
            n = len(ids)
            for ii in range(n):
                i = ids[ii]
                for jj in range(ii + 1, n):
                    j = ids[jj]
                    if i != j:
                        pairs.add((i, j) if i < j else (j, i))
        changed = False
        for i, j in pairs:
            si, sj = snapped[i], snapped[j]
            r = (si["b"][0] - si["a"][0], si["b"][1] - si["a"][1])
            t = (sj["b"][0] - sj["a"][0], sj["b"][1] - sj["a"][1])
            den = r[0] * t[1] - r[1] * t[0]
            if abs(den) < 1e-9:
                for p in (si["a"], si["b"]):
                    if on_segment(sj["a"], sj["b"], p) and p not in split_points[j]:
                        split_points[j].append(p)
                        changed = True
                for p in (sj["a"], sj["b"]):
                    if on_segment(si["a"], si["b"], p) and p not in split_points[i]:
                        split_points[i].append(p)
                        changed = True
                continue
            p = segment_intersection(si["a"], si["b"], sj["a"], sj["b"])
            if p is None:
                continue
            p = snap(p)
            for k in (i, j):
                if p != snapped[k]["a"] and p != snapped[k]["b"] and p not in split_points[k]:
                    split_points[k].append(p)
                    changed = True
        if not changed:
            break
        out = []
        for s, pts in zip(snapped, split_points):
            dx = s["b"][0] - s["a"][0]
            dy = s["b"][1] - s["a"][1]
            pts = sorted(pts, key=lambda p: (p[0] - s["a"][0]) * dx + (p[1] - s["a"][1]) * dy)
            for a, b in zip(pts, pts[1:]):
                if a != b:
                    out.append({**s, "a": a, "b": b})
        snapped = weld_segments(out)
    return cluster_segment_vertices(snapped)


# ---------------------------------------------------------------------------
# DCEL
# ---------------------------------------------------------------------------

class DCEL:
    def __init__(self, segs):
        self.vertices = []
        self.vindex = {}
        self.half = []
        self.edges = []
        self._add_edges(segs)
        self._build_half_edges()
        self._trace_faces()

    def vid(self, p):
        if p not in self.vindex:
            self.vindex[p] = len(self.vertices)
            self.vertices.append(p)
        return self.vindex[p]

    def _add_edges(self, segs):
        seen = {}
        priority = {"door": 4, "shutter": 3, "open": 2, "railing": 1, "wall": 1}
        for s in segs:
            a = self.vid(s["a"])
            b = self.vid(s["b"])
            if a == b:
                continue
            key = (min(a, b), max(a, b))
            if key in seen:
                if priority[s["kind"]] > priority[seen[key]["kind"]]:
                    seen[key] = s
                continue
            seen[key] = s
        for (a, b), s in sorted(seen.items()):
            eid = len(self.edges)
            self.edges.append({"a": a, "b": b, "kind": s["kind"], "ref": s["ref"]})
            h0 = len(self.half)
            self.half.append({"id": h0, "origin": a, "dest": b, "edge": eid,
                              "twin": h0 + 1, "next": -1, "face": -1})
            self.half.append({"id": h0 + 1, "origin": b, "dest": a, "edge": eid,
                              "twin": h0, "next": -1, "face": -1})

    def _build_half_edges(self):
        outgoing = {i: [] for i in range(len(self.vertices))}
        for h in self.half:
            outgoing[h["origin"]].append(h["id"])
        for v, ids in outgoing.items():
            px, py = self.vertices[v]
            ids.sort(key=lambda hid: math.atan2(
                self.vertices[self.half[hid]["dest"]][1] - py,
                self.vertices[self.half[hid]["dest"]][0] - px))
        self.outgoing = outgoing
        for h in self.half:
            v = h["dest"]
            ids = outgoing[v]
            twin = h["twin"]
            pos = ids.index(twin)
            h["next"] = ids[(pos - 1) % len(ids)]

    def _trace_faces(self):
        self.faces = []
        for h in self.half:
            if h["face"] != -1:
                continue
            fid = len(self.faces)
            cycle = []
            hedges = []
            cur = h["id"]
            start = cur
            guard = 0
            while True:
                self.half[cur]["face"] = fid
                cycle.append(self.half[cur]["origin"])
                hedges.append(cur)
                cur = self.half[cur]["next"]
                guard += 1
                if cur == start or guard > len(self.half) + 4:
                    break
            pts = [self.vertices[i] for i in cycle]
            a = area2(pts) * 0.5 if len(pts) >= 3 else 0.0
            self.faces.append({"id": fid, "cycle": cycle, "polygon": pts,
                               "area": a, "hedges": hedges})

    def edge_kind(self, a, b):
        va = self.vindex.get(a)
        vb = self.vindex.get(b)
        if va is None or vb is None:
            return None
        for eid, e in enumerate(self.edges):
            if {e["a"], e["b"]} == {va, vb}:
                return e
        return None


# ---------------------------------------------------------------------------
# Triangulation with hole bridge cutting
# ---------------------------------------------------------------------------

def _segments_cross_properly(a, b, c, d):
    def orient(p, q, r):
        v = cross(p, q, r)
        return 1 if v > 1e-9 else (-1 if v < -1e-9 else 0)
    o1, o2, o3, o4 = orient(a, b, c), orient(a, b, d), orient(c, d, a), orient(c, d, b)
    if o1 != o2 and o3 != o4:
        return True
    return False


def _bridge_holes(outer, holes):
    """Splice each hole into the outer ring with a non-crossing bridge."""
    outer = list(outer)
    remaining = [list(h) for h in holes]
    while remaining:
        hole = remaining[0]
        # hole winding must be opposite to the host ring
        if (area2(hole) > 0) == (area2(outer) > 0):
            hole.reverse()
        other_edges = []
        for sidx, h2 in enumerate(remaining):
            for j in range(len(h2)):
                other_edges.append((h2[j], h2[(j + 1) % len(h2)], sidx))
        best = None
        # choose the shortest visible bridge between any pair of vertices
        for oi, op in enumerate(outer):
            for hi, hp in enumerate(hole):
                d = dist2(op, hp)
                if best is not None and d >= best[0]:
                    continue
                ok = True
                # bridge must be inside the outer polygon
                mid = ((op[0] + hp[0]) / 2.0, (op[1] + hp[1]) / 2.0)
                if not point_in_poly(mid, outer):
                    ok = False
                if ok:
                    for k, q in enumerate(outer):
                        r = outer[(k + 1) % len(outer)]
                        if q == op or r == op:
                            continue
                        if _segments_cross_properly(op, hp, q, r):
                            ok = False
                            break
                if ok:
                    for q, r, sidx in other_edges:
                        if sidx == 0 and (q == hp or r == hp):
                            continue
                        if _segments_cross_properly(op, hp, q, r):
                            ok = False
                            break
                        hit = segment_intersection(op, hp, q, r)
                        if hit is not None and min(dist2(hit, op), dist2(hit, hp)) > 1e-12:
                            ok = False
                            break
                if ok and point_in_poly(hp, outer):
                    best = (d, oi, hi)
        if best is None:
            fail("could not bridge an enclosed hole")
        _, oi, hi = best
        op = outer[oi]
        hole = hole[hi:] + hole[:hi]
        outer = outer[:oi + 1] + hole + [hole[0], op] + outer[oi + 1:]
        remaining.pop(0)
    return outer


def _insert_ring_vertices(tris, ring):
    """Split triangles so every ring vertex lies on a triangle edge/vertex.

    Ear clipping may legally discard collinear boundary vertices; the NavMesh
    needs them so door/opening edges survive as triangle edges.
    """
    def split_one(tri, guard=0):
        if guard > 64:
            return [tri]
        for k in range(3):
            a, b = tri[k], tri[(k + 1) % 3]
            c = tri[(k + 2) % 3]
            abx, aby = b[0] - a[0], b[1] - a[1]
            ln = math.hypot(abx, aby)
            if ln < 1e-9:
                continue
            pts = []
            for p in ring:
                if dist2(p, a) < 1e-12 or dist2(p, b) < 1e-12:
                    continue
                # distance from the ring point to the triangle edge
                t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / (ln * ln)
                if t <= 1e-9 or t >= 1.0 - 1e-9:
                    continue
                qx = a[0] + t * abx
                qy = a[1] + t * aby
                if (p[0] - qx) ** 2 + (p[1] - qy) ** 2 > 0.05 ** 2:
                    continue
                if True:
                    if all(dist2(p, q) > 1e-12 for q in pts):
                        pts.append(p)
            if not pts:
                continue
            pts.sort(key=lambda p: (p[0] - a[0]) * abx + (p[1] - a[1]) * aby)
            chain = [a] + pts + [b]
            out = []
            for i in range(len(chain) - 1):
                piece = [chain[i], chain[i + 1], c]
                if abs(area2(piece)) > 1e-9:
                    out.extend(split_one(piece, guard + 1))
            return out
        return [tri]

    out = []
    for t in tris:
        out.extend(split_one(t))
    # dedupe
    seen = set()
    uniq = []
    for t in out:
        key = tuple(sorted((round(p[0], 3), round(p[1], 3)) for p in t))
        if key in seen:
            continue
        seen.add(key)
        uniq.append(t)
    return uniq


class _TriNode:
    __slots__ = ("x", "y", "prev", "next", "keep")

    def __init__(self, x, y, keep=False):
        self.x = x
        self.y = y
        self.prev = None
        self.next = None
        self.keep = keep


def _same_pt(a, b, eps=1e-12):
    return (a.x - b.x) ** 2 + (a.y - b.y) ** 2 <= eps


def _node_count(start):
    n = 0
    p = start
    while True:
        n += 1
        p = p.next
        if p is start:
            return n


def triangulate(poly, holes=None, extra_points=None):
    """Ear-clip a simple polygon (with holes bridged in and constrained)."""
    holes = holes or []
    poly = list(poly)
    if len(poly) < 3:
        return []
    if holes:
        poly = _bridge_holes(poly, [list(h) for h in holes])
    extra_points = list(extra_points or [])

    def is_keep(p):
        px, py = p
        return any((px - q[0]) ** 2 + (py - q[1]) ** 2 <= 0.06 ** 2 for q in extra_points)

    def insert_on_edges(ring, pts):
        if not pts:
            return ring
        out = []
        n = len(ring)
        usable = [p for p in pts if not any(dist2(p, v) <= 0.5 ** 2 for v in ring)]
        for i in range(n):
            a = ring[i]
            b = ring[(i + 1) % n]
            out.append(a)
            abx, aby = b[0] - a[0], b[1] - a[1]
            ln2 = abx * abx + aby * aby
            if ln2 < 1e-12:
                continue
            hits = []
            for p in usable:
                if dist2(p, a) < 1e-12 or dist2(p, b) < 1e-12:
                    continue
                t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / ln2
                if t <= 1e-6 or t >= 1.0 - 1e-6:
                    continue
                q = (a[0] + t * abx, a[1] + t * aby)
                if dist2(p, q) <= 0.06 ** 2:
                    hits.append((t, q))
            hits.sort(key=lambda h: h[0])
            last_t = None
            for t, q in hits:
                if last_t is not None and abs(t - last_t) < 1e-7:
                    continue
                out.append(q)
                last_t = t
        return out

    poly = insert_on_edges(poly, extra_points)
    # clean duplicate consecutive points and exact collinear points
    cleaned = []
    for p in poly:
        if not cleaned or dist2(p, cleaned[-1]) > 1e-18:
            cleaned.append(p)
    if len(cleaned) > 1 and dist2(cleaned[0], cleaned[-1]) < 1e-18:
        cleaned.pop()
    poly = cleaned
    if len(poly) < 3:
        return []
    if area2(poly) < 0:
        poly = list(reversed(poly))
    expected_area = abs(area2(poly)) * 0.5

    nodes = [_TriNode(p[0], p[1], is_keep(p)) for p in poly]
    n = len(nodes)
    for i, nd in enumerate(nodes):
        nd.prev = nodes[i - 1]
        nd.next = nodes[(i + 1) % n]
    start = nodes[0]

    def remove(nd):
        nd.prev.next = nd.next
        nd.next.prev = nd.prev
        return nd.next

    def filter_ring(first):
        p = first
        changed = True
        while changed:
            changed = False
            if _node_count(first) <= 3:
                break
            p = first
            while True:
                nxt = p.next
                if not p.keep and _same_pt(p, nxt):
                    if p is first:
                        first = nxt
                    remove(p)
                    changed = True
                    p = nxt
                    if p is first:
                        break
                    continue
                if not p.keep:
                    a, c = p.prev, p.next
                    acx, acy = c.x - a.x, c.y - a.y
                    acl = math.hypot(acx, acy)
                    if acl > 1e-9:
                        cr = (p.x - a.x) * (c.y - p.y) - (p.y - a.y) * (c.x - p.x)
                        perp = abs(cr) / acl
                        t = ((p.x - a.x) * acx + (p.y - a.y) * acy) / (acl * acl)
                    else:
                        perp = 0.0
                        t = -1.0
                    if perp <= 0.06 and 1e-7 < t < 1.0 - 1e-7:
                        if p is first:
                            first = nxt
                        remove(p)
                        changed = True
                        p = nxt
                        if p is first:
                            break
                        continue
                p = nxt
                if p is first:
                    break
        return first

    def ear_ok(b):
        a, c = b.prev, b.next
        ax, ay, bx, by, cx, cy = a.x, a.y, b.x, b.y, c.x, c.y
        cr = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
        if cr <= 1e-8:
            return False
        max_edge = max(math.hypot(bx - ax, by - ay),
                       math.hypot(cx - bx, cy - by),
                       math.hypot(ax - cx, ay - cy))
        if max_edge > 1e-9 and cr / max_edge < 0.06:
            return False
        p = c.next
        while p is not a:
            if not (_same_pt(p, a) or _same_pt(p, b) or _same_pt(p, c)):
                if point_in_tri((p.x, p.y), (ax, ay), (bx, by), (cx, cy)):
                    return False
            p = p.next
        return True

    tris = []
    start = filter_ring(start)

    def node_area(a, b, c):
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)

    def locally_inside(a, b):
        # our cross>0 is convex; earcut area sign is opposite
        cr_prev = node_area(a.prev, a, a.next)
        if cr_prev > 0:
            return node_area(a, b, a.next) <= 1e-8 and node_area(a, a.prev, b) <= 1e-8
        return node_area(a, b, a.prev) > 1e-8 or node_area(a, a.next, b) > 1e-8

    def middle_inside(a, b):
        inside = False
        p = a
        while True:
            pn = p.next
            if ((p.y > b.y) != (pn.y > b.y)) and pn.y != p.y:
                xint = (pn.x - p.x) * (b.y - p.y) / (pn.y - p.y) + p.x
                if b.x < xint:
                    inside = not inside
            p = pn
            if p is a:
                break
        return inside

    def intersects_edge(p1, p2, p3, p4):
        hit = segment_intersection((p1.x, p1.y), (p2.x, p2.y), (p3.x, p3.y), (p4.x, p4.y))
        if hit is not None:
            return True
        if _collinear_overlap_len((p1.x, p1.y), (p2.x, p2.y), (p3.x, p3.y), (p4.x, p4.y)) > 1e-7:
            return True
        return False

    def intersects_polygon(a, b):
        p = a
        while True:
            pn = p.next
            if (p is not a and pn is not a and p is not b and pn is not b and
                    p is not a.prev and pn is not a.prev and p is not b.prev and pn is not b.prev):
                if intersects_edge(p, pn, a, b):
                    return True
            p = pn
            if p is a:
                break
        return False

    def valid_diagonal(a, b):
        if a.next is b or a.prev is b or b.next is a or b.prev is a:
            return False
        if intersects_polygon(a, b):
            return False
        if not (locally_inside(a, b) and locally_inside(b, a) and middle_inside(a, b)):
            return False
        # do not create opposite-facing sectors
        if node_area(a.prev, a, b.prev) > 1e-8 or node_area(a, b.prev, b) > 1e-8:
            return True
        if _same_pt(a, b) and node_area(a.prev, a, a.next) > 1e-8 and node_area(b.prev, b, b.next) > 1e-8:
            return True
        return False

    def split_polygon(a, b):
        a2 = _TriNode(a.x, a.y, a.keep)
        b2 = _TriNode(b.x, b.y, b.keep)
        an = a.next
        bp = b.prev
        a.next = b
        b.prev = a
        a2.next = an
        an.prev = a2
        b2.next = a2
        a2.prev = b2
        bp.next = b2
        b2.prev = bp
        return b2

    def split_earcut(first):
        a = first
        while True:
            b = a.next.next
            while b is not a.prev:
                if a is not b and valid_diagonal(a, b):
                    c = split_polygon(a, b)
                    ear_clip(a, do_filter=False)
                    ear_clip(c, do_filter=False)
                    return True
                b = b.next
            a = a.next
            if a is first:
                return False

    def ear_clip(first, do_filter=True):
        if do_filter:
            first = filter_ring(first)
        if first is None:
            return
        ear = first
        stop = first
        guard = 0
        while _node_count(first) > 3 and guard < 200000:
            guard += 1
            if ear_ok(ear):
                a, b, c = ear.prev, ear, ear.next
                tris.append([(a.x, a.y), (b.x, b.y), (c.x, c.y)])
                nxt = remove(ear)
                first = nxt
                ear = first
                stop = first
            else:
                ear = ear.next
                if ear is stop:
                    rem = _node_count(first)
                    area = 0.0
                    pp = first
                    for _ in range(rem):
                        qq = pp.next
                        area += pp.x * qq.y - qq.x * pp.y
                        pp = qq
                    if area * 0.5 <= 1e-7:
                        return
                    if split_earcut(first):
                        return
                    nodes_fan = []
                    pp = first
                    for _ in range(rem):
                        nodes_fan.append(pp)
                        pp = pp.next
                    poly_area = area * 0.5
                    nf = len(nodes_fan)
                    for root in range(nf):
                        r = nodes_fan[root]
                        fan = []
                        ok = True
                        tot = 0.0
                        for j in range(1, nf - 1):
                            p1 = nodes_fan[(root + j) % nf]
                            p2 = nodes_fan[(root + j + 1) % nf]
                            cr = node_area(r, p1, p2)
                            if cr <= 1e-8:
                                ok = False
                                break
                            fan.append([(r.x, r.y), (p1.x, p1.y), (p2.x, p2.y)])
                            tot += cr * 0.5
                        if ok and abs(tot - poly_area) <= max(1e-3, 1e-3 * poly_area):
                            tris.extend(fan)
                            return
                    fail(f"ear clipping stuck n={rem} area={poly_area:.3f}")
        if first is not None and _node_count(first) == 3:
            a, b, c = first, first.next, first.next.next
            cr = node_area(a, b, c)
            if abs(cr) > 1e-8:
                if cr < 0:
                    tris.append([(a.x, a.y), (c.x, c.y), (b.x, b.y)])
                else:
                    tris.append([(a.x, a.y), (b.x, b.y), (c.x, c.y)])

    ear_clip(start)
    if not tris and len(poly) >= 3 and expected_area > 1e-9:
        fail("triangulation produced no triangles")
    return tris


# ---------------------------------------------------------------------------
# NavMesh construction
# ---------------------------------------------------------------------------

class NavFloor:
    def __init__(self, floor: FloorData):
        self.floor = floor
        self.verts = []
        self.vindex = {}
        self.tris = []       # {v:[i,i,i], neighbor:[...], kind:[...], ref:[...], face:int}
        self.face_tris = {}
        self.tri_keys = set()

    def vid(self, p):
        key = (round(p[0] / 0.05) * 0.05, round(p[1] / 0.05) * 0.05)
        if key not in self.vindex:
            self.vindex[key] = len(self.verts)
            self.verts.append((p[0], p[1]))
        return self.vindex[key]

    def add_tri(self, tri, face_id):
        if abs(area2(tri)) < 1e-7:
            return -1
        ids = [self.vid(p) for p in tri]
        if len(set(ids)) != 3:
            return -1
        key = tuple(sorted(ids))
        if key in self.tri_keys:
            return -1
        self.tri_keys.add(key)
        t = {"v": ids, "neighbor": [-1, -1, -1],
             "kind": [EDGE_OPEN, EDGE_OPEN, EDGE_OPEN],
             "ref": [-1, -1, -1], "face": face_id}
        idx = len(self.tris)
        self.tris.append(t)
        self.face_tris.setdefault(face_id, []).append(idx)
        return idx


def _passage_overlap_len(a, b, p0, p1):
    """Length of the overlap of segment ab with passage p0-p1 on the same line."""
    dx, dy = p1[0] - p0[0], p1[1] - p0[1]
    ln = math.hypot(dx, dy)
    if ln < 1e-9:
        return 0.0
    ux, uy = dx / ln, dy / ln
    # ab must be collinear with the passage line
    if abs((a[0] - p0[0]) * uy - (a[1] - p0[1]) * ux) > 0.15:
        return 0.0
    if abs((b[0] - p0[0]) * uy - (b[1] - p0[1]) * ux) > 0.15:
        return 0.0
    ta = ((a[0] - p0[0]) * ux + (a[1] - p0[1]) * uy) / ln
    tb = ((b[0] - p0[0]) * ux + (b[1] - p0[1]) * uy) / ln
    lo, hi = max(0.0, min(ta, tb)), min(1.0, max(ta, tb))
    return max(0.0, hi - lo) * ln


def _offset_strip(points, radius=0.25):
    """Build a thin simple polygon enclosing an open polyline."""
    pts = []
    for p in points:
        if not pts or dist2(p, pts[-1]) > 1e-12:
            pts.append(p)
    if len(pts) < 2:
        return []
    seg_n = []
    for i in range(len(pts) - 1):
        dx = pts[i + 1][0] - pts[i][0]
        dy = pts[i + 1][1] - pts[i][1]
        ln = math.hypot(dx, dy)
        if ln < 1e-9:
            continue
        seg_n.append((-dy / ln, dx / ln))
    if not seg_n:
        return []
    left = []
    right = []
    for i, p in enumerate(pts):
        if i == 0:
            nx, ny = seg_n[0]
        elif i == len(pts) - 1:
            nx, ny = seg_n[-1]
        else:
            n1 = seg_n[min(i - 1, len(seg_n) - 1)]
            n2 = seg_n[min(i, len(seg_n) - 1)]
            bx, by = n1[0] + n2[0], n1[1] + n2[1]
            bl = math.hypot(bx, by)
            if bl < 1e-6:
                nx, ny = n2
            else:
                ux, uy = bx / bl, by / bl
                dot = ux * n2[0] + uy * n2[1]
                scale = min(2.0, 1.0 / max(0.35, abs(dot)))
                nx, ny = ux * scale, uy * scale
        left.append((p[0] + nx * radius, p[1] + ny * radius))
        right.append((p[0] - nx * radius, p[1] - ny * radius))
    poly = left + list(reversed(right))
    return poly if abs(area2(poly)) > 1e-7 else []


def face_nav_rings(face, dcel):
    """Return (outer_boundary, interior_slit_holes) for a walkable DCEL face.

    DCEL faces keep dangling wall/railing chains as zero-width boundary slits.
    Ear clipping cannot represent those slits directly, so the slits are pulled
    out of the outer boundary and thickened into thin constraint holes.  When a
    bridge edge connects an outer boundary to an inner loop, removing it yields
    two loops: the largest is the outer boundary and the rest become holes.
    """
    fid = face["id"]
    same_edges = set()
    solid_same = set()
    for hid in face["hedges"]:
        he = dcel.half[hid]
        eid = he["edge"]
        e = dcel.edges[eid]
        a, b = e["a"], e["b"]
        key = (a, b) if a < b else (b, a)
        if dcel.half[2 * eid]["face"] == fid and dcel.half[2 * eid + 1]["face"] == fid:
            same_edges.add(key)
            if e["kind"] in ("wall", "railing", "shutter"):
                solid_same.add(key)

    kept = []
    for hid in face["hedges"]:
        he = dcel.half[hid]
        e = dcel.edges[he["edge"]]
        a, b = e["a"], e["b"]
        key = (a, b) if a < b else (b, a)
        if key in same_edges:
            continue
        kept.append((he["origin"], he["dest"]))
    outgoing = {}
    for idx, (o, t) in enumerate(kept):
        outgoing.setdefault(o, []).append((idx, t))
    used_edges = set()
    loops = []
    for eidx, (start_v, next_v) in enumerate(kept):
        if eidx in used_edges:
            continue
        used_edges.add(eidx)
        pts = [dcel.vertices[start_v], dcel.vertices[next_v]]
        cur_v = next_v
        guard = 0
        closed = False
        while guard < len(kept) + 2:
            guard += 1
            if cur_v == start_v:
                closed = True
                break
            nxt = None
            for j, t in outgoing.get(cur_v, ()):
                if j not in used_edges:
                    used_edges.add(j)
                    nxt = (j, t)
                    break
            if nxt is None:
                break
            cur_v = nxt[1]
            pts.append(dcel.vertices[cur_v])
        if closed and len(pts) >= 3:
            loops.append(pts[:-1])
    if not loops:
        fail("face has no boundary loop")
    outer = max(loops, key=lambda l: abs(area2(l)))
    holes = [l for l in loops if l is not outer]
    hole_rings = list(face.get("holes", [])) + holes

    def near_ring(p, ring, tol=0.10):
        for i, q in enumerate(ring):
            r = ring[(i + 1) % len(ring)]
            _, d = _closest_on_segment(p, q, r)
            if d <= tol:
                return True
        return False

    # Collect every solid edge that runs through the interior of this face
    # (including dangling railings that DCEL traced as zero-area side faces).
    interior_solids = set(solid_same)
    for eid, e in enumerate(dcel.edges):
        if e["kind"] not in ("wall", "railing", "shutter"):
            continue
        pa = dcel.vertices[e["a"]]
        pb = dcel.vertices[e["b"]]
        m = ((pa[0] + pb[0]) / 2.0, (pa[1] + pb[1]) / 2.0)
        if near_ring(m, outer, 0.12):
            continue
        if not point_in_poly(m, outer):
            continue
        if any(point_in_poly(m, h) or near_ring(m, h, 0.08) for h in hole_rings):
            continue
        a, b = e["a"], e["b"]
        interior_solids.add((a, b) if a < b else (b, a))
    solid_same = interior_solids
    if not solid_same:
        return outer, holes
    adj = {}
    for a, b in solid_same:
        adj.setdefault(a, []).append(b)
        adj.setdefault(b, []).append(a)
    used = set()

    def walk(start):
        path = [start]
        cur = start
        while True:
            opts = []
            for nb in adj.get(cur, ()):
                key = (cur, nb) if cur < nb else (nb, cur)
                if key not in used:
                    opts.append(nb)
            if not opts:
                break
            nxt = opts[0]
            key = (cur, nxt) if cur < nxt else (nxt, cur)
            used.add(key)
            path.append(nxt)
            cur = nxt
            if len(adj.get(cur, ())) != 2:
                break
        return path

    starts = [v for v in adj if len(adj[v]) != 2]
    starts += [v for v in adj if len(adj[v]) == 2]

    def on_outer(p):
        for i, q in enumerate(outer):
            if dist2(p, q) < 0.01:
                return True
            r = outer[(i + 1) % len(outer)]
            _, d = _closest_on_segment(p, q, r)
            if d <= 0.08:
                return True
        return False

    def strictly_inside(p):
        if not point_in_poly(p, outer):
            return False
        for ring in [outer] + hole_rings:
            for i, q in enumerate(ring):
                r = ring[(i + 1) % len(ring)]
                _, d = _closest_on_segment(p, q, r)
                if d <= 0.15:
                    return False
        for h in hole_rings:
            if point_in_poly(p, h):
                return False
        return True

    def trim_polyline(pts, d0, d1):
        out = list(pts)
        rem = d0
        while rem > 0 and len(out) >= 2:
            ax, ay = out[0]
            bx, by = out[1]
            ln = math.hypot(bx - ax, by - ay)
            if ln > rem:
                out[0] = (ax + (bx - ax) * rem / ln, ay + (by - ay) * rem / ln)
                rem = 0.0
                break
            rem -= ln
            out.pop(0)
        rem = d1
        while rem > 0 and len(out) >= 2:
            ax, ay = out[-1]
            bx, by = out[-2]
            ln = math.hypot(bx - ax, by - ay)
            if ln > rem:
                out[-1] = (ax + (bx - ax) * rem / ln, ay + (by - ay) * rem / ln)
                rem = 0.0
                break
            rem -= ln
            out.pop()
        return out

    for v in starts:
        while True:
            key_left = False
            for nb in adj.get(v, ()):
                key = (v, nb) if v < nb else (nb, v)
                if key not in used:
                    key_left = True
                    break
            if not key_left:
                break
            path = walk(v)
            if len(path) >= 2:
                pts = [dcel.vertices[i] for i in path]
                attached0 = on_outer(pts[0])
                attached1 = on_outer(pts[-1])
                strip = None
                attempts = [(0.0, 0.0)]
                for d in (0.25, 0.75, 1.5, 3.0, 5.0):
                    attempts.append((d if attached0 else 0.0,
                                     d if attached1 else 0.0))
                for d in (0.5, 1.0, 2.0, 4.0, 8.0):
                    attempts.append((d, d))
                for d0, d1 in attempts:
                    tpts = trim_polyline(pts, d0, d1)
                    cand = _offset_strip(tpts)
                    if len(cand) >= 4 and all(strictly_inside(p) for p in cand):
                        strip = cand
                        break
                if strip:
                    holes.append(strip)
    return outer, holes

def _clean_triangle_overlaps(tris):
    """Drop tiny overlapping sliver triangles until no edge has >2 users."""
    def key(p):
        return (round(p[0], 3), round(p[1], 3))

    tris = list(tris)
    for _ in range(64):
        edge_users = {}
        for ti, t in enumerate(tris):
            for k in range(3):
                a = key(t[k])
                b = key(t[(k + 1) % 3])
                ek = (a, b) if a <= b else (b, a)
                edge_users.setdefault(ek, []).append(ti)
        bad = [(ek, us) for ek, us in edge_users.items() if len(us) > 2]
        if not bad:
            return tris
        remove = set()
        for ek, us in bad:
            us = [ti for ti in us if ti not in remove]
            if len(us) <= 2:
                continue
            victim = min(us, key=lambda ti: abs(area2(tris[ti])))
            remove.add(victim)
        if not remove:
            return tris
        tris = [t for ti, t in enumerate(tris) if ti not in remove]
    return tris


def _drop_tiny_leaf_triangles(tris):
    tris = list(tris)
    for _ in range(64):
        ec = {}
        for ti, t in enumerate(tris):
            for k in range(3):
                a = (round(t[k][0], 3), round(t[k][1], 3))
                b = (round(t[(k + 1) % 3][0], 3), round(t[(k + 1) % 3][1], 3))
                ek = (a, b) if a <= b else (b, a)
                ec[ek] = ec.get(ek, 0) + 1
        changed = False
        for ti, t in enumerate(tris):
            if abs(area2(t)) * 0.5 >= 0.5:
                continue
            shared = 0
            for k in range(3):
                a = (round(t[k][0], 3), round(t[k][1], 3))
                b = (round(t[(k + 1) % 3][0], 3), round(t[(k + 1) % 3][1], 3))
                ek = (a, b) if a <= b else (b, a)
                if ec[ek] >= 2:
                    shared += 1
            if shared <= 1:
                tris.pop(ti)
                changed = True
                break
        if not changed:
            break
    return tris


def _keep_largest_component(tris):
    if len(tris) <= 1:
        return tris
    def key(p):
        return (round(p[0], 3), round(p[1], 3))

    edge_tris = {}
    for ti, t in enumerate(tris):
        for k in range(3):
            a = key(t[k])
            b = key(t[(k + 1) % 3])
            ek = (a, b) if a <= b else (b, a)
            edge_tris.setdefault(ek, []).append(ti)
    adj = [[] for _ in tris]
    for us in edge_tris.values():
        if len(us) == 2:
            a, b = us
            adj[a].append(b)
            adj[b].append(a)
    seen = set()
    comps = []
    for start in range(len(tris)):
        if start in seen:
            continue
        st = [start]
        seen.add(start)
        comp = []
        while st:
            i = st.pop()
            comp.append(i)
            for j in adj[i]:
                if j not in seen:
                    seen.add(j)
                    st.append(j)
        comps.append(comp)
    if len(comps) <= 1:
        return tris
    keep = max(comps, key=len)
    keep_set = set(keep)
    return [t for ti, t in enumerate(tris) if ti in keep_set]


def build_navmesh(floor: FloorData, dcel: DCEL, walkable_faces, door_faces, open_pairs):
    nav = NavFloor(floor)
    protected = []
    for d in floor.doors:
        protected.extend((d["p0"], d["p1"]))
    for fa, fb, p0, p1 in open_pairs:
        protected.extend((p0, p1))
    for f in walkable_faces:
        outer, slit_holes = face_nav_rings(f, dcel)
        holes = list(f.get("holes", [])) + slit_holes
        try:
            tris = triangulate(outer, holes, protected)
        except MapError as exc:
            fail(f"{floor.name}: face {f['id']}: {exc}")
        tris = _clean_triangle_overlaps(tris)
        tris = _keep_largest_component(tris)
        tris = _drop_tiny_leaf_triangles(tris)
        for t in tris:
            nav.add_tri(t, f["id"])
    ekey = lambda a, b: (a, b) if a < b else (b, a)
    edge_map = {}
    for ti, t in enumerate(nav.tris):
        for k in range(3):
            a, b = t["v"][k], t["v"][(k + 1) % 3]
            edge_map.setdefault(ekey(a, b), []).append((ti, k))
    # exact DCEL edge lookup + overlapped wall/opening lookup
    dcel_edge = {}
    solid_segments = []
    railing_segments = []
    door_segments = []
    open_segments = []
    for e in dcel.edges:
        pa, pb = dcel.vertices[e["a"]], dcel.vertices[e["b"]]
        ka = (round(pa[0], 3), round(pa[1], 3))
        kb = (round(pb[0], 3), round(pb[1], 3))
        dcel_edge[ekey(ka, kb)] = e
        if e["kind"] in ("wall", "railing", "shutter"):
            solid_segments.append((pa, pb))
        if e["kind"] == "railing":
            railing_segments.append((pa, pb))
        elif e["kind"] == "door":
            door_segments.append((pa, pb, e["ref"]))
        elif e["kind"] == "open":
            open_segments.append((pa, pb))

    def segment_kind(a, b):
        m = ((a[0] + b[0]) / 2.0, (a[1] + b[1]) / 2.0)
        def midpoint_distance(c, d):
            q, dist = _closest_on_segment(m, c, d)
            return dist
        for c, d in solid_segments:
            if midpoint_distance(c, d) <= 0.10:
                return ("solid", -1)
        for c, d, ref in door_segments:
            if midpoint_distance(c, d) <= 0.08:
                return ("door", ref)
        for c, d in open_segments:
            if midpoint_distance(c, d) <= 0.08:
                return ("open", -1)
        return (None, -1)

    for (a, b), uses in edge_map.items():
        pa, pb = nav.verts[a], nav.verts[b]
        de = dcel_edge.get(ekey((round(pa[0], 3), round(pa[1], 3)),
                                (round(pb[0], 3), round(pb[1], 3))))
        kind = de["kind"] if de else None
        ref = de["ref"] if de else -1
        if kind is None:
            kind, ref = segment_kind(pa, pb)
        if len(uses) == 1:
            continue
        if len(uses) > 2:
            info = [(ti, nav.tris[ti]["face"], [nav.verts[x] for x in nav.tris[ti]["v"]]) for ti, k in uses]
            fail(f"{floor.name}: non-manifold nav edge shared by {len(uses)} triangles at {pa}-{pb}: {info}")
        (t0, k0), (t1, k1) = uses
        if nav.tris[t0]["face"] == nav.tris[t1]["face"]:
            # An interior diagonal of one face is never a wall separating
            # faces, even when the face is a very thin sliver next to a wall.
            nav.tris[t0]["neighbor"][k0] = t1
            nav.tris[t1]["neighbor"][k1] = t0
            nav.tris[t0]["kind"][k0] = EDGE_OPEN
            nav.tris[t1]["kind"][k1] = EDGE_OPEN
            continue
        if kind in ("wall", "railing", "shutter", "solid"):
            nav.tris[t0]["neighbor"][k0] = -1
            nav.tris[t1]["neighbor"][k1] = -1
            continue
        # interior edges (and exact door/open edges if they survive) link open;
        # doors/openings are linked explicitly below by face proximity.
        nav.tris[t0]["neighbor"][k0] = t1
        nav.tris[t1]["neighbor"][k1] = t0
        nav.tris[t0]["kind"][k0] = EDGE_OPEN
        nav.tris[t1]["kind"][k1] = EDGE_OPEN

    def nearest_tri_on_face(face_id, p):
        best = None
        for ti in nav.face_tris.get(face_id, []):
            t = nav.tris[ti]
            a, b, c = (nav.verts[j] for j in t["v"])
            d = 0.0 if point_in_tri(p, a, b, c) else min(
                _point_seg_dist2(p, a, b), _point_seg_dist2(p, b, c), _point_seg_dist2(p, c, a))
            if best is None or d < best[0]:
                best = (d, ti)
        return best[1] if best else None

    def pick_solid_edge(ti, p0, p1):
        t = nav.tris[ti]
        best = None
        for k in range(3):
            if t["neighbor"][k] != -1:
                continue
            a = nav.verts[t["v"][k]]
            b = nav.verts[t["v"][(k + 1) % 3]]
            m = ((a[0] + b[0]) / 2.0, (a[1] + b[1]) / 2.0)
            d = _point_seg_dist2(m, p0, p1)
            if best is None or d < best[0]:
                best = (d, k)
        return best

    def link_faces(fa, fb, p0, p1, kind_value, ref_value):
        best = None
        for ti in nav.face_tris.get(fa, []):
            t = nav.tris[ti]
            for k in range(3):
                a = nav.verts[t["v"][k]]
                b = nav.verts[t["v"][(k + 1) % 3]]
                if _passage_overlap_len(a, b, p0, p1) < 0.5:
                    continue
                if math.hypot(b[0] - a[0], b[1] - a[1]) > math.hypot(p1[0] - p0[0], p1[1] - p0[1]) + 1.0:
                    continue
                m = ((a[0] + b[0]) / 2.0, (a[1] + b[1]) / 2.0)
                d = _point_seg_dist2(m, p0, p1)
                if best is not None and d >= best[0]:
                    continue
                for tj in nav.face_tris.get(fb, []):
                    u = nav.tris[tj]
                    for kk in range(3):
                        c = nav.verts[u["v"][kk]]
                        e = nav.verts[u["v"][(kk + 1) % 3]]
                        if {tuple(round(x, 6) for x in a), tuple(round(x, 6) for x in b)} == \
                           {tuple(round(x, 6) for x in c), tuple(round(x, 6) for x in e)}:
                            if best is None or d < best[0]:
                                best = (d, ti, k, tj, kk)
                            break
                    if best is not None and best[1] == ti and best[2] == k:
                        break
        if best is None:
            fail(f"{floor.name}: passage {p0}-{p1} has no shared NavMesh edge")
        _, ta, ka, tb, kb = best
        nav.tris[ta]["neighbor"][ka] = tb
        nav.tris[ta]["kind"][ka] = kind_value
        nav.tris[ta]["ref"][ka] = ref_value
        nav.tris[tb]["neighbor"][kb] = ta
        nav.tris[tb]["kind"][kb] = kind_value
        nav.tris[tb]["ref"][kb] = ref_value
        return True

    for d in floor.doors:
        fs = sorted(door_faces[d["id"]])
        if len(fs) != 2:
            continue
        link_faces(fs[0], fs[1], d["p0"], d["p1"], EDGE_DOOR, d["id"])
    for fa, fb, p0, p1 in open_pairs:
        link_faces(fa, fb, p0, p1, EDGE_OPEN, -1)
    # Each walkable face must be internally connected by genuine shared
    # triangle edges; never join islands across solid boundaries.
    for fid, tids in nav.face_tris.items():
        tset = set(tids)
        seen = set()
        stack = [tids[0]] if tids else []
        if stack:
            seen.add(tids[0])
        while stack:
            i = stack.pop()
            t = nav.tris[i]
            for k in range(3):
                nb = t["neighbor"][k]
                if nb in tset and nb not in seen:
                    seen.add(nb)
                    stack.append(nb)
        if len(seen) != len(tids):
            fail(f"{floor.name}: face {fid} has disconnected NavMesh islands")
    return nav


# ---------------------------------------------------------------------------
# Floor compilation
# ---------------------------------------------------------------------------

def _closest_on_segment(p, a, b):
    abx, aby = b[0] - a[0], b[1] - a[1]
    ln = abx * abx + aby * aby
    if ln < 1e-12:
        return a, math.hypot(p[0] - a[0], p[1] - a[1])
    t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / ln
    t = max(0.0, min(1.0, t))
    q = (a[0] + t * abx, a[1] + t * aby)
    return q, math.hypot(p[0] - q[0], p[1] - q[1])


def weld_floor_geometry(floor: FloorData, outline_tol=5.0, wall_tol=3.0):
    """Project near-miss wall endpoints onto outline / other walls.

    Several passes are needed: moving one wall can expose a T-junction with a
    wall that was previously coincident with the old position.
    """
    outline_segs = []
    for loop in floor.outline + floor.outline_holes:
        for i in range(len(loop)):
            outline_segs.append((loop[i], loop[(i + 1) % len(loop)]))
    # Tolerances are authored in source-pixel units; convert to world units
    # so changing a floor's calibration does not change what counts as a
    # near-miss seam.
    tol_scale = floor.scale if floor.px_space else 1.0
    outline_world_tol = outline_tol / tol_scale
    wall_world_tol = wall_tol / tol_scale

    def project_endpoint(p, own, wall_segs, tol=3.0):
        best = None
        for a, b in outline_segs:
            q, d = _closest_on_segment(p, a, b)
            if d <= outline_world_tol and (best is None or d < best[0]):
                best = (d, q)
        if best is None:
            for a, b in wall_segs:
                if own is not None and {a, b} == {own[0], own[1]}:
                    continue
                q, d = _closest_on_segment(p, a, b)
                if d <= wall_world_tol and (best is None or d < best[0]):
                    best = (d, q)
        return best[1] if best and best[0] > 1e-9 else p

    for _ in range(4):
        wall_segs = [((w[0], w[1]), (w[2], w[3])) for w in floor.walls]
        changed = False
        for w in floor.walls:
            a = (w[0], w[1]); b = (w[2], w[3])
            if dist2(a, b) < 1e-9:
                continue
            na = project_endpoint(a, (a, b), wall_segs, wall_world_tol)
            nb = project_endpoint(b, (a, b), wall_segs, wall_world_tol)
            if dist2(na, nb) < 1e-9:
                continue
            if dist2(na, a) > 1e-16 or dist2(nb, b) > 1e-16:
                changed = True
            w[0], w[1], w[2], w[3] = na[0], na[1], nb[0], nb[1]
        if not changed:
            break
    # doors / openings: snap endpoints to the nearest wall or outline segment
    # (choose the closest segment overall so a nearby outline corner cannot
    # pull an interior doorway off its host wall)
    wall_segs = [((w[0], w[1]), (w[2], w[3])) for w in floor.walls]
    cutter_segs = outline_segs + wall_segs

    def project_cutter(p):
        best = None
        for a, b in cutter_segs:
            q, d = _closest_on_segment(p, a, b)
            if d <= wall_world_tol and (best is None or d < best[0]):
                best = (d, q)
        return best[1] if best and best[0] > 1e-9 else p

    for d in floor.doors:
        pa = project_cutter(d["p0"])
        pb = project_cutter(d["p1"])
        if dist2(pa, pb) > 1e-9:
            d["p0"], d["p1"] = pa, pb
            dx, dy = pb[0] - pa[0], pb[1] - pa[1]
            ln = math.hypot(dx, dy) or 1.0
            d["nx"], d["ny"] = -dy / ln, dx / ln
    for i, o in enumerate(floor.openings):
        a = (o[0], o[1]); b = (o[2], o[3])
        na = project_cutter(a)
        nb = project_cutter(b)
        if dist2(na, nb) > 1e-9:
            floor.openings[i] = [na[0], na[1], nb[0], nb[1]]


def _project_on_line(p, a, b):
    abx, aby = b[0] - a[0], b[1] - a[1]
    ln2 = abx * abx + aby * aby
    if ln2 < 1e-12:
        return p, 0.0
    t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / ln2
    q = (a[0] + t * abx, a[1] + t * aby)
    return q, math.hypot(p[0] - q[0], p[1] - q[1])


def align_cutters_to_walls(floor: FloorData):
    """Make every door/opening/shutter exactly collinear with its host wall."""
    walls = []
    for loop in floor.outline + floor.outline_holes:
        for i in range(len(loop)):
            walls.append((loop[i], loop[(i + 1) % len(loop)]))
    for w in floor.walls:
        walls.append(((w[0], w[1]), (w[2], w[3])))

    def align(pa, pb):
        best = None
        for a, b in walls:
            qa, da = _project_on_line(pa, a, b)
            qb, db = _project_on_line(pb, a, b)
            if da > 1.6 or db > 1.6:
                continue
            abx, aby = b[0] - a[0], b[1] - a[1]
            ln = math.hypot(abx, aby) or 1.0
            cdx, cdy = pb[0] - pa[0], pb[1] - pa[1]
            cln = math.hypot(cdx, cdy) or 1.0
            if abs((abx / ln) * (cdy / cln) - (aby / ln) * (cdx / cln)) > 0.2:
                continue
            score = da + db
            if best is None or score < best[0]:
                best = (score, qa, qb)
        return (best[1], best[2]) if best else (pa, pb)

    for d in floor.doors:
        pa, pb = align(d["p0"], d["p1"])
        d["p0"], d["p1"] = pa, pb
        dx, dy = pb[0] - pa[0], pb[1] - pa[1]
        ln = math.hypot(dx, dy) or 1.0
        d["nx"], d["ny"] = -dy / ln, dx / ln
    for i, o in enumerate(floor.openings):
        pa, pb = align((o[0], o[1]), (o[2], o[3]))
        floor.openings[i] = [pa[0], pa[1], pb[0], pb[1]]
    # Shutters: snap each endpoint to the nearest wall crossing so the
    # barrier terminates exactly on the jamb (no crossing / sliver).
    for sh in floor.shutters:
        a = sh["p0"]; b = sh["p1"]
        for which in (0, 1):
            p = a if which == 0 else b
            best = None
            for wa, wb in walls:
                q = segment_intersection(a, b, wa, wb)
                if q is None:
                    continue
                d = math.hypot(q[0] - p[0], q[1] - p[1])
                if d <= 6.0 and (best is None or d < best[0]):
                    best = (d, q)
            if best is not None:
                if which == 0:
                    sh["p0"] = best[1]
                else:
                    sh["p1"] = best[1]


def compile_floor(floor: FloorData):
    source_hygiene = assert_source_geometry_hygiene(floor)
    weld_floor_geometry(floor)
    align_cutters_to_walls(floor)
    base = collect_base_segments(floor)
    segs = split_segments(cut_segments(base))
    dcel = DCEL(segs)
    compiled_hygiene = assert_compiled_geometry_hygiene(floor, dcel)
    floor.hygiene_report = {
        "source": source_hygiene,
        "compiled": compiled_hygiene,
    }
    # Positive-area DCEL faces are bounded regions.  A positive face nested
    # inside a larger positive face is an enclosed void (hole), not a room.
    pos = []
    for f in dcel.faces:
        if f["area"] > 1e-7:
            p = polygon_interior_point(f["polygon"])
            inside = any(point_in_poly(p, loop) for loop in floor.outline)
            if not inside:
                continue
            f["walkable"] = False
            f["holes"] = []
            f["parent"] = None
            f["declared_hole"] = any(point_in_poly(p, h) for h in floor.outline_holes)
            pos.append(f)
    for f in pos:
        p = polygon_interior_point(f["polygon"])
        for g in pos:
            if g is f or g["area"] <= f["area"] + 1e-6:
                continue
            if point_in_poly(p, g["polygon"]):
                if f["parent"] is None or g["area"] < f["parent"]["area"]:
                    f["parent"] = g
    walkable = [f for f in pos if f["parent"] is None and not f.get("declared_hole") and f["area"] >= 20.0]
    if not walkable:
        fail(f"{floor.name}: no walkable faces")
    for f in pos:
        if f["parent"] is not None:
            hole = list(f["polygon"])
            # ensure hole winding is opposite to its host
            if (area2(hole) > 0) == (area2(f["parent"]["polygon"]) > 0):
                hole.reverse()
            f["parent"]["holes"].append(hole)
    for f in walkable:
        f["walkable"] = True
    # assign seed names
    for f in walkable:
        f["name"] = None
        cand = None
        for s in floor.seeds:
            if point_in_poly((s["x"], s["y"]), f["polygon"]):
                if cand is None or dist2((s["x"], s["y"]), polygon_interior_point(f["polygon"])) < cand[0]:
                    cand = (dist2((s["x"], s["y"]), polygon_interior_point(f["polygon"])), s["name"])
        if cand:
            f["name"] = cand[1]
    # labels
    label_faces = []
    for lab in floor.labels:
        hit = None
        for f in walkable:
            if point_in_poly((lab["x"], lab["y"]), f["polygon"]):
                if not any(point_in_poly((lab["x"], lab["y"]), h) for h in f.get("holes", [])):
                    hit = f
                    break
        if hit is None:
            fail(f"{floor.name}: label {lab['text']!r} is not inside a walkable face")
        label_faces.append({**lab, "face": hit["id"]})
        if not hit.get("name"):
            hit["name"] = lab["text"]
    # give unnamed faces a stable name
    for i, f in enumerate(walkable):
        if not f.get("name"):
            f["name"] = f"{floor.name} Area {i+1}"
    # doors
    door_edges = {}
    for e in dcel.edges:
        if e["kind"] == "door":
            door_edges.setdefault(e["ref"], []).append(e)
    door_faces = {}
    for d in floor.doors:
        fs = set()
        for e in door_edges.get(d["id"], []):
            for hid in (2 * dcel.edges.index(e), 2 * dcel.edges.index(e) + 1):
                fid = dcel.half[hid]["face"]
                for f in walkable:
                    if f["id"] == fid:
                        fs.add(fid)
        door_faces[d["id"]] = fs
    unlinked = [i for i, fs in door_faces.items() if len(fs) != 2]
    if unlinked:
        fail(f"{floor.name}: doors not linked to exactly two walkable faces: {unlinked}")
    # door names from face names
    for d in floor.doors:
        fs = sorted(door_faces[d["id"]])
        names = []
        for fid in fs:
            f = next(x for x in walkable if x["id"] == fid)
            names.append(d.get("room_a") if d.get("room_a") and len(names) == 0 else
                         (d.get("room_b") if d.get("room_b") and len(names) == 1 else f.get("name")))
        if not d["name"]:
            a, b = names
            if a == b:
                fail(f"{floor.name}: door {d['id']} separates two faces with the same name {a!r}")
            d["name"] = f"{a} <-> {b}"
    # openings must connect two distinct walkable faces
    open_edges = [e for e in dcel.edges if e["kind"] == "open"]
    open_links = 0
    open_pairs = []
    for e in open_edges:
        eidx = dcel.edges.index(e)
        fs = []
        for hid in (2 * eidx, 2 * eidx + 1):
            fid = dcel.half[hid]["face"]
            if any(f["id"] == fid for f in walkable):
                fs.append(fid)
        if len(fs) != 2 or fs[0] == fs[1]:
            ea = dcel.vertices[e['a']]; eb = dcel.vertices[e['b']]
            if math.hypot(ea[0] - eb[0], ea[1] - eb[1]) < 6.0:
                # redundant jamb sliver at an opening endpoint
                continue
            fail(f"{floor.name}: opening at {ea}..{eb} "
                 f"does not connect two distinct walkable faces (faces {fs})")
        open_links += 1
        open_pairs.append((fs[0], fs[1], dcel.vertices[e['a']], dcel.vertices[e['b']]))
    # shutter edges must separate two walkable faces (barrier remains solid)
    shut_edges = [e for e in dcel.edges if e["kind"] == "shutter"]
    for e in shut_edges:
        eidx = dcel.edges.index(e)
        fs = []
        for hid in (2 * eidx, 2 * eidx + 1):
            fid = dcel.half[hid]["face"]
            if any(f["id"] == fid for f in walkable):
                fs.append(fid)
        if len(fs) != 2:
            fail(f"{floor.name}: shutter at {dcel.vertices[e['a']]}..{dcel.vertices[e['b']]} "
                 f"does not separate two walkable faces (faces {fs})")
    # Keep only face-graph components that contain a gameplay anchor
    # (label, door, opening, shutter, stair or portal).  Unlabeled structural
    # strips are not walkable NavMesh and are excluded from the graph.
    by_id = {f["id"]: f for f in walkable}
    adj = {f["id"]: set() for f in walkable}
    anchors = set()
    for lab in label_faces:
        anchors.add(lab["face"])
    for fs in door_faces.values():
        if len(fs) == 2:
            a, b = list(fs)
            adj[a].add(b); adj[b].add(a)
            anchors.add(a); anchors.add(b)
    for fa, fb, p0, p1 in open_pairs:
        adj[fa].add(fb); adj[fb].add(fa)
        anchors.add(fa); anchors.add(fb)
    for e in dcel.edges:
        if e["kind"] != "shutter":
            continue
        eidx = dcel.edges.index(e)
        fs = [dcel.half[2 * eidx]["face"], dcel.half[2 * eidx + 1]["face"]]
        fs = [x for x in fs if x in by_id]
        if len(fs) == 2:
            adj[fs[0]].add(fs[1]); adj[fs[1]].add(fs[0])
            anchors.update(fs)
    def face_at(p):
        for f in walkable:
            if point_in_poly(p, f["polygon"]) and not any(point_in_poly(p, h) for h in f.get("holes", [])):
                return f["id"]
        return None
    for st in floor.stairs:
        entry, exitp, ex, edir = stair_entry_exit(floor, st)
        mid = ((entry[0] + exitp[0]) / 2.0, (entry[1] + exitp[1]) / 2.0)
        for p in (entry, exitp, mid, ex):
            fid = face_at(p)
            if fid is not None:
                anchors.add(fid)
    for p in floor.portals:
        c, ex, edir = portal_point(floor, p)
        fid = face_at(c)
        if fid is not None:
            anchors.add(fid)
    keep = set()
    stack = list(anchors)
    keep.update(anchors)
    while stack:
        fid = stack.pop()
        for nb in adj.get(fid, ()):
            if nb not in keep:
                keep.add(nb)
                stack.append(nb)
    dropped = [f for f in walkable if f["id"] not in keep]
    if dropped:
        print(f"compile_map: {floor.name}: excluding {len(dropped)} unanchored structural "
              f"face(s) from NavMesh", file=sys.stderr)
    walkable = [f for f in walkable if f["id"] in keep]
    if not walkable:
        fail(f"{floor.name}: no anchored walkable faces")
    nav = build_navmesh(floor, dcel, walkable, door_faces, open_pairs)
    if not nav.tris:
        fail(f"{floor.name}: empty NavMesh")
    # every editable door must be a real EDGE_DOOR link between two triangles
    for d in floor.doors:
        link_count = 0
        for t in nav.tris:
            for k in range(3):
                if t["kind"][k] == EDGE_DOOR and t["ref"][k] == d["id"] and t["neighbor"][k] >= 0:
                    link_count += 1
        if link_count != 2:
            fail(f"{floor.name}: door {d['name']!r} has {link_count} NavMesh EDGE_DOOR links (expected 2)")
    return {
        "floor": floor,
        "dcel": dcel,
        "walkable": walkable,
        "labels": label_faces,
        "door_faces": door_faces,
        "unlinked_doors": unlinked,
        "open_links": open_links,
        "nav": nav,
        "segments": len(segs),
        "edges": len(dcel.edges),
    }


# ---------------------------------------------------------------------------
# Cross-floor portals
# ---------------------------------------------------------------------------

def stair_entry_exit(floor: FloorData, st: dict):
    shape = str(st.get("shape", "straight"))
    if shape == "curved":
        cx = float(st["cx"]); cy = float(st["cy"])
        a0 = math.radians(float(st["angle_start"]))
        a1 = math.radians(float(st["angle_end"]))
        r_in = float(st["r_inner"]); r_out = float(st["r_outer"])
        rm = (r_in + r_out) / 2.0
        entry = (cx + rm * math.cos(a0), cy + rm * math.sin(a0))
        exitp = (cx + rm * math.cos(a1), cy + rm * math.sin(a1))
    else:
        q = st["quad"]
        p0 = floor.to_world(q[0]); p1 = floor.to_world(q[1])
        p2 = floor.to_world(q[2]); p3 = floor.to_world(q[3])
        entry = ((p0[0] + p1[0]) / 2.0, (p0[1] + p1[1]) / 2.0)
        exitp = ((p2[0] + p3[0]) / 2.0, (p2[1] + p3[1]) / 2.0)
    out = st.get("exit")
    if out is not None:
        ex = floor.to_world(out)
    else:
        ex = exitp
    direction = st.get("exit_dir")
    if direction is not None:
        dx, dy = float(direction[0]), float(direction[1])
        ln = math.hypot(dx, dy) or 1.0
        dx, dy = dx / ln, dy / ln
    else:
        dx, dy = exitp[0] - entry[0], exitp[1] - entry[1]
        ln = math.hypot(dx, dy) or 1.0
        dx, dy = dx / ln, dy / ln
    return entry, exitp, ex, (dx, dy)


def portal_point(floor: FloorData, p: dict):
    c = floor.to_world((p["x"], p["y"]))
    ex = floor.to_world(p.get("exit", (p["x"], p["y"])))
    d = p.get("exit_dir", (0.0, -1.0))
    ln = math.hypot(float(d[0]), float(d[1])) or 1.0
    return c, ex, (float(d[0]) / ln, float(d[1]) / ln)


def link_cross_floor(floors, compiled, stair_pairs, portal_pairs):
    """Resolve paired stairs/portals, validate alignment and add nav edges."""
    by_name = {cd["floor"].name: cd for cd in compiled}
    # stairs -----------------------------------------------------------------
    stair_index = {}
    all_stairs = []
    for cd in compiled:
        floor = cd["floor"]
        for si, st in enumerate(floor.stairs):
            key = st.get("key", f"{floor.name}:{si}")
            if key in stair_index:
                fail(f"duplicate stair key {key}")
            entry, exitp, ex, edir = stair_entry_exit(floor, st)
            rec = {
                "key": key, "floor": floor, "st": st, "index": si,
                "entry": entry, "exitp": exitp, "exit": ex, "exit_dir": edir,
                "center": ((entry[0] + exitp[0]) * 0.5,
                           (entry[1] + exitp[1]) * 0.5),
                "target": int(st.get("target_floor", floor.id)),
                "shape": str(st.get("shape", "straight")),
                "treads": int(st.get("tread_count", 8)),
                "internal": int(st.get("target_floor", floor.id)) == floor.id,
            }
            stair_index[key] = rec
            all_stairs.append(rec)
    pairs_done = set()
    for rec in all_stairs:
        if rec["internal"]:
            continue
        partner_key = rec["st"].get("pair")
        if not partner_key:
            fail(f"{rec['floor'].name}: cross-floor stair {rec['key']} has no pair key")
        other = stair_index.get(partner_key)
        if other is None:
            fail(f"{rec['floor'].name}: stair {rec['key']} paired with missing {partner_key}")
        if other is rec:
            fail(f"{rec['floor'].name}: stair {rec['key']} paired with itself")
        key = tuple(sorted((rec["key"], other["key"])))
        if key in pairs_done:
            continue
        pairs_done.add(key)
        if rec["target"] != other["floor"].id or other["target"] != rec["floor"].id:
            fail(f"stair pair {rec['key']} / {other['key']} does not target each other's floor")
        # entry -> partner landing alignment, both directions
        d1 = math.hypot(rec["entry"][0] - other["exit"][0], rec["entry"][1] - other["exit"][1])
        d2 = math.hypot(other["entry"][0] - rec["exit"][0], other["entry"][1] - rec["exit"][1])
        d = max(d1, d2)
        if d > 12.0:
            fail(f"stair pair {rec['key']} / {other['key']} misaligned by {d:.2f} world units (>12; "
                 f"{d1:.2f}/{d2:.2f})")
        stair_pairs.append((rec, other, d))
    # portals ----------------------------------------------------------------
    portal_index = {}
    all_portals = []
    for cd in compiled:
        floor = cd["floor"]
        for pi, p in enumerate(floor.portals):
            key = p.get("key", f"{floor.name}:portal{pi}")
            if key in portal_index:
                fail(f"duplicate portal key {key}")
            c, ex, edir = portal_point(floor, p)
            rec = {"key": key, "floor": floor, "p": p, "index": pi,
                   "center": c, "exit": ex, "exit_dir": edir,
                   "target": int(p.get("target_floor", floor.id)),
                   "kind": str(p.get("kind", "elevator"))}
            portal_index[key] = rec
            all_portals.append(rec)
    portal_pairs_done = set()
    for rec in all_portals:
        partner_key = rec["p"].get("pair")
        if not partner_key:
            fail(f"{rec['floor'].name}: portal {rec['key']} has no pair key")
        other = portal_index.get(partner_key)
        if other is None:
            fail(f"{rec['floor'].name}: portal {rec['key']} paired with missing {partner_key}")
        key = tuple(sorted((rec["key"], other["key"])))
        if key in portal_pairs_done:
            continue
        portal_pairs_done.add(key)
        if rec["target"] != other["floor"].id or other["target"] != rec["floor"].id:
            fail(f"portal pair {rec['key']} / {other['key']} does not target each other's floor")
        d = math.hypot(rec["center"][0] - other["center"][0],
                       rec["center"][1] - other["center"][1])
        if d > 16.0:
            fail(f"portal pair {rec['key']} / {other['key']} shaft misaligned by {d:.2f} (>16)")
        portal_pairs.append((rec, other, d))
    return stair_index, portal_index, stair_pairs, portal_pairs


def nearest_tri(nav: NavFloor, p):
    best = None
    for i, t in enumerate(nav.tris):
        a, b, c = (nav.verts[j] for j in t["v"])
        if point_in_tri(p, a, b, c):
            d = 0.0
        else:
            d = min(
                _point_seg_dist2(p, a, b),
                _point_seg_dist2(p, b, c),
                _point_seg_dist2(p, c, a),
            )
        if best is None or d < best[0]:
            best = (d, i)
    return best[1] if best else None


def _point_seg_dist2(p, a, b):
    abx, aby = b[0] - a[0], b[1] - a[1]
    ln = abx * abx + aby * aby
    if ln < 1e-12:
        return dist2(p, a)
    t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / ln
    t = max(0.0, min(1.0, t))
    q = (a[0] + t * abx, a[1] + t * aby)
    return dist2(p, q)


def portal_edge(nav: NavFloor, tri_id, target_point):
    """Pick the face boundary edge nearest to target_point that is still solid.

    A cross-floor portal must never overwrite an interior NavMesh edge: doing
    so silently splits the room's connectivity graph.  Search the whole
    walkable face for an unused solid boundary edge instead.
    """
    face = nav.tris[tri_id].get("face")
    candidates = nav.face_tris.get(face, [tri_id]) if face is not None else [tri_id]
    best = None
    for ti in candidates:
        t = nav.tris[ti]
        for k in range(3):
            if t["neighbor"][k] != -1:
                continue
            a = nav.verts[t["v"][k]]
            b = nav.verts[t["v"][(k + 1) % 3]]
            m = ((a[0] + b[0]) / 2.0, (a[1] + b[1]) / 2.0)
            d = dist2(m, target_point)
            if best is None or d < best[0]:
                best = (d, ti, k)
    if best is None:
        fail(f"{nav.floor.name}: no solid boundary edge available for portal near {target_point}")
    return best[1], best[2]


def apply_cross_floor_links(compiled, stair_index, portal_index, stair_pairs, portal_pairs):
    by_name = {cd["floor"].name: cd for cd in compiled}
    all_stairs = list(stair_index.values())
    all_portals = list(portal_index.values())
    # stair ids follow source order per floor, then global insertion order
    stair_ids = {}
    for cd in compiled:
        for si in range(len(cd["floor"].stairs)):
            stair_ids[id(cd["floor"].stairs[si])] = len(stair_ids)
    portal_ids = {}
    for cd in compiled:
        for pi in range(len(cd["floor"].portals)):
            portal_ids[id(cd["floor"].portals[pi])] = len(portal_ids)
    for rec, other, _ in stair_pairs:
        a_cd = by_name[rec["floor"].name]
        b_cd = by_name[other["floor"].name]
        a_nav, b_nav = a_cd["nav"], b_cd["nav"]
        ta = nearest_tri(a_nav, rec["entry"])
        tb = nearest_tri(b_nav, other["entry"])
        if ta is None or tb is None:
            fail(f"could not locate stair portal triangles for {rec['key']}")
        sid = stair_ids[id(rec["st"])]
        sid2 = stair_ids[id(other["st"])]
        ta, ka = portal_edge(a_nav, ta, rec["entry"])
        tb, kb = portal_edge(b_nav, tb, other["entry"])
        compiled_cross_links.append({"floor": rec["floor"].name, "tri": ta, "edge": ka,
                                     "target_floor": other["floor"].name, "target_tri": tb,
                                     "target_edge": kb, "kind": EDGE_STAIR_PORTAL,
                                     "ref": sid, "target_ref": sid2})
    for rec, other, _ in portal_pairs:
        a_cd = by_name[rec["floor"].name]
        b_cd = by_name[other["floor"].name]
        a_nav, b_nav = a_cd["nav"], b_cd["nav"]
        ta = nearest_tri(a_nav, rec["center"])
        tb = nearest_tri(b_nav, other["center"])
        if ta is None or tb is None:
            fail(f"could not locate vertical portal triangles for {rec['key']}")
        pid = portal_ids[id(rec["p"])]
        pid2 = portal_ids[id(other["p"])]
        ta, ka = portal_edge(a_nav, ta, rec["center"])
        tb, kb = portal_edge(b_nav, tb, other["center"])
        compiled_cross_links.append({"floor": rec["floor"].name, "tri": ta, "edge": ka,
                                     "target_floor": other["floor"].name, "target_tri": tb,
                                     "target_edge": kb, "kind": EDGE_VERTICAL_PORTAL,
                                     "ref": pid, "target_ref": pid2})
    return stair_ids, portal_ids


# ---------------------------------------------------------------------------
# Reachability / validation
# ---------------------------------------------------------------------------

def find_spawn_tri(compiled, spawn):
    fid, x, y = spawn
    for cd in compiled:
        if cd["floor"].id != fid:
            continue
        nav = cd["nav"]
        for i, t in enumerate(nav.tris):
            a, b, c = (nav.verts[j] for j in t["v"])
            if point_in_tri((x, y), a, b, c):
                return i
        # nearest triangle fallback
        return nearest_tri(nav, (x, y))
    fail("spawn floor not found")


def check_reachability(compiled, all_tris_global, spawn_global):
    adj = [[] for _ in all_tris_global]
    for gi, t in enumerate(all_tris_global):
        for k in range(3):
            nb = t["neighbor"][k]
            if nb == -1:
                continue
            adj[gi].append(nb)
    seen = [False] * len(all_tris_global)
    stack = [spawn_global]
    seen[spawn_global] = True
    while stack:
        i = stack.pop()
        for j in adj[i]:
            if not seen[j]:
                seen[j] = True
                stack.append(j)
    if not all(seen):
        from collections import Counter
        c = Counter()
        for i, ok in enumerate(seen):
            if not ok:
                c[(all_tris_global[i]["floor"], all_tris_global[i]["face"])] += 1
        print("compile_map: unreachable nav triangles by (floor,face):", dict(c), file=sys.stderr)
    return sum(seen), len(seen), seen


# ---------------------------------------------------------------------------
# IRMP writer
# ---------------------------------------------------------------------------

class StringTable:
    def __init__(self):
        self.data = bytearray()

    def add(self, s: str) -> int:
        if not s:
            s = " "
        b = s.encode("utf-8")
        off = len(self.data)
        self.data.extend(b)
        self.data.append(0)
        return off


def write_irmap(compiled, src, stair_ids, portal_ids, spawn, path):
    strings = StringTable()
    # assign label ids / offsets first
    label_records = []
    label_id = {}
    for cd in compiled:
        for lab in cd["labels"]:
            key = (cd["floor"].id, lab["text"], round(lab["x"], 3), round(lab["y"], 3))
            off = strings.add(lab["text"])
            label_id[key] = len(label_records)
            size = {"small": LABEL_SMALL, "normal": LABEL_NORMAL, "major": LABEL_MAJOR}.get(lab["size"], LABEL_NORMAL)
            label_records.append({"floor": cd["floor"].id, "size": size, "text_off": off,
                                  "x": lab["x"], "y": lab["y"], "max_width": lab["max_width"]})
    # map face -> representative label id
    face_label = {}
    for cd in compiled:
        for lab in cd["labels"]:
            key = (cd["floor"].id, lab["text"], round(lab["x"], 3), round(lab["y"], 3))
            lid = label_id[key]
            face_label[(cd["floor"].id, lab["face"])] = lid
    door_records = []
    door_name_off = {}
    global_door_id = 0
    door_global = {}
    for cd in compiled:
        floor = cd["floor"]
        for d in floor.doors:
            off = strings.add(d["name"])
            fs = sorted(cd["door_faces"][d["id"]])
            a_id = face_label.get((floor.id, fs[0]), IR_NO_ID)
            b_id = face_label.get((floor.id, fs[1]), IR_NO_ID)
            door_records.append({"floor": floor.id, "color": d["color"], "name_off": off,
                                 "p0": d["p0"], "p1": d["p1"], "nx": d["nx"], "ny": d["ny"],
                                 "room_a": a_id, "room_b": b_id})
            door_global[(floor.id, d["id"])] = global_door_id
            global_door_id += 1
    shutter_records = []
    for cd in compiled:
        for s in cd["floor"].shutters:
            shutter_records.append({"floor": cd["floor"].id, "p0": s["p0"], "p1": s["p1"],
                                    "thickness": s["thickness"]})
    # stairs
    stair_records = []
    for cd in compiled:
        floor = cd["floor"]
        for st in floor.stairs:
            entry, exitp, ex, edir = stair_entry_exit(floor, st)
            shape = str(st.get("shape", "straight"))
            target = int(st.get("target_floor", floor.id))
            flags = 0 if target == floor.id else 1
            pair_id = IR_NO_ID
            if st.get("pair"):
                # resolved later via key map
                pair_id = -2
            if shape == "curved":
                cx = floor.to_world((float(st["cx"]), float(st["cy"])))[0]
                cy = floor.to_world((float(st["cx"]), float(st["cy"])))[1]
                r_in = float(st["r_inner"]) / (floor.scale if floor.px_space else 1.0)
                r_out = float(st["r_outer"]) / (floor.scale if floor.px_space else 1.0)
                a0 = math.radians(float(st["angle_start"])); a1 = math.radians(float(st["angle_end"]))
                quad = [(cx + r_in * math.cos(math.radians(a0)), cy + r_in * math.sin(math.radians(a0))),
                        (cx + r_out * math.cos(math.radians(a0)), cy + r_out * math.sin(math.radians(a0))),
                        (cx + r_out * math.cos(math.radians(a1)), cy + r_out * math.sin(math.radians(a1))),
                        (cx + r_in * math.cos(math.radians(a1)), cy + r_in * math.sin(math.radians(a1)))]
                arc = [cx, cy, r_in, r_out, a0, a1]
            else:
                q = st["quad"]
                quad = [floor.to_world(q[0]), floor.to_world(q[1]),
                        floor.to_world(q[2]), floor.to_world(q[3])]
                arc = [0.0] * 6
            travel = float(st.get("travel_cost", 0.0)) or math.hypot(exitp[0] - entry[0], exitp[1] - entry[1])
            rec = {"floor": floor.id, "target": target, "shape": STAIR_CURVED_ARC if shape == "curved" else STAIR_STRAIGHT,
                   "flags": flags, "treads": int(st.get("tread_count", 8)),
                   "quad": quad, "arc": arc, "exit": ex, "exit_dir": edir, "travel": travel,
                   "pair": pair_id, "key": st.get("key")}
            stair_records.append(rec)

    # assign paired stair ids
    key_to_id = {}
    for i, rec in enumerate(stair_records):
        key_to_id[rec["key"]] = i
    for rec in stair_records:
        k = rec.get("key")
        if rec["pair"] == -2:
            # find partner by key using the source map
            partner = None
            for cd in compiled:
                for st in cd["floor"].stairs:
                    if st.get("key") == k:
                        partner = st.get("pair")
            if partner is None or partner not in key_to_id:
                fail(f"stair {k} has an unresolved pair")
            rec["pair"] = key_to_id[partner]
        elif rec["pair"] == IR_NO_ID:
            rec["pair"] = IR_NO_ID
        else:
            rec["pair"] = IR_NO_ID
    # portals
    portal_records = []
    for cd in compiled:
        floor = cd["floor"]
        for p in floor.portals:
            c, ex, edir = portal_point(floor, p)
            off = strings.add(str(p.get("name", "Portal")))
            portal_records.append({"floor": floor.id, "target": int(p.get("target_floor", floor.id)),
                                   "kind": PORTAL_LADDER if str(p.get("kind", "elevator")) == "ladder" else PORTAL_ELEVATOR,
                                   "center": c, "radius": float(p.get("radius", 20.0)),
                                   "exit": ex, "exit_dir": edir,
                                   "travel": float(p.get("travel_cost", 0.0)) or 20.0,
                                   "icon_angle": math.radians(float(p.get("icon_angle", 0.0))),
                                   "name_off": off, "pair": IR_NO_ID, "key": p.get("key")})
    pkey_to_id = {}
    for i, rec in enumerate(portal_records):
        pkey_to_id[rec["key"]] = i
    for rec in portal_records:
        partner = None
        for cd in compiled:
            for p in cd["floor"].portals:
                if p.get("key") == rec["key"]:
                    partner = p.get("pair")
        if partner is None or partner not in pkey_to_id:
            fail(f"portal {rec['key']} has an unresolved pair")
        rec["pair"] = pkey_to_id[partner]

    # walls (deduplicated DCEL edges, excluding openings/doors/shutters)
    wall_records = []
    for cd in compiled:
        dcel = cd["dcel"]
        for e in dcel.edges:
            if e["kind"] in ("wall", "railing"):
                a = dcel.vertices[e["a"]]
                b = dcel.vertices[e["b"]]
                wall_records.append({"floor": cd["floor"].id,
                                     "kind": WALL_RAILING if e["kind"] == "railing" else WALL_OUTLINE,
                                     "a": a, "b": b})
    # navmesh: local links -> global, collect cross links
    tri_offset = {}
    n_tris = 0
    for cd in compiled:
        tri_offset[cd["floor"].id] = n_tris
        n_tris += len(cd["nav"].tris)
    # global nav arrays
    nav_verts = []
    nav_tris = []
    for cd in compiled:
        nav = cd["nav"]
        base_v = len(nav_verts)
        for v in nav.verts:
            nav_verts.append(v)
        for t in nav.tris:
            nav_tris.append({
                "v": [base_v + x for x in t["v"]],
                "neighbor": [int(x) for x in t["neighbor"]],
                "kind": [int(x) for x in t["kind"]],
                "ref": [int(x) for x in t["ref"]],
                "floor": cd["floor"].id,
            })
    # floor records
    floor_records = []
    for cd in compiled:
        floor = cd["floor"]
        nav = cd["nav"]
        pts = list(floor.outline[0]) if floor.outline else []
        xs = [p[0] for p in pts] if pts else [0.0]
        ys = [p[1] for p in pts] if pts else [0.0]
        for loop in floor.outline[1:]:
            xs += [p[0] for p in loop]
            ys += [p[1] for p in loop]
        floor_records.append({"id": floor.id, "name": floor.name,
                              "min_x": min(xs), "min_y": min(ys),
                              "max_x": max(xs), "max_y": max(ys),
                              "first": tri_offset[floor.id], "count": len(nav.tris)})

    # encode
    strings_data = bytes(strings.data)
    header_size = 72
    body = bytearray()
    for fr in floor_records:
        body += FLOOR.pack(fr["id"], fr["name"].encode(), 0, 0, 0,
                           fr["min_x"], fr["min_y"], fr["max_x"], fr["max_y"],
                           fr["first"], fr["count"])
    for w in wall_records:
        body += WALL.pack(w["floor"], w["kind"], 0, w["a"][0], w["a"][1], w["b"][0], w["b"][1], 0)
    for i, d in enumerate(door_records):
        body += DOOR.pack(i, d["floor"], d["color"], d["name_off"],
                          d["p0"][0], d["p0"][1], d["p1"][0], d["p1"][1],
                          d["nx"], d["ny"], d["room_a"], d["room_b"])
    for i, s in enumerate(shutter_records):
        body += SHUTTER.pack(i, s["floor"], 0, s["p0"][0], s["p0"][1], s["p1"][0], s["p1"][1], s["thickness"])
    for i, st in enumerate(stair_records):
        q = st["quad"]
        arc = st["arc"]
        body += STAIR.pack(i, st["floor"], st["target"], st["shape"], st["flags"],
                           st["treads"], 0, st["pair"], 0,
                           q[0][0], q[1][0], q[2][0], q[3][0],
                           q[0][1], q[1][1], q[2][1], q[3][1],
                           arc[0], arc[1], arc[2], arc[3], arc[4], arc[5],
                           st["exit"][0], st["exit"][1], st["exit_dir"][0], st["exit_dir"][1],
                           st["travel"], b"\x00" * 16)
    for i, p in enumerate(portal_records):
        body += PORTAL.pack(i, p["floor"], p["target"], p["kind"], 0, p["pair"],
                            p["center"][0], p["center"][1], p["radius"],
                            p["exit"][0], p["exit"][1], p["exit_dir"][0], p["exit_dir"][1],
                            p["travel"], p["icon_angle"], p["name_off"])
    for lab in label_records:
        body += LABEL.pack(lab["floor"], lab["size"], 0, lab["text_off"],
                           lab["x"], lab["y"], lab["max_width"])
    for v in nav_verts:
        body += NAV_VERT.pack(v[0], v[1])
    for t in nav_tris:
        body += NAV_TRI.pack(t["v"][0], t["v"][1], t["v"][2],
                             t["neighbor"][0], t["neighbor"][1], t["neighbor"][2],
                             t["kind"][0], t["kind"][1], t["kind"][2], t["floor"],
                             t["ref"][0], t["ref"][1], t["ref"][2])
    body += strings_data
    header_no_crc = HEADER.pack(b"IRMP", 2, 0, 0, 4,
                                len(wall_records), len(door_records), len(shutter_records),
                                len(stair_records), len(portal_records), len(label_records),
                                len(nav_verts), len(nav_tris), len(strings_data),
                                float(spawn[0]), float(spawn[1]), int(spawn[2]), 0)
    crc = zlib.crc32(header_no_crc[12:] + bytes(body)) & 0xFFFFFFFF
    header = HEADER.pack(b"IRMP", 2, crc, 0, 4,
                         len(wall_records), len(door_records), len(shutter_records),
                         len(stair_records), len(portal_records), len(label_records),
                         len(nav_verts), len(nav_tris), len(strings_data),
                         float(spawn[0]), float(spawn[1]), int(spawn[2]), 0)
    data = header + bytes(body)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    return {
        "walls": len(wall_records), "doors": len(door_records),
        "shutters": len(shutter_records), "stairs": len(stair_records),
        "portals": len(portal_records), "labels": len(label_records),
        "nav_verts": len(nav_verts), "nav_tris": len(nav_tris),
        "strings": len(strings_data), "bytes": len(data),
    }


def finalize_global(compiled, tri_offset):
    for cd in compiled:
        base = tri_offset[cd["floor"].id]
        for t in cd["nav"].tris:
            for k in range(3):
                if t["neighbor"][k] >= 0:
                    t["neighbor"][k] = base + t["neighbor"][k]
    for item in compiled_cross_links:
        a_cd = next(cd for cd in compiled if cd["floor"].name == item["floor"])
        b_cd = next(cd for cd in compiled if cd["floor"].name == item["target_floor"])
        ga = tri_offset[a_cd["floor"].id] + item["tri"]
        gb = tri_offset[b_cd["floor"].id] + item["target_tri"]
        a_cd["nav"].tris[item["tri"]]["neighbor"][item["edge"]] = gb
        a_cd["nav"].tris[item["tri"]]["kind"][item["edge"]] = item["kind"]
        a_cd["nav"].tris[item["tri"]]["ref"][item["edge"]] = item["ref"]
        b_cd["nav"].tris[item["target_tri"]]["neighbor"][item["target_edge"]] = ga
        b_cd["nav"].tris[item["target_tri"]]["kind"][item["target_edge"]] = item["kind"]
        b_cd["nav"].tris[item["target_tri"]]["ref"][item["target_edge"]] = item["target_ref"]


def assert_no_repair_functions_present():
    """Hard guard: no auto-gap / wall-suppression shortcut code may exist."""
    forbidden = {
        "repair_" + "connectivity",
        "author_" + "gap_" + "passages",
        "suppressed_" + "walls",
        "passage_" + "log",
    }
    with open(__file__, "r", encoding="utf-8") as fh:
        tree = ast.parse(fh.read(), filename=__file__)
    found = []
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            if node.name in forbidden:
                found.append(node.name)
        elif isinstance(node, ast.Name) and node.id in forbidden:
            found.append(node.id)
        elif isinstance(node, ast.Attribute) and node.attr in forbidden:
            found.append(node.attr)
        elif isinstance(node, ast.arg) and node.arg in forbidden:
            found.append(node.arg)
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            dbg_token = "D" + "BG"
            if dbg_token in node.value:
                found.append(dbg_token)
    if found:
        fail(f"forbidden repair/debug elements present in compiler: {sorted(set(found))}")


def _collinear_overlap_len(a, b, c, d, tol=0.05):
    """Length of collinear overlap of segments ab and cd (0 if not collinear)."""
    abx, aby = b[0] - a[0], b[1] - a[1]
    ln = math.hypot(abx, aby)
    if ln < 1e-9:
        return 0.0
    ux, uy = abx / ln, aby / ln
    for p in (c, d):
        if abs((p[0] - a[0]) * uy - (p[1] - a[1]) * ux) > tol:
            return 0.0
    # also require ab endpoints to lie on the same line as cd
    cdx, cdy = d[0] - c[0], d[1] - c[1]
    cln = math.hypot(cdx, cdy)
    if cln < 1e-9:
        return 0.0
    vx, vy = cdx / cln, cdy / cln
    for p in (a, b):
        if abs((p[0] - c[0]) * vy - (p[1] - c[1]) * vx) > tol:
            return 0.0
    tc = ((c[0] - a[0]) * ux + (c[1] - a[1]) * uy) / ln
    td = ((d[0] - a[0]) * ux + (d[1] - a[1]) * uy) / ln
    lo = max(0.0, min(tc, td))
    hi = min(1.0, max(tc, td))
    return max(0.0, hi - lo) * ln


def assert_no_open_across_solid(compiled):
    """Hard guard: ZERO EDGE_OPEN nav edges may cross/coincide with IrWall/IrShutter."""
    solids = {}
    for cd in compiled:
        fid = cd["floor"].id
        out = solids.setdefault(fid, [])
        dcel = cd["dcel"]
        for e in dcel.edges:
            if e["kind"] in ("wall", "railing"):
                out.append((dcel.vertices[e["a"]], dcel.vertices[e["b"]], e["kind"]))
        for sh in cd["floor"].shutters:
            out.append((sh["p0"], sh["p1"], "shutter"))
    bad = []
    for cd in compiled:
        fid = cd["floor"].id
        nav = cd["nav"]
        for ti, t in enumerate(nav.tris):
            for k in range(3):
                if t["neighbor"][k] < 0 or t["kind"][k] != EDGE_OPEN:
                    continue
                a = nav.verts[t["v"][k]]
                b = nav.verts[t["v"][(k + 1) % 3]]
                for wa, wb, kind in solids.get(fid, []):
                    hit = segment_intersection(a, b, wa, wb)
                    if hit is not None:
                        d1 = min(dist2(hit, a), dist2(hit, b))
                        if d1 > 0.35:
                            bad.append((cd["floor"].name, ti, a, b, wa, wb, kind, "cross"))
                            break
                    if _collinear_overlap_len(a, b, wa, wb) > 0.05:
                        bad.append((cd["floor"].name, ti, a, b, wa, wb, kind, "overlap"))
                        break
    if bad:
        b = bad[0]
        fail(f"EDGE_OPEN crosses solid {b[6]} on {b[0]} tri {b[1]}: "
             f"{b[2]}-{b[3]} vs {b[4]}-{b[5]} ({b[7]}; {len(bad)} total)")


def _door_links(cd, door_id):
    links = 0
    tris = set()
    for ti, t in enumerate(cd["nav"].tris):
        for k in range(3):
            if t["kind"][k] == EDGE_DOOR and t["ref"][k] == door_id and t["neighbor"][k] >= 0:
                links += 1
                tris.add(ti)
    return links, tris


def assert_doors(compiled):
    """Hard guard: every door is a meaningful white two-sided EDGE_DOOR portal."""
    total = 0
    for cd in compiled:
        floor = cd["floor"]
        for d in floor.doors:
            total += 1
            name = d["name"].strip()
            if d["color"] != DOOR_WHITE:
                fail(f"{floor.name}: editable door {name!r} is not DOOR_WHITE")
            if not name or "<->" not in name or "#" in name:
                fail(f"{floor.name}: door name {name!r} is not a meaningful 'Room A <-> Room B'")
            left, right = [x.strip() for x in name.split("<->", 1)]
            if not left or not right or left.lower().startswith("door") or right.lower().startswith("door"):
                fail(f"{floor.name}: door name {name!r} has a placeholder room side")
            links, tris = _door_links(cd, d["id"])
            if links != 2 or len(tris) != 2:
                fail(f"{floor.name}: door {name!r} has {links} EDGE_DOOR links (expected 2 two-sided)")
            if len(cd["unlinked_doors"]) != 0:
                fail(f"{floor.name}: unlinked_doors={cd['unlinked_doors']}")
        if floor.name == "1F" and len(floor.doors) != 40:
            fail(f"1F: expected 40 editable doors, got {len(floor.doors)}")
    if total != 77:
        fail(f"expected 77 editable doors total, got {total}")
    # The three previously missing 1F red-bar doors must be present as white doors.
    onef = next(cd for cd in compiled if cd["floor"].name == "1F")
    required = [
        (1934.0, 658.0, ("blood", "isolation")),
        (1705.5, 1089.0, ("rehabilitation",)),
        (1759.4, 1089.0, ("rehabilitation",)),
    ]
    for cx, cy, keys in required:
        found = False
        for d in onef["floor"].doors:
            mx, my = ((d["p0"][0] + d["p1"][0]) / 2.0,
                      (d["p0"][1] + d["p1"][1]) / 2.0)
            nm = d["name"].lower()
            if math.hypot(mx - cx, my - cy) <= 12.0 and all(k in nm for k in keys):
                found = True
                break
        if not found:
            fail(f"1F: required editable door near ({cx:.1f},{cy:.1f}) is missing")


def main() -> int:
    global compiled_cross_links
    compiled_cross_links = []
    try:
        assert_no_repair_functions_present()
        src = load_source()
        floors = [FloorData(f) for f in src.get("floors", [])]
        if len(floors) != 4:
            fail(f"expected 4 floors, got {len(floors)}")
        compiled = [compile_floor(f) for f in floors]
        stair_index, portal_index, stair_pairs, portal_pairs = link_cross_floor(floors, compiled, [], [])
        for rec, other, _ in stair_pairs:
            dx = other["center"][0] - rec["center"][0]
            dy = other["center"][1] - rec["center"][1]
            dist = math.hypot(dx, dy)
            d1 = math.hypot(rec["entry"][0] - other["exit"][0],
                            rec["entry"][1] - other["exit"][1])
            d2 = math.hypot(other["entry"][0] - rec["exit"][0],
                            other["entry"][1] - rec["exit"][1])
            print(
                f"alignment stair {rec['key']} <-> {other['key']}: "
                f"world center dx={dx:.3f} dy={dy:.3f} dist={dist:.3f} "
                f"(landing d1={d1:.3f} d2={d2:.3f})"
            )
        for rec, other, _ in portal_pairs:
            dx = other["center"][0] - rec["center"][0]
            dy = other["center"][1] - rec["center"][1]
            dist = math.hypot(dx, dy)
            print(
                f"alignment portal {rec['key']} <-> {other['key']}: "
                f"world center dx={dx:.3f} dy={dy:.3f} dist={dist:.3f}"
            )
        apply_cross_floor_links(compiled, stair_index, portal_index, stair_pairs, portal_pairs)
        spawn_src = src["player_spawn"]
        spawn_floor = next(f for f in floors if f.id == int(spawn_src["floor"]))
        sx, sy = spawn_floor.to_world((spawn_src["x"], spawn_src["y"]))
        spawn = (sx, sy, spawn_floor.id)
        tri_offset = {}
        n = 0
        for cd in compiled:
            tri_offset[cd["floor"].id] = n
            n += len(cd["nav"].tris)
        spawn_tri = None
        for cd in compiled:
            if cd["floor"].id != spawn_floor.id:
                continue
            best = None
            for ti, t in enumerate(cd["nav"].tris):
                a, b, c = (cd["nav"].verts[j] for j in t["v"])
                if point_in_tri((sx, sy), a, b, c):
                    spawn_tri = tri_offset[cd["floor"].id] + ti
                    break
                d = min(_point_seg_dist2((sx, sy), a, b), _point_seg_dist2((sx, sy), b, c),
                        _point_seg_dist2((sx, sy), c, a))
                if best is None or d < best[0]:
                    best = (d, tri_offset[cd["floor"].id] + ti)
            if spawn_tri is None:
                spawn_tri = best[1]
        if spawn_tri is None:
            fail("could not locate spawn triangle")
        finalize_global(compiled, tri_offset)
        all_tris = []
        for cd in compiled:
            for t in cd["nav"].tris:
                t.setdefault("floor", cd["floor"].id)
            all_tris.extend(cd["nav"].tris)
        assert_no_open_across_solid(compiled)
        reach, total, reachable = check_reachability(compiled, all_tris, spawn_tri)
        if reach != total:
            fail(f"reachable_tris {reach}/{total} (expected 100%)")
        total_labels = sum(len(cd["labels"]) for cd in compiled)
        if total_labels != 54:
            fail(f"label count {total_labels} != 54")
        reachable_labels = 0
        for cd in compiled:
            nav = cd["nav"]
            for lab in cd["labels"]:
                hit = None
                for ti, t in enumerate(nav.tris):
                    a, b, c = (nav.verts[j] for j in t["v"])
                    if point_in_tri((lab["x"], lab["y"]), a, b, c):
                        hit = tri_offset[cd["floor"].id] + ti
                        break
                if hit is None:
                    fail(f"{cd['floor'].name}: label {lab['text']!r} is not inside a NavMesh triangle")
                if not reachable[hit]:
                    fail(f"{cd['floor'].name}: label {lab['text']!r} is not inside a reachable triangle")
                reachable_labels += 1
        if reachable_labels != 54:
            fail(f"reachable labels {reachable_labels}/54")
        assert_doors(compiled)
        if sum(len(cd["floor"].shutters) for cd in compiled) != 3:
            fail(f"shutter count {sum(len(cd['floor'].shutters) for cd in compiled)} != 3")
        info = write_irmap(compiled, src, None, None, spawn, OUTPUT)
    except MapError as exc:
        print(f"compile_map: error: {exc}", file=sys.stderr)
        return 1
    os.makedirs(AUDIT, exist_ok=True)
    print("compile_map: PASS")
    print(f"  floors 4  walls {info['walls']}  doors {info['doors']}  shutters {info['shutters']}")
    print(f"  stairs {info['stairs']}  portals {info['portals']}  labels {info['labels']}")
    print(f"  nav verts {info['nav_verts']}  nav tris {info['nav_tris']}  strings {info['strings']}")
    print(f"  reachable {reach}/{total} nav triangles")
    print(f"  labels reachable {reachable_labels}/54")
    for cd in compiled:
        rep = cd["floor"].hygiene_report
        src = rep["source"]
        cmp_ = rep["compiled"]
        print(
            f"  geom hygiene {cd['floor'].name}: "
            f"source(skew={src['outline_skew']}, wall_skew={src['wall_skew']}, "
            f"curve_zone={src['curve_zone_edges']}, doors={src['door_skew']}, "
            f"shutters={src['shutter_skew']}, gaps={src['near_miss_gaps']}, "
            f"slivers={src['parallel_slivers']}, dup={src['duplicate_overlaps']}) "
            f"compiled(skew={cmp_['outline_skew']}, curve_zone={cmp_['curve_zone_edges']}, "
            f"doors={cmp_['door_skew']}, shutters={cmp_['shutter_skew']})"
        )
    print(f"  wrote {os.path.relpath(OUTPUT, ROOT)} ({info['bytes']} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
