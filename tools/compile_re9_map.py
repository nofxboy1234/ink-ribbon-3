#!/usr/bin/env python3
"""Compile real Resident Evil Requiem (RE9) Care Center assets into data/care_center.irmap.

Reads:
  assets/re9/floors/floor_{B,1F,2F,3F}_{fill,walls}.png
  assets/re9/floors/care_center_gui_meta.json
  assets/re9/floors/care_center_doors.json

Produces:
  data/care_center.irmap (IRMP v2 binary format matching src/map_types.h)
"""

from __future__ import annotations

import json
import math
import os
import struct
import sys
import zlib
from collections import deque

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS_FLOORS = os.path.join(ROOT, "assets", "re9", "floors")
OUTPUT = os.path.join(ROOT, "data", "care_center.irmap")

WORLD_W = 1568
WORLD_H = 1035

# IRMP v2 constants (src/map_types.h)
IR_NO_ID = 0xFFFF
WALL_OUTLINE = 0
WALL_RAILING = 1
DOOR_WHITE, DOOR_RED, DOOR_BLUE = 0, 1, 2
STAIR_STRAIGHT, STAIR_CURVED_ARC = 0, 1
STAIR_FLAG_TRANSITION = 1 << 0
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

# Grace-accessible Care Center floors only: 0=1F, 1=2F, 2=3F.
# Basement (floor_B) is completely removed.
FLOOR_NAMES = ["1F", "2F", "3F"]
PLAYER_SPAWN = (0, 797.0, 483.0)  # Central Hall 1F


# ---------------------------------------------------------------------------
# Geometry helpers
# ---------------------------------------------------------------------------

def cross(a, b, c) -> float:
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def poly_area2(poly) -> float:
  s = 0.0
  n = len(poly)
  for i in range(n):
    x0, y0 = poly[i]
    x1, y1 = poly[(i + 1) % n]
    s += x0 * y1 - x1 * y0
  return s


def dist2(a, b) -> float:
  dx = a[0] - b[0]
  dy = a[1] - b[1]
  return dx * dx + dy * dy


def pt_seg_dist2(p, a, b) -> float:
  abx = b[0] - a[0]
  aby = b[1] - a[1]
  l2 = abx * abx + aby * aby
  if l2 <= 1e-12:
    return dist2(p, a)
  t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / l2
  if t < 0.0:
    t = 0.0
  elif t > 1.0:
    t = 1.0
  qx = a[0] + t * abx
  qy = a[1] + t * aby
  return (p[0] - qx) ** 2 + (p[1] - qy) ** 2


def rdp_simplify(pts, eps: float):
  """Ramer-Douglas-Peucker simplification keeping first & last point exact."""
  if len(pts) <= 2:
    return list(pts)
  stack = [(0, len(pts) - 1)]
  keep = [False] * len(pts)
  keep[0] = True
  keep[-1] = True
  eps2 = eps * eps
  while stack:
    i0, i1 = stack.pop()
    if i1 <= i0 + 1:
      continue
    a = pts[i0]
    b = pts[i1]
    best_d2 = -1.0
    best_idx = -1
    for i in range(i0 + 1, i1):
      d2 = pt_seg_dist2(pts[i], a, b)
      if d2 > best_d2:
        best_d2 = d2
        best_idx = i
    if best_d2 > eps2 and best_idx >= 0:
      keep[best_idx] = True
      stack.append((i0, best_idx))
      stack.append((best_idx, i1))
  return [pts[i] for i in range(len(pts)) if keep[i]]


def point_in_poly(p, poly) -> bool:
  inside = False
  px, py = p
  j = len(poly) - 1
  for i in range(len(poly)):
    xi, yi = poly[i]
    xj, yj = poly[j]
    if ((yi > py) != (yj > py)) and (
        px < (xj - xi) * (py - yi) / (yj - yi + 1e-300) + xi
    ):
      inside = not inside
    j = i
  return inside


def point_in_tri(p, a, b, c, eps=1e-7) -> bool:
  d1 = cross(a, b, p)
  d2 = cross(b, c, p)
  d3 = cross(c, a, p)
  neg = d1 < -eps or d2 < -eps or d3 < -eps
  pos = d1 > eps or d2 > eps or d3 > eps
  return not (neg and pos)


def segs_intersect_strict(a, b, c, d, eps=1e-7) -> bool:
  d1 = cross(a, b, c)
  d2 = cross(a, b, d)
  d3 = cross(c, d, a)
  d4 = cross(c, d, b)
  if ((d1 > eps and d2 < -eps) or (d1 < -eps and d2 > eps)) and (
      (d3 > eps and d4 < -eps) or (d3 < -eps and d4 > eps)
  ):
    return True
  return False


# ---------------------------------------------------------------------------
# Polygon with holes -> Ear-clipping triangulation
# ---------------------------------------------------------------------------

def merge_hole_into_outer(outer, hole):
  """Bridge a CW hole into a CCW outer loop using a clean mutually visible pair."""
  # Pick rightmost vertex of hole (largest x, then smallest y)
  hi = max(range(len(hole)), key=lambda i: (hole[i][0], -hole[i][1]))
  hp = hole[hi]
  # Sort candidate outer vertices by distance from hp
  n_out = len(outer)
  n_hole = len(hole)
  cands = sorted(range(n_out), key=lambda oi: dist2(hp, outer[oi]))
  for oi in cands:
    op = outer[oi]
    if dist2(hp, op) < 1e-9:
      continue
    # Check segment hp -> op doesn't cross any edge of outer or hole
    blocked = False
    for k in range(n_out):
      k2 = (k + 1) % n_out
      if k == oi or k2 == oi:
        continue
      if segs_intersect_strict(hp, op, outer[k], outer[k2]):
        blocked = True
        break
    if blocked:
      continue
    for k in range(n_hole):
      k2 = (k + 1) % n_hole
      if k == hi or k2 == hi:
        continue
      if segs_intersect_strict(hp, op, hole[k], hole[k2]):
        blocked = True
        break
    if blocked:
      continue
    # Check midpoint lies strictly inside outer and outside hole
    mid = ((hp[0] + op[0]) * 0.5, (hp[1] + op[1]) * 0.5)
    if not point_in_poly(mid, outer):
      continue
    if point_in_poly(mid, hole):
      continue
    # Splice hole into outer at oi
    hole_rot = hole[hi:] + hole[:hi] + [hole[hi]]
    return outer[: oi + 1] + hole_rot + [outer[oi]] + outer[oi + 1 :]
  # Fallback: pick nearest vertex without midpoint test
  oi = cands[0]
  hole_rot = hole[hi:] + hole[:hi] + [hole[hi]]
  return outer[: oi + 1] + hole_rot + [outer[oi]] + outer[oi + 1 :]


def ear_clip(poly_verts):
  """Ear-clip a CCW polygon (possibly with zero-width hole bridges).
  Returns list of (p0, p1, p2) triples (coordinates, CCW in math coords).
  Note: in image coords (Y down), CCW visual loop has negative shoelace area,
  so we normalize to positive shoelace area internally for ear test.
  """
  pts = list(poly_verts)
  # Remove consecutive duplicates
  cleaned = []
  for p in pts:
    if not cleaned or dist2(cleaned[-1], p) > 1e-9:
      cleaned.append(p)
  while len(cleaned) >= 2 and dist2(cleaned[0], cleaned[-1]) <= 1e-9:
    cleaned.pop()
  pts = cleaned
  if len(pts) < 3:
    return []
  flipped = False
  if poly_area2(pts) < 0:
    pts.reverse()
    flipped = True

  tris = []
  idx = list(range(len(pts)))
  guard = len(idx) * len(idx) + 200
  it = 0
  while len(idx) > 3 and it < guard:
    it += 1
    ear_found = False
    n = len(idx)
    # Prefer convex ears with good aspect ratio
    best_ear = None
    for i in range(n):
      ia = idx[(i - 1) % n]
      ib = idx[i]
      ic = idx[(i + 1) % n]
      a, b, c = pts[ia], pts[ib], pts[ic]
      cr = cross(a, b, c)
      if cr <= 1e-7:
        continue
      # Check no other vertex inside triangle (a, b, c)
      minx = min(a[0], b[0], c[0]) - 1e-6
      maxx = max(a[0], b[0], c[0]) + 1e-6
      miny = min(a[1], b[1], c[1]) - 1e-6
      maxy = max(a[1], b[1], c[1]) + 1e-6
      contains_other = False
      for j in range(n):
        ij = idx[j]
        if ij == ia or ij == ib or ij == ic:
          continue
        p = pts[ij]
        if p[0] < minx or p[0] > maxx or p[1] < miny or p[1] > maxy:
          continue
        if dist2(p, a) < 1e-9 or dist2(p, b) < 1e-9 or dist2(p, c) < 1e-9:
          continue
        if point_in_tri(p, a, b, c, eps=1e-6):
          contains_other = True
          break
      if contains_other:
        continue
      # Score by min angle / compactness (area / perimeter^2)
      per2 = dist2(a, b) + dist2(b, c) + dist2(c, a)
      score = cr / (per2 + 1e-9)
      if best_ear is None or score > best_ear[0]:
        best_ear = (score, i, a, b, c)
    if best_ear is not None:
      _, i, a, b, c = best_ear
      tris.append((a, b, c))
      idx.pop(i)
      ear_found = True
    if not ear_found:
      # Try removing collinear / degenerate vertex
      removed = False
      for i in range(n):
        ia = idx[(i - 1) % n]
        ib = idx[i]
        ic = idx[(i + 1) % n]
        if abs(cross(pts[ia], pts[ib], pts[ic])) <= 1e-5:
          idx.pop(i)
          removed = True
          break
      if not removed:
        # Force-clip sharpest positive corner as last resort
        for i in range(n):
          ia = idx[(i - 1) % n]
          ib = idx[i]
          ic = idx[(i + 1) % n]
          if cross(pts[ia], pts[ib], pts[ic]) > 0:
            tris.append((pts[ia], pts[ib], pts[ic]))
            idx.pop(i)
            removed = True
            break
      if not removed:
        break
  if len(idx) == 3:
    a, b, c = pts[idx[0]], pts[idx[1]], pts[idx[2]]
    if abs(cross(a, b, c)) > 1e-7:
      tris.append((a, b, c))
  if flipped:
    tris = [(a, c, b) for (a, b, c) in tris]
  return tris


# ---------------------------------------------------------------------------
# Dual-grid pixel boundary tracer
# ---------------------------------------------------------------------------

def trace_region_loops(mask_bool: np.ndarray, region_val: bool = True):
  """Trace exact closed boundary loops of a boolean mask on integer pixel corners.
  Each True pixel (x, y) covers [x, x+1] x [y, y+1].
  Boundary is oriented so interior is on the LEFT in standard math coords
  (in image coords Y-down: outer loop has positive shoelace area2 > 0,
  holes have negative shoelace area2 < 0).
  """
  H, W = mask_bool.shape
  m = mask_bool if region_val else ~mask_bool
  # Pad by 1 pixel of False around all sides
  p = np.zeros((H + 2, W + 2), dtype=np.bool_)
  p[1 : H + 1, 1 : W + 1] = m

  # Directed unit edges (u -> v) where interior is on the RIGHT in Y-down (positive area2):
  # Top edge of pixel (x, y): p[y+1,x+1]=True, p[y,x+1]=False -> (x, y) -> (x+1, y)
  # Bottom edge: p[y+1,x+1]=True, p[y+2,x+1]=False -> (x+1, y+1) -> (x, y+1)
  # Left edge: p[y+1,x+1]=True, p[y+1,x]=False -> (x, y+1) -> (x, y)
  # Right edge: p[y+1,x+1]=True, p[y+1,x+2]=False -> (x+1, y) -> (x+1, y+1)
  adj = {}

  def add_edge(u, v):
    adj.setdefault(u, []).append(v)

  # Vectorized boundary detection
  top = p[1 : H + 1, 1 : W + 1] & ~p[0:H, 1 : W + 1]
  ys, xs = np.where(top)
  for y, x in zip(ys.tolist(), xs.tolist()):
    add_edge((x, y), (x + 1, y))

  bot = p[1 : H + 1, 1 : W + 1] & ~p[2 : H + 2, 1 : W + 1]
  ys, xs = np.where(bot)
  for y, x in zip(ys.tolist(), xs.tolist()):
    add_edge((x + 1, y + 1), (x, y + 1))

  lft = p[1 : H + 1, 1 : W + 1] & ~p[1 : H + 1, 0:W]
  ys, xs = np.where(lft)
  for y, x in zip(ys.tolist(), xs.tolist()):
    add_edge((x, y + 1), (x, y))

  rgt = p[1 : H + 1, 1 : W + 1] & ~p[1 : H + 1, 2 : W + 2]
  ys, xs = np.where(rgt)
  for y, x in zip(ys.tolist(), xs.tolist()):
    add_edge((x + 1, y), (x + 1, y + 1))

  # Extract simple loops (at saddle vertices with out-degree 2, turn RIGHT to stay non-crossing)
  loops = []
  while adj:
    u0 = next(iter(adj))
    v0 = adj[u0].pop()
    if not adj[u0]:
      del adj[u0]
    loop = [u0]
    prev = u0
    cur = v0
    while cur != u0:
      loop.append(cur)
      nbrs = adj.get(cur)
      if not nbrs:
        break
      if len(nbrs) == 1:
        nxt = nbrs.pop()
      else:
        # Incoming dir d_in = (cur - prev). Pick tightest right turn in Y-down
        dx = cur[0] - prev[0]
        dy = cur[1] - prev[1]
        # Right turn in Y-down is (-dy, dx), straight is (dx, dy), left is (dy, -dx)
        pref = [(-dy, dx), (dx, dy), (dy, -dx)]
        chosen_idx = 0
        for pdx, pdy in pref:
          for k, cand in enumerate(nbrs):
            if cand[0] - cur[0] == pdx and cand[1] - cur[1] == pdy:
              chosen_idx = k
              break
          else:
            continue
          break
        nxt = nbrs.pop(chosen_idx)
      if not nbrs:
        del adj[cur]
      prev = cur
      cur = nxt
    if len(loop) >= 4:
      loops.append(loop)
  return loops


# ---------------------------------------------------------------------------
# Care Center static definitions (exact RE9 coordinates)
# ---------------------------------------------------------------------------

# 2 Permanent shutters matching RE9 barricades inside the kept Care Center areas.
# The Courtyard North Exit Gate shutter was removed with the Courtyard (M030_001_400).
SHUTTERS_DEF = [
    # 1F Front Entrance Barricade (b000 in ui2500_m030_001.gui at (796, 706))
    {"floor": "1F", "x0": 776.0, "y0": 706.0, "x1": 816.0, "y1": 706.0, "thickness": 8.0},
    # 2F Central Hall South Barricade (b002 in ui2500_m030_002.gui at (796, 606.5))
    {"floor": "2F", "x0": 776.0, "y0": 606.5, "x1": 818.0, "y1": 606.5, "thickness": 8.0},
]

# 7 Bidirectional Stairways = 14 paired IrStair transitions (exact RE9 treads!)
# Straight stair quad convention in collision.c:
#   q0--q1 is the entry edge (v = 0); q3--q2 is the exit/trigger edge (v = 1).
#   Player triggers transition when v >= 0.80 and moving along (q3 - q0).
STAIR_PAIRS_DEF = [
    # 1. Central Hall West Stair: 1F <-> 2F
    # Transitions happen on the north mezzanine landing (y=412..442):
    # 1F -> 2F walking WEST across x=732, 2F -> 1F walking EAST across x=738.
    {
        "a": {
            "key": "1F:central_w", "floor": "1F", "target": "2F",
            "quad": [(748, 412), (748, 442), (728, 442), (728, 412)],
            "exit": (731.0, 427.0), "exit_dir": (-1.0, 0.0), "treads": 10,
        },
        "b": {
            "key": "2F:central_w", "floor": "2F", "target": "1F",
            "quad": [(722, 412), (722, 442), (742, 442), (742, 412)],
            "exit": (739.0, 427.0), "exit_dir": (1.0, 0.0), "treads": 10,
        },
    },
    # 2. Central Hall East Stair: 1F <-> 2F
    # Mirror symmetric: 1F -> 2F walking EAST across x=860,
    # 2F -> 1F walking WEST across x=854.
    {
        "a": {
            "key": "1F:central_e", "floor": "1F", "target": "2F",
            "quad": [(844, 412), (844, 442), (864, 442), (864, 412)],
            "exit": (861.0, 427.0), "exit_dir": (1.0, 0.0), "treads": 10,
        },
        "b": {
            "key": "2F:central_e", "floor": "2F", "target": "1F",
            "quad": [(870, 412), (870, 442), (850, 442), (850, 412)],
            "exit": (853.0, 427.0), "exit_dir": (-1.0, 0.0), "treads": 10,
        },
    },
    # 3. NW Stairway (Lower): 1F <-> 2F
    # On the EAST flight (x=319.5..339.5): 1F -> 2F walking SOUTH across y=196,
    # 2F -> 1F walking NORTH across y=197. Both trigger lines sit in the
    # collision-clear overlap band between the 1F y=203 cap and the 2F south
    # flight barrier at y=190.5, leaving >=1.0u clearance beyond R=4.0.
    {
        "a": {
            "key": "1F:nw_up", "floor": "1F", "target": "2F",
            "quad": [(319.5, 172), (339.5, 172), (339.5, 202), (319.5, 202)],
            "exit": (329.5, 197.0), "exit_dir": (0.0, 1.0), "treads": 12,
        },
        "b": {
            "key": "2F:nw_down", "floor": "2F", "target": "1F",
            "quad": [(319.5, 213), (339.5, 213), (339.5, 193), (319.5, 193)],
            "exit": (329.5, 196.0), "exit_dir": (0.0, -1.0), "treads": 10,
        },
    },
    # 4. NW Stairway (Upper): 2F <-> 3F
    # On 2F the north landing east side (x=319.5..339.5) transitions SOUTH across
    # y=183 (north of the y=189 barrier); 3F transitions NORTH across y=184.
    # 3F quad spans y=178..208 (walkable top at y=178) for clean radius clearance.
    {
        "a": {
            "key": "2F:nw_up", "floor": "2F", "target": "3F",
            "quad": [(319.5, 175), (339.5, 175), (339.5, 185), (319.5, 185)],
            "exit": (329.5, 183.5), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "3F:nw_down", "floor": "3F", "target": "2F",
            "quad": [(319.5, 208), (339.5, 208), (339.5, 178), (319.5, 178)],
            "exit": (329.5, 183.0), "exit_dir": (0.0, -1.0), "treads": 10,
        },
    },
    # 5. SW Stairway: 1F <-> 2F
    # On the EAST flight (x=348..365) inside the overlap band between the 1F
    # flight and the 2F native y=684 wall: 1F -> 2F walking NORTH across
    # y=673.5, 2F -> 1F walking SOUTH across y=675.5.
    {
        "a": {
            "key": "1F:sw_up", "floor": "1F", "target": "2F",
            "quad": [(348, 693.5), (365, 693.5), (365, 668.5), (348, 668.5)],
            "exit": (356.5, 673.0), "exit_dir": (0.0, -1.0), "treads": 10,
        },
        "b": {
            "key": "2F:sw_down", "floor": "2F", "target": "1F",
            "quad": [(348, 655.5), (365, 655.5), (365, 680.5), (348, 680.5)],
            "exit": (356.5, 676.0), "exit_dir": (0.0, 1.0), "treads": 10,
        },
    },
    # 6. East Wing SE Stairway: 1F <-> 2F (centered x=1350.5)
    # 1F -> 2F walking SOUTH down the flight across y=564,
    # 2F -> 1F walking NORTH up the flight across y=558.
    {
        "a": {
            "key": "1F:east_se", "floor": "1F", "target": "2F",
            "quad": [(1341, 548), (1360, 548), (1360, 568), (1341, 568)],
            "exit": (1350.5, 565.0), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "2F:east_se", "floor": "2F", "target": "1F",
            "quad": [(1341, 574), (1360, 574), (1360, 554), (1341, 554)],
            "exit": (1350.5, 557.0), "exit_dir": (0.0, -1.0), "treads": 10,
        },
    },
    # 7. South / Rehabilitation Ward Stairway: 1F <-> 2F (y=825)
    # Overlap x=1002..1030, y=820..840: 1F -> 2F walking WEST across x=1014,
    # 2F -> 1F walking EAST across x=1018.
    {
        "a": {
            "key": "1F:south_rehab", "floor": "1F", "target": "2F",
            "quad": [(1030, 820), (1030, 840), (1010, 840), (1010, 820)],
            "exit": (1013.0, 830.0), "exit_dir": (-1.0, 0.0), "treads": 9,
        },
        "b": {
            "key": "2F:south_rehab", "floor": "2F", "target": "1F",
            "quad": [(1002, 820), (1002, 840), (1022, 840), (1022, 820)],
            "exit": (1019.0, 830.0), "exit_dir": (1.0, 0.0), "treads": 9,
        },
    },
]

# B <-> 1F elevator and 2F <-> 3F attic ladder portals were removed along with
# the Basement and the unreachable 3F rooms (only M030_003_010 remains on 3F).
PORTAL_PAIRS_DEF = []


# ---------------------------------------------------------------------------
# Walkable mask builder + real door & seam integration
# ---------------------------------------------------------------------------

def load_floor_masks(fl: str):
  """Load native 2x (3136x2070) RE9 fill and wall alpha masks for 0.5u precision."""
  fill_im = Image.open(os.path.join(ASSETS_FLOORS, f"floor_{fl}_fill.png")).convert("RGBA")
  wall_im = Image.open(os.path.join(ASSETS_FLOORS, f"floor_{fl}_walls.png")).convert("RGBA")
  fa = np.array(fill_im.split()[3], dtype=np.uint8)
  wa = np.array(wall_im.split()[3], dtype=np.uint8)
  # In-memory removal masks for Grace-inaccessible areas. Source PNGs on disk
  # are never modified. Coordinates below are in 1x (0.5x-world) pixels.
  if fl == "1F":
    # Remove the 1F Courtyard north of Central Hall's north Quartz door
    # (M030_001_400, y < 375 across x=675..925). Keep Central Hall (M030_001_410)
    # and its north door Gm01_071 at (~798, 377) intact and sealed.
    y1 = min(fa.shape[0], int(round(375.0 * 2.0)))
    x0 = max(0, int(round(675.0 * 2.0)))
    x1 = min(fa.shape[1], int(round(925.0 * 2.0)))
    fa[:y1, x0:x1] = 0
    wa[:y1, x0:x1] = 0
    # Remove the two orphaned Courtyard corridor stubs that survived pruning
    # above Central Hall 1F (NW x=706..776, y=375..404; NE x=819..887,
    # y=375..404). They belong to the removed M030_001_400 Courtyard. Clear
    # their exact L-shaped footprints so Central Hall 1F's north shoulder
    # (x=754.5..776, y=399..404) and Quartz-door bay stay untouched.
    for cx0, cy0, cx1, cy1 in (
        (706.0, 375.0, 776.0, 388.0),
        (706.0, 388.0, 736.0, 404.0),
        (819.0, 375.0, 887.0, 388.0),
        (858.5, 388.0, 887.0, 404.0),
    ):
      rx0 = max(0, int(round(cx0 * 2.0)))
      rx1 = min(fa.shape[1], int(round(cx1 * 2.0)))
      ry0 = max(0, int(round(cy0 * 2.0)))
      ry1 = min(fa.shape[0], int(round(cy1 * 2.0)))
      fa[ry0:ry1, rx0:rx1] = 0
      wa[ry0:ry1, rx0:rx1] = 0
  elif fl == "3F":
    # Keep ONLY section M030_003_010 (x=255..355, y <= 374, the NW stair
    # landing/vestibule north of the Lounge door). Remove all other 3F rooms.
    keep = np.zeros_like(fa, dtype=np.bool_)
    x0 = max(0, int(round(255.0 * 2.0)))
    x1 = min(fa.shape[1], int(round(355.0 * 2.0)))
    y1 = min(fa.shape[0], int(round(375.0 * 2.0)))
    keep[:y1, x0:x1] = True
    fa[~keep] = 0
    wa[~keep] = 0
  return fa, wa


def morph_close_box(mask: np.ndarray, r: int) -> np.ndarray:
  """Separable morphological closing with (2r+1)x(2r+1) square kernel.
  Fills ONLY the 2px dark groove inside RE9's 6px double-line walls without
  expanding the outer wall edges by even half a pixel."""
  d = mask.copy()
  for dx in range(1, r + 1):
    d[:, dx:] |= mask[:, :-dx]
    d[:, :-dx] |= mask[:, dx:]
  d2 = d.copy()
  for dy in range(1, r + 1):
    d2[dy:, :] |= d[:-dy, :]
    d2[:-dy, :] |= d[dy:, :]
  e = d2.copy()
  for dx in range(1, r + 1):
    e[:, dx:] &= d2[:, :-dx]
    e[:, :-dx] &= d2[:, dx:]
  e[:, :r] = False
  e[:, -r:] = False
  e2 = e.copy()
  for dy in range(1, r + 1):
    e2[dy:, :] &= e[:-dy, :]
    e2[:-dy, :] &= e[dy:, :]
  e2[:r, :] = False
  e2[-r:, :] = False
  return e2


def label_components(mask: np.ndarray):
  H, W = mask.shape
  comp = np.full((H, W), -1, dtype=np.int32)
  sizes = []
  cid = 0
  ys, xs = np.where(mask)
  for y, x in zip(ys.tolist(), xs.tolist()):
    if comp[y, x] >= 0:
      continue
    q = deque([(y, x)])
    comp[y, x] = cid
    cnt = 0
    while q:
      cy, cx = q.popleft()
      cnt += 1
      if cy > 0 and mask[cy - 1, cx] and comp[cy - 1, cx] < 0:
        comp[cy - 1, cx] = cid
        q.append((cy - 1, cx))
      if cy + 1 < H and mask[cy + 1, cx] and comp[cy + 1, cx] < 0:
        comp[cy + 1, cx] = cid
        q.append((cy + 1, cx))
      if cx > 0 and mask[cy, cx - 1] and comp[cy, cx - 1] < 0:
        comp[cy, cx - 1] = cid
        q.append((cy, cx - 1))
      if cx + 1 < W and mask[cy, cx + 1] and comp[cy, cx + 1] < 0:
        comp[cy, cx + 1] = cid
        q.append((cy, cx + 1))
    sizes.append(cnt)
    cid += 1
  return comp, sizes


def carve_rect_2x(mask: np.ndarray, fa: np.ndarray, x0_w: float, y0_w: float,
                  x1_w: float, y1_w: float, require_fill: bool = True):
  """Carve an axis-aligned world-coordinate rectangle on the native 2x grid."""
  H, W = mask.shape
  xa = max(2, min(W - 3, int(round(min(x0_w, x1_w) * 2.0))))
  xb = max(2, min(W - 3, int(round(max(x0_w, x1_w) * 2.0))))
  ya = max(2, min(H - 3, int(round(min(y0_w, y1_w) * 2.0))))
  yb = max(2, min(H - 3, int(round(max(y0_w, y1_w) * 2.0))))
  if require_fill:
    mask[ya : yb + 1, xa : xb + 1] |= (fa[ya : yb + 1, xa : xb + 1] > 8)
  else:
    mask[ya : yb + 1, xa : xb + 1] = True


def snap_door_to_wall_2x(wall_solid: np.ndarray, fa: np.ndarray,
                         wx: float, wy: float, orient_hint, is_double: bool,
                         allow_one_sided: bool = False):
  """Snap a door center (wx, wy) onto the exact centerline of its native-2x wall.
  Supports BOTH continuous double-line walls (e.g. 1F Filing Room) AND pre-gapped
  walls (e.g. Basement Holding Cells). Returns (orient, cx2, cy2, lo2, hi2, g0, g1)."""
  H2, W2 = wall_solid.shape
  cx2 = int(round(wx * 2.0))
  cy2 = int(round(wy * 2.0))

  def score_ori(ori):
    best_s = -1e9
    best_pos = None
    if ori == "H":
      for dy in range(-18, 19):
        y = cy2 + dy
        if not (12 <= y < H2 - 12):
          continue
        center_w = int(wall_solid[y, max(0, cx2 - 10) : min(W2, cx2 + 11)].sum())
        left_w = int(wall_solid[y, max(0, cx2 - 28) : max(0, cx2 - 10)].sum())
        right_w = int(wall_solid[y, min(W2, cx2 + 11) : min(W2, cx2 + 29)].sum())
        has_wall = (
            center_w >= 10
            or (left_w >= 5 and right_w >= 5)
            or (left_w >= 10 and center_w >= 2)
            or (right_w >= 10 and center_w >= 2)
        )
        if not has_wall:
          continue
        f_up = int((fa[y - 14 : y - 4, max(0, cx2 - 8) : min(W2, cx2 + 9)] > 40).sum())
        f_dn = int((fa[y + 5 : y + 15, max(0, cx2 - 8) : min(W2, cx2 + 9)] > 40).sum())
        if allow_one_sided:
          if f_up < 24 and f_dn < 24:
            continue
        elif f_up < 24 or f_dn < 24:
          continue
        s = (center_w * 2 + left_w + right_w) * 3 - abs(dy) * 5
        if s > best_s:
          best_s = s
          best_pos = y
    else:
      for dx in range(-18, 19):
        x = cx2 + dx
        if not (12 <= x < W2 - 12):
          continue
        center_w = int(wall_solid[max(0, cy2 - 10) : min(H2, cy2 + 11), x].sum())
        top_w = int(wall_solid[max(0, cy2 - 28) : max(0, cy2 - 10), x].sum())
        bot_w = int(wall_solid[min(H2, cy2 + 11) : min(H2, cy2 + 29), x].sum())
        has_wall = (
            center_w >= 10
            or (top_w >= 5 and bot_w >= 5)
            or (top_w >= 10 and center_w >= 2)
            or (bot_w >= 10 and center_w >= 2)
        )
        if not has_wall:
          continue
        f_lt = int((fa[max(0, cy2 - 8) : min(H2, cy2 + 9), x - 14 : x - 4] > 40).sum())
        f_rt = int((fa[max(0, cy2 - 8) : min(H2, cy2 + 9), x + 5 : x + 15] > 40).sum())
        if allow_one_sided:
          if f_lt < 24 and f_rt < 24:
            continue
        elif f_lt < 24 or f_rt < 24:
          continue
        s = (center_w * 2 + top_w + bot_w) * 3 - abs(dx) * 5
        if s > best_s:
          best_s = s
          best_pos = x
    return best_s, best_pos

  if orient_hint in ("H", "V"):
    ori = orient_hint
    s, pos = score_ori(ori)
  else:
    sh, ph = score_ori("H")
    sv, pv = score_ori("V")
    if sh >= sv:
      ori, s, pos = "H", sh, ph
    else:
      ori, s, pos = "V", sv, pv

  if pos is None:
    return None

  # Expand exact wall thickness band [lo, hi] around pos (at most 6px each side)
  if ori == "H":
    bx0, bx1 = max(0, cx2 - 26), min(W2, cx2 + 27)
    base_cnt = int(wall_solid[pos, bx0:bx1].sum())
    thresh = max(6, int(0.30 * base_cnt))
    lo = pos
    while lo > 0 and (pos - lo) < 6 and int(wall_solid[lo - 1, bx0:bx1].sum()) >= thresh:
      lo -= 1
    hi = pos
    while hi + 1 < H2 and (hi - pos) < 6 and int(wall_solid[hi + 1, bx0:bx1].sum()) >= thresh:
      hi += 1
    y_edge = (lo + hi + 1) // 2
    g0 = g1 = None
    if not wall_solid[y_edge, cx2]:
      xl = cx2
      while xl > max(0, cx2 - 34) and not wall_solid[lo : hi + 1, xl].any():
        xl -= 1
      xr = cx2
      while xr < min(W2 - 1, cx2 + 34) and not wall_solid[lo : hi + 1, xr].any():
        xr += 1
      if 16 <= (xr - xl - 1) <= 56:
        g0, g1 = xl + 1, xr
    return ("H", cx2, y_edge, lo, hi, g0, g1)
  else:
    by0, by1 = max(0, cy2 - 26), min(H2, cy2 + 27)
    base_cnt = int(wall_solid[by0:by1, pos].sum())
    thresh = max(6, int(0.30 * base_cnt))
    lo = pos
    while lo > 0 and (pos - lo) < 6 and int(wall_solid[by0:by1, lo - 1].sum()) >= thresh:
      lo -= 1
    hi = pos
    while hi + 1 < W2 and (hi - pos) < 6 and int(wall_solid[by0:by1, hi + 1].sum()) >= thresh:
      hi += 1
    x_edge = (lo + hi + 1) // 2
    g0 = g1 = None
    if not wall_solid[cy2, x_edge]:
      yt = cy2
      while yt > max(0, cy2 - 34) and not wall_solid[yt, lo : hi + 1].any():
        yt -= 1
      yb = cy2
      while yb < min(H2 - 1, cy2 + 34) and not wall_solid[yb, lo : hi + 1].any():
        yb += 1
      if 16 <= (yb - yt - 1) <= 56:
        g0, g1 = yt + 1, yb
    return ("V", x_edge, cy2, lo, hi, g0, g1)


# Additional verified RE9 doors visible in reference/in-game-map.mp4 and floor textures
# that live in separate chapter/environment scenes outside st30_*_gimmick_common.
EXTRA_RE9_DOORS = [
    # 1F
    {"floor": "1F", "name": "CentralHall_EastDouble", "x": 874.0, "y": 536.5, "orient": "V", "double": True},
    {"floor": "1F", "name": "EastWing_WaitingRoom", "x": 1002.5, "y": 536.5, "orient": "V"},
    {"floor": "1F", "name": "WaitingRoom_North", "x": 1128.0, "y": 486.5, "orient": "H"},
    {"floor": "1F", "name": "BloodLab_NW", "x": 1196.5, "y": 286.0, "orient": "V"},
    {"floor": "1F", "name": "BloodLab_NE", "x": 1248.5, "y": 374.0, "orient": "V"},
    {"floor": "1F", "name": "WaitingRoom_East", "x": 1180.5, "y": 546.5, "orient": "V"},
    {"floor": "1F", "name": "Parlor_North", "x": 649.4, "y": 433.1, "orient": "H"},
    {"floor": "1F", "name": "Medication_East", "x": 648.5, "y": 646.0, "orient": "V"},
    {"floor": "1F", "name": "Medication_West", "x": 588.5, "y": 646.5, "orient": "V"},
    {"floor": "1F", "name": "Medication_South", "x": 634.0, "y": 695.0, "orient": "H"},
    {"floor": "1F", "name": "Custodian_West", "x": 402.0, "y": 659.0, "orient": "V"},
    # RE9 GmDoubleDoorV3 parent GO 76 at (613.4, 351.6); double leaf span.
    {"floor": "1F", "name": "DiningRoom_South", "x": 613.4, "y": 351.6, "orient": "H", "double": True},
    {"floor": "1F", "name": "Garage_North", "x": 386.5, "y": 755.5, "orient": "H"},
    {"floor": "1F", "name": "EastElevator_1F", "x": 1020.5, "y": 659.0, "orient": "V"},
    # 1F Rehab Ward east boundary crash door (st30_009 go55 Gm01_039,
    # hinge (1351.4,817.97), yaw=-pi/2 -> center (1351.4,823.97)).
    {"floor": "1F", "name": "Gm01_039", "x": 1351.4, "y": 824.0, "orient": "V"},
    # 1F Rehab Ward SE side-room door (st30_008 go138 plain GmDoorV3,
    # hinge (1279.6,870.8), opens north along wall x~1279.5).
    {"floor": "1F", "name": "Rehab_SideRoom", "x": 1279.6, "y": 864.8, "orient": "V"},
    # 2F
    {"floor": "2F", "name": "CentralHall_East2F", "x": 904.5, "y": 558.0, "orient": "V"},
    # chap3_01 GmDoorV3 hinge positions + leaf direction:
    #   Room201 North go376 hinge (978.9,338.5), opens west -> center (972.9,338.5)
    #   Room201 South go430 hinge (978.8,372.9), opens west -> center (972.8,372.9)
    #   Room202 South go224 hinge (1083.3,372.8), opens west -> center (1077.3,372.8)
    {"floor": "2F", "name": "Room201_North", "x": 972.9, "y": 338.5, "orient": "H"},
    {"floor": "2F", "name": "Room201_South", "x": 972.8, "y": 372.9, "orient": "H"},
    {"floor": "2F", "name": "Room202_South", "x": 1077.3, "y": 372.8, "orient": "H"},
    # Additional chap3_01_gimmick_unique doors inside the kept 2F East wing:
    #   go751 switch door at pre-gapped north wall (1230,426.1), opens east.
    #   go697 crash door on vertical wall x~1271 (1270.9,507.6), opens north.
    #   go815 plain door on horizontal wall y~470 (1371,470.1), opens west.
    {"floor": "2F", "name": "Chap3Door_751", "x": 1236.0, "y": 426.1, "orient": "H"},
    {"floor": "2F", "name": "Chap3Door_697", "x": 1270.9, "y": 501.6, "orient": "V"},
    {"floor": "2F", "name": "Chap3Door_815", "x": 1365.0, "y": 470.1, "orient": "H"},
    {"floor": "2F", "name": "Conference_East", "x": 1144.0, "y": 589.5, "orient": "V"},
    {"floor": "2F", "name": "Conference_South", "x": 1111.0, "y": 634.5, "orient": "H"},
    # 3F rooms 020..120 (Lounge, Director's Office, Attic, Medical Supply, etc.)
    # are removed; only M030_003_010 and its south Lounge door remain on 3F.
]

# ---------------------------------------------------------------------------
# Initial RE9 Care Center door states (matching UI2500GuiBehavior.DoorIconStatus)
# ---------------------------------------------------------------------------
# RE9 map door colors:
#   DOOR_WHITE (0) = NeverOpened: normal unlocked door not yet opened
#   DOOR_RED   (1) = Locked: locked/blocked door (or inaccessible boundary)
#   DOOR_BLUE  (2) = Opened: already opened/passed through by Grace in chap3_01
#
# Every kept Care Center door is listed explicitly. RED entries are grounded in
# RE9's st30_*_gimmick_common*.scn.21 / chap3_01_gimmick_unique.scn.21 door and
# lock/key/switch components (app.GmLockV2, app.GmUseKeyItemV3, app.Gm02_016,
# app.Gm02_012 + app.GmWristTagAuthenticator, app.GmDoorCrash, app.GmSwitchV2,
# app.GmJackActionV2, app.GmWrench/Gm02_032, elevator Gm02_001, Quartz boundary)
# plus the two unreachable-area boundary doors. BLUE doors are the two doors on
# Grace's chap3_01 route from Room 203 -> 2F corridor/Nurses' Station -> 2F
# Central Hall east entrance (Gm01_042 and CentralHall_East2F).
INITIAL_DOOR_STATES = [
    # ---- 1F (floor_id=0) ----
    # Guard Office <-> Central Hall; plain GmDoorV3 with no lock components.
    ("1F", "Gm01_066", 750.0, 606.0, DOOR_WHITE,
     "1F Guard Office door; plain GmDoorV3, no lock/key/switch components"),
    # Central Hall north Quartz exit door: GmLockV2 + Gm02_016 (3 Quartz socket
    # placeholders in st30_005) and boundary of removed Courtyard.
    ("1F", "Gm01_071", 798.0, 377.0, DOOR_RED,
     "st30_005 GmLockV2+Gm02_016 Quartz lock; removed Courtyard boundary"),
    # West Wing keycard double doors: GmLockV2 + GmSwitchV2 + GmUseKeyItemV3.
    ("1F", "Gm08_016", 722.0, 536.0, DOOR_RED,
     "st30_005 West Wing keycard double door GmLockV2+GmUseKeyItemV3"),
    # 1F Elevator / Rehabilitation Ward south-east locked doors.
    # Gm08_022 at (867,659) is explicitly RED in reference sec_100.png
    # (Elevator west door). The remaining south/east Rehab doors are locked /
    # switch-or-jack operated (st30_007/008/009/010).
    ("1F", "Gm08_022", 1079.5, 766.5, DOOR_RED,
     "1F Elevator east / Rehabilitation Ward locked double door (st30_007)"),
    ("1F", "Gm08_022", 867.0, 659.0, DOOR_RED,
     "1F Elevator west door Gm08_022 explicitly RED in sec_100.png"),
    ("1F", "Gm08_023", 1121.0, 766.5, DOOR_RED,
     "1F Rehabilitation Ward locked double door (st30_007)"),
    ("1F", "Gm08_024", 1203.0, 895.0, DOOR_RED,
     "1F Rehabilitation Ward south GmJackActionV2+GmSwitchV2 double door (st30_008)"),
    ("1F", "Gm01_039", 1305.0, 803.0, DOOR_RED,
     "1F Rehabilitation Ward east GmDoorCrash locked door (st30_009)"),
    ("1F", "Gm01_076", 1085.0, 938.5, DOOR_RED,
     "1F Rehabilitation Ward south locked door (st30_010)"),
    # Medication Room doors: GmLockV2 + GmUseKeyItemV3 + GmSwitchV2.
    ("1F", "Gm01_074", 588.5, 646.5, DOOR_RED,
     "st30_013 Medication Room lock GmLockV2+GmUseKeyItemV3+GmSwitchV2"),
    # Security Manager's corridor door; plain GmDoorV3, no lock component.
    ("1F", "Gm01_073", 1497.0, 371.5, DOOR_WHITE,
     "1F Security Manager's Office corridor door; plain GmDoorV3"),
    # Parlor/Kitchen inner door: GmLockV2 + GmUseKeyItemV3 + GmSwitchV2.
    ("1F", "Gm01_091", 587.5, 587.5, DOOR_RED,
     "st30_030 Parlor intercom/lock door GmLockV2+GmUseKeyItemV3+GmSwitchV2"),
    # Kitchen inner door, no lock component.
    ("1F", "Gm01_050", 495.5, 545.5, DOOR_WHITE,
     "1F Kitchen inner door; plain GmDoorV3"),
    # Pantry Key door: st30_035 GmLockV2+GmUseKeyItemV3.
    ("1F", "Gm01_155", 377.5, 521.0, DOOR_RED,
     "Pantry Key door: st30_035 GmLockV2+GmUseKeyItemV3"),
    # Kitchen double doors / inner doors with no lock components.
    ("1F", "Gm08_005", 496.0, 449.0, DOOR_WHITE,
     "1F Kitchen double door; plain GmDoubleDoorV3"),
    ("1F", "Gm01_099", 439.0, 377.5, DOOR_WHITE,
     "1F Restroom entrance door; plain GmDoorV3"),
    # Restroom stalls Gm01_055: plain GmDoorV3 (no lock components).
    ("1F", "Gm01_055", 381.5, 316.0, DOOR_WHITE,
     "1F Restroom stall Gm01_055; plain GmDoorV3, no lock"),
    ("1F", "Gm01_055", 402.0, 316.0, DOOR_WHITE,
     "1F Restroom stall Gm01_055; plain GmDoorV3, no lock"),
    ("1F", "Gm01_055", 361.0, 316.0, DOOR_WHITE,
     "1F Restroom stall Gm01_055; plain GmDoorV3, no lock"),
    # Custodian's Office interior door; plain GmDoorV3.
    ("1F", "Gm01_066", 402.5, 659.0, DOOR_WHITE,
     "1F Custodian's Office interior door; plain GmDoorV3"),
    # Custodian's Office locked slide door: st30_038 Gm02_012
    # (GmLockV2+GmUseKeyItemV3+GmSwitchV2+GmWristTagAuthenticator).
    ("1F", "Gm16_004", 402.5, 574.0, DOOR_RED,
     "Custodian's Office: st30_038 Gm02_012 ID-wristband lock GmLocks/UseKey"),
    # Filing Room locked door: st30_041 GmLockV2+GmUseKeyItemV3+GmSwitchV2.
    ("1F", "Gm01_146", 490.5, 284.0, DOOR_RED,
     "Filing Room: st30_041 GmLockV2+GmUseKeyItemV3+GmSwitchV2"),
    # Dining Room doors: plain GmDoorV3.
    ("1F", "Gm01_116", 572.0, 213.0, DOOR_WHITE,
     "1F Dining Room door; plain GmDoorV3"),
    ("1F", "Gm01_117", 459.5, 224.5, DOOR_WHITE,
     "1F Filing/Dining corridor door; plain GmDoorV3"),
    # Cold Storage locked door: st30_045 GmLockV2+GmUseKeyItemV3.
    ("1F", "Gm01_090", 205.0, 259.5, DOOR_RED,
     "Cold Storage: st30_045 GmLockV2+GmUseKeyItemV3"),
    # Examination Room door: plain GmDoorV3, no lock.
    ("1F", "Gm01_111", 966.5, 392.5, DOOR_WHITE,
     "1F Examination Room door; plain GmDoorV3"),
    # East Wing Treatment Room locked/crash door (st30_058 GmSwitchV2+GmDoorCrash).
    ("1F", "Gm01_021", 1028.5, 301.0, DOOR_RED,
     "1F Treatment Room east locked door: st30_058 GmSwitchV2+GmDoorCrash"),
    # Blood Lab / Waiting Room corridor locked doors.
    ("1F", "Gm01_148", 1254.5, 434.5, DOOR_RED,
     "1F Blood Lab corridor: st30_060 GmLockV2+GmUseKeyItemV3+GmSwitchV2+GmDoorCrash"),
    ("1F", "Gm01_039", 1126.0, 604.0, DOOR_RED,
     "1F Closet/east corridor: st30_061 GmLockV2+GmUseKeyItemV3+GmSwitchV2+GmDoorCrash"),
    # Isolation Ward doors (ID Wristband Level 1/2/3 access).
    ("1F", "Gm01_154", 1364.5, 408.0, DOOR_RED,
     "1F Isolation Ward boundary door (st30_062); ID-wristband locked ward"),
    ("1F", "Gm16_014", 1351.0, 361.5, DOOR_RED,
     "1F Isolation Ward ID-Wristband slide door (st30_062 GmSlideDoorV2)"),
    ("1F", "Gm16_014", 1397.5, 239.5, DOOR_RED,
     "1F Isolation Ward ID-Wristband Level door (st30_062 GmSlideDoorV2)"),
    ("1F", "Gm16_014", 1433.5, 239.5, DOOR_RED,
     "1F Isolation Ward ID-Wristband Level door (st30_062 GmSlideDoorV2)"),
    # East Wing keycard double doors: st30_005 GmLockV2+Switch+GmUseKeyItemV3.
    ("1F", "CentralHall_EastDouble", 874.0, 536.5, DOOR_RED,
     "East Wing keycard double doors: st30_005 GmLockV2+GmUseKeyItemV3"),
    # East Wing Lobby <-> Waiting Room: st30_061 GmLockV2.
    ("1F", "EastWing_WaitingRoom", 1003.0, 536.5, DOOR_RED,
     "East Wing Lobby/Waiting Room: st30_061 GmLockV2"),
    # Waiting Room north corridor door: plain extra map door, no lock.
    ("1F", "WaitingRoom_North", 1128.0, 487.0, DOOR_WHITE,
     "1F Waiting Room north door; normal unlocked door"),
    # Blood Lab NW door: st30_058 GmSwitchV2+GmDoorCrash.
    ("1F", "BloodLab_NW", 1197.5, 286.0, DOOR_RED,
     "Blood Lab NW: st30_058 GmSwitchV2+GmDoorCrash lock door"),
    # Blood Lab NE / Isolation corridor: st30_059 GmLockV2+GmUseKeyItemV3+
    # GmWristTagAuthenticator (ID Wristband).
    ("1F", "BloodLab_NE", 1248.5, 374.0, DOOR_RED,
     "Blood Lab NE: st30_059 Gm02_012 GmLocks+UseKey+WristTagAuthenticator"),
    # Waiting Room east door: st30_060 GmSwitchV2+GmDoorCrash.
    ("1F", "WaitingRoom_East", 1180.5, 546.5, DOOR_RED,
     "Waiting Room east: st30_060 GmSwitchV2+GmDoorCrash lock door"),
    # Parlor north locked door: st30_030 GmLockV2 lock GO near (667,433).
    ("1F", "Parlor_North", 648.5, 433.0, DOOR_RED,
     "Parlor north: st30_030 GmLockV2 (lock GO at 667,433)"),
    # Medication Room east door: plain GmDoorV3 (the lock is on Gm01_074).
    ("1F", "Medication_East", 649.0, 646.0, DOOR_WHITE,
     "1F Medication Room east door; plain GmDoorV3"),
    # Medication Room south locked door: st30_013 GmLockV2+UseKey+Switch.
    ("1F", "Medication_South", 634.0, 695.5, DOOR_RED,
     "Medication Room south: st30_013 GmLockV2+GmUseKeyItemV3+GmSwitchV2"),
    # Dining Room south double door: plain GmDoubleDoorV3 (parent at 613.4,351.6).
    ("1F", "DiningRoom_South", 613.4, 351.5, DOOR_WHITE,
     "1F Dining Room south double door; no lock component"),
    # 1F Rehab Ward east boundary crash door (st30_009 go55 Gm01_039).
    ("1F", "Gm01_039", 1351.4, 824.0, DOOR_RED,
     "1F Rehab Ward east boundary GmDoorCrash door (st30_009 go55)"),
    # 1F Rehab Ward SE side-room inner door (st30_008 go138 plain GmDoorV3).
    ("1F", "Rehab_SideRoom", 1279.6, 864.8, DOOR_WHITE,
     "1F Rehab Ward SE side-room plain GmDoorV3 (st30_008 go138)"),
    # Garage north door: plain GmDoorV3.
    ("1F", "Garage_North", 386.5, 756.0, DOOR_WHITE,
     "1F Garage north door; plain GmDoorV3"),
    # East Elevator access door: st30_007_gimmick_unique Gm02_001 GmLockV2.
    ("1F", "EastElevator_1F", 1020.5, 659.0, DOOR_RED,
     "1F East Elevator access: st30_007 Gm02_001 GmLockV2"),
    # ---- 2F (floor_id=1) ----
    # Central Hall west / Gallery: st30_005 GmLockV2.
    ("2F", "Gm01_056", 706.0, 536.5, DOOR_RED,
     "2F Central Hall/Gallery: st30_005 GmLockV2"),
    # Chairman's Office/Gallery: st30_046 GmLockV2+GmUseKeyItemV3 lock GO.
    ("2F", "Gm01_081", 603.0, 459.0, DOOR_RED,
     "2F Chairman's Office: st30_046 GmLockV2+GmUseKeyItemV3"),
    # Bar & Lounge doors.
    ("2F", "Gm01_116", 506.0, 351.5, DOOR_WHITE,
     "2F Bar & Lounge door; plain GmDoorV3"),
    ("2F", "Gm01_098", 362.0, 331.0, DOOR_RED,
     "2F Kitchenette/Bar & Lounge: st30_050 GmLockV2"),
    ("2F", "Gm01_116", 419.0, 287.5, DOOR_WHITE,
     "2F Bar & Lounge inner door; plain GmDoorV3"),
    ("2F", "Gm01_117", 418.5, 495.5, DOOR_WHITE,
     "2F Records Room/Office door; plain GmDoorV3"),
    ("2F", "Gm08_006", 357.0, 547.0, DOOR_WHITE,
     "2F Office double door; plain GmDoubleDoorV3"),
    # Lead Researcher's Office / Conference locked one-way doors.
    ("2F", "Gm01_079", 1351.5, 659.5, DOOR_RED,
     "2F Lead Researcher's Office: st30_064 GmDoorCrash one-way lock"),
    ("2F", "Gm01_022", 1208.5, 623.0, DOOR_RED,
     "2F Lead Researcher's Office corridor: st30_064 GmDoorCrash+GmSwitchV2"),
    ("2F", "Gm01_080", 1257.0, 716.0, DOOR_WHITE,
     "2F Lead Researcher's Office inner door; plain GmDoorV3"),
    # Grace's chap3_01 route: Room 203 south door (Gm01_042) -> 2F corridor /
    # Nurses' Station -> 2F Central Hall east entrance (CentralHall_East2F).
    # Both have no lock component and were already passed/opened by Grace.
    ("2F", "Gm01_042", 1367.9, 267.8, DOOR_BLUE,
     "chap3_01 Room 203 south door opened by Grace (Gm01_042, plain GmDoorV3)"),
    ("2F", "CentralHall_East2F", 905.0, 558.0, DOOR_BLUE,
     "chap3_01 2F Central Hall east entrance opened by Grace (plain GmDoorV3)"),
    # Room 201/202 doors in chap3_01_gimmick_unique: directional crash locks /
    # GmLockV2+GmUseKeyItemV3 -> initially locked (RED).
    ("2F", "Room201_North", 972.9, 338.5, DOOR_RED,
     "chap3_01_gimmick_unique Room 201 north: GmDoorCrash one-way lock"),
    ("2F", "Room201_South", 972.8, 372.9, DOOR_RED,
     "chap3_01_gimmick_unique Room 201 south: GmLockV2+GmUseKeyItemV3"),
    ("2F", "Room202_South", 1077.3, 372.8, DOOR_RED,
     "chap3_01_gimmick_unique Room 202 south: GmDoorCrash one-way lock"),
    # 2F East wing chap3_01 doors (go751 switch, go697 crash, go815 plain).
    ("2F", "Chap3Door_751", 1236.0, 426.0, DOOR_RED,
     "chap3_01 go751 GmSwitchV2+GmMotionV2 switch-locked door"),
    ("2F", "Chap3Door_697", 1270.9, 501.6, DOOR_RED,
     "chap3_01 go697 GmDoorCrash one-way lock door"),
    ("2F", "Chap3Door_815", 1365.0, 470.0, DOOR_WHITE,
     "chap3_01 go815 plain GmDoorV3 door"),
    # Conference Room doors: normal unlocked interior doors.
    ("2F", "Conference_East", 1144.5, 589.5, DOOR_WHITE,
     "2F Conference Room east door; normal unlocked interior door"),
    ("2F", "Conference_South", 1111.0, 635.0, DOOR_WHITE,
     "2F Conference Room south door; normal unlocked interior door"),
    # ---- 3F (floor_id=2, only M030_003_010 remains) ----
    # South door of the NW staircase vestibule into the removed Lounge.
    # RE9 places a Gm08_004 double door at (287.9, 372.1) on this wall
    # (GmJackActionV2 node; the raw Gm01_086 door at 873,580 is in removed 3F).
    ("3F", "Gm08_004", 288.0, 371.5, DOOR_RED,
     "3F NW vestibule south Lounge boundary door at y~371 (Gm08_004); unreachable area seal"),
]


def initial_door_color(floor: str, name: str, cx: float, cy: float) -> int:
  """Return the initial IrDoorColor for a kept door from INITIAL_DOOR_STATES."""
  best = None
  for row in INITIAL_DOOR_STATES:
    if row[0] != floor or row[1] != name:
      continue
    d = math.hypot(row[2] - cx, row[3] - cy)
    if best is None or d < best[0]:
      best = (d, row)
  if best is None or best[0] > 15.0:
    raise RuntimeError(
        f"missing/ambiguous initial door state for {floor} {name} at ({cx:.1f},{cy:.1f})"
    )
  return best[1][4]


# Boundary doors sit on the edge of a removed area (only one side is walkable)
# but must remain in the map as sealed, colored door bars. They are emitted as
# normal IrDoor records with the wall opening clipped out of collision walls;
# they intentionally have no navmesh portal into the removed region.
BOUNDARY_SEALED_DOORS = [
    # 1F Central Hall north Quartz door (Gm01_071) -> removed Courtyard.
    ("1F", "Gm01_071", 804.0, 377.2),
    # 1F Rehab Ward east crash door (Gm01_039 go55) -> removed east sliver.
    ("1F", "Gm01_039", 1351.4, 824.0),
    # 3F NW staircase vestibule south Lounge door (Gm08_004 at y~371.5;
    # the raw Gm01_086 door at 873,580 belongs to a removed 3F room).
    ("3F", "Gm08_004", 287.9, 372.1),
]


def is_boundary_sealed_door(fl: str, name: str, wx: float, wy: float) -> bool:
  for bfloor, bname, bx, by in BOUNDARY_SEALED_DOORS:
    if fl == bfloor and name == bname and math.hypot(wx - bx, wy - by) < 12.0:
      return True
  return False


def clip_walls_for_boundary_doors(walls, boundary_doors):
  """Split/remove wall segments across a boundary door's opening in world coords."""
  out = []
  for x0, y0, x1, y1, wk in walls:
    segs = [(x0, y0, x1, y1)]
    for bd in boundary_doors:
      bx0 = min(bd["x0"], bd["x1"]) * 0.5
      bx1 = max(bd["x0"], bd["x1"]) * 0.5
      by0 = min(bd["y0"], bd["y1"]) * 0.5
      by1 = max(bd["y0"], bd["y1"]) * 0.5
      next_segs = []
      for sx0, sy0, sx1, sy1 in segs:
        if bd["orient"] == "H":
          if (abs(sy0 - by0) <= 7.5 and abs(sy1 - by1) <= 7.5 and
              min(sy0, sy1) <= max(by0, by1) + 7.0 and
              max(sy0, sy1) >= min(by0, by1) - 7.0):
            lo, hi = min(sx0, sx1), max(sx0, sx1)
            if abs(hi - lo) > 1e-4 and hi > bx0 and lo < bx1:
              if lo < bx0 - 1e-3:
                next_segs.append((lo, sy0, bx0, sy1))
              if hi > bx1 + 1e-3:
                next_segs.append((bx1, sy0, hi, sy1))
              continue
        else:
          if (abs(sx0 - bx0) <= 7.5 and abs(sx1 - bx1) <= 7.5 and
              min(sx0, sx1) <= max(bx0, bx1) + 7.0 and
              max(sx0, sx1) >= min(bx0, bx1) - 7.0):
            lo, hi = min(sy0, sy1), max(sy0, sy1)
            if abs(hi - lo) > 1e-4 and hi > by0 and lo < by1:
              if lo < by0 - 1e-3:
                next_segs.append((sx0, lo, sx1, by0))
              if hi > by1 + 1e-3:
                next_segs.append((sx0, by1, sx1, hi))
              continue
        next_segs.append((sx0, sy0, sx1, sy1))
      segs = next_segs
    for sx0, sy0, sx1, sy1 in segs:
      if abs(sx1 - sx0) > 1e-3 or abs(sy1 - sy0) > 1e-3:
        out.append((sx0, sy0, sx1, sy1, wk))
  return out

# Explicit, audited doorless archways, stair thresholds, ramps, and crawl-tunnels
# verified directly against floor_{B,1F,2F,3F}_walls.png (replaces blind MST carving
# so solid walls are NEVER breached!). Each tuple is (x0, y0, x1, y1, require_fill).
OPEN_ARCHWAYS_DEF = {
    "B": [
        # Open steps east of Furnace_WestSlide into Furnace
        (638.0, 614.0, 644.0, 638.0, True),
        # Open archway north of Boiler Room into north storage room
        (934.0, 534.0, 956.0, 541.0, True),
        # Wide stairs between Furnace and Circular Room
        (670.0, 694.0, 698.0, 702.0, True),
        # Lift alcove NW of Circular Room
        (638.0, 708.0, 655.0, 715.0, True),
        # Crawlspace alcove NE of Circular Room
        (712.0, 718.0, 728.0, 732.0, True),
        # East ramp entrance into inner Circular Tank
        (704.0, 768.0, 716.0, 784.0, True),
        # West crawl-tunnel south opening into Collection corridor
        (600.0, 794.0, 624.0, 802.0, True),
        # Processing south vestibule openings (east & west)
        (476.0, 892.0, 482.0, 910.0, True),
        (446.0, 892.0, 453.0, 910.0, True),
        # Processing vat north conveyor-drop recess
        (366.0, 827.0, 384.0, 836.0, True),
        # Workshop north crawl-tunnel east & west openings
        (506.0, 441.0, 524.0, 449.0, True),
        (380.0, 462.0, 396.0, 470.0, True),
        # Mid-south crawl-tunnel west & east openings
        (438.0, 804.0, 447.0, 822.0, True),
        (526.0, 866.0, 542.0, 875.0, True),
        # Bottom crawl-tunnel west & east legs
        (504.0, 922.0, 524.0, 931.0, True),
        (598.0, 922.0, 618.0, 931.0, True),
    ],
    "1F": [
        # Central Hall 1F north-south grand archway
        (760.0, 550.0, 834.0, 558.0, True),
        # East Wing sloped corridor/ramp left of Blood Lab. Carve the full corridor
        # width through both ramp-threshold bands so its north end opens into the
        # y~296..304 hallway and its south end opens into the y~406..416 hallway,
        # while keeping the x~1114 and x~1139 side walls intact and flush.
        (1114.0, 302.5, 1139.0, 327.0, False),
        (1114.0, 390.0, 1139.0, 411.0, False),
        # Security Manager's Office south room doorway
        (1482.0, 433.0, 1502.0, 440.0, True),
        # SE Stairway 1F bottom flight entry (flush between stair shaft side
        # walls x=1339.5..1362.5; don't cut the left wall itself).
        (1339.5, 598.0, 1362.0, 608.0, True),
        # South Rehab stair landing entry on 1F (keep inside fill so no floating outer wall!)
        (1004.0, 814.0, 1058.0, 836.0, True),
        # Central Hall 1F north mezzanine landings (overlap 2F stair transitions)
        (712.0, 412.0, 748.0, 442.0, False),
        (846.0, 412.0, 882.0, 442.0, False),
        # South Rehab stair overlapping horizontal flight (x=1002..1030, y=820..840)
        (1002.0, 820.0, 1030.0, 840.0, False),
    ],
    "2F": [
        # NW Stairway 2F south landing into Kitchenette hallway
        (316.0, 266.0, 338.0, 275.0, True),
        # SE Stairway 2F flight landing into Lead Researcher's corridor
        # (flush between stair shaft side walls x=1339.5..1362.5).
        (1339.5, 598.0, 1362.0, 608.0, True),
        # South Rehab stair landing entry on 2F (keep inside fill so no floating outer wall!)
        (966.0, 814.0, 1024.0, 836.0, True),
        # Central Hall 2F north mezzanine landings (overlap 1F stair transitions)
        (712.0, 412.0, 748.0, 442.0, False),
        (846.0, 412.0, 882.0, 442.0, False),
        # South Rehab stair overlapping horizontal flight (x=1002..1030, y=820..840)
        (1002.0, 820.0, 1030.0, 840.0, False),
    ],
    "3F": [],
}


def build_floor_walk_and_doors(fl: str, fid: int, raw_doors: list):
  fa, wa = load_floor_masks(fl)
  H2, W2 = fa.shape

  # 1. Native-2x crisp architectural wall mask:
  # Threshold wa >= 100 (keeps all solid double-line & single-line internal walls;
  # automatically ignores Floor B low-alpha dashed underpass lines over floors!).
  # Close by r=2 (1.0u) to fill ONLY the 2px dark groove inside double-line walls.
  wall_px = wa >= 100
  wall_solid = morph_close_box(wall_px, 2)
  walk = (fa > 40) & (~wall_solid)

  # 2. Open explicit verified archways, ramps, and stair thresholds (NO blind MST!)
  for x0, y0, x1, y1, req_fill in OPEN_ARCHWAYS_DEF.get(fl, []):
    carve_rect_2x(walk, fa, x0, y0, x1, y1, require_fill=req_fill)

  # Ensure stair flights & portal zones are cleanly walkable inside their exact footprints
  for sp in STAIR_PAIRS_DEF:
    for side in (sp["a"], sp["b"]):
      if side["floor"] != fl:
        continue
      qs = side["quad"]
      xs = [p[0] for p in qs]
      ys = [p[1] for p in qs]
      xa = max(2, min(W2 - 3, int(round((min(xs) + 1.0) * 2.0))))
      xb = max(2, min(W2 - 3, int(round((max(xs) - 1.0) * 2.0))))
      ya = max(2, min(H2 - 3, int(round((min(ys) + 1.0) * 2.0))))
      yb = max(2, min(H2 - 3, int(round((max(ys) - 1.0) * 2.0))))
      # Carve the interior stair flight, but trim protruding rows beyond the
      # real floor fill at either end so no jagged external tab is created.
      # Interior fill gaps (e.g. 1F SW stair tread band) remain bridged.
      row_has_fill = (fa[ya : yb + 1, xa : xb + 1] > 40).any(axis=1)
      idx = np.where(row_has_fill)[0]
      if len(idx) == 0:
        continue
      ya2 = ya + int(idx[0])
      yb2 = ya + int(idx[-1])
      walk[ya2 : yb2 + 1, xa : xb + 1] = True

  if fl == "3F":
    # Clean NW stair top cap: align the stair shaft top at y=178 (matching the
    # 3F quad's y=178 top) flush with the corridor side walls x=319..341 so the
    # upper NW stair shares a collision-clear overlap band with the 2F north
    # landing for R=4.0 in both directions.
    walk[170 * 2 : 188 * 2, 312 * 2 : 346 * 2] = False
    walk[178 * 2 : 189 * 2, 319 * 2 : 341 * 2] = True

  if fl == "1F":
    # 1F NW stair flight bottom cap: extend the shaft flush with the stairwell
    # side walls x=319..341 to the native wall line at y=203 so the y=196
    # 1F->2F trigger clears the cap by >R+1.0u.
    walk[196 * 2 : 204 * 2, 316 * 2 : 344 * 2] = False
    walk[196 * 2 : 203 * 2, 319 * 2 : 341 * 2] = True
    # SE stair bottom cap: clip stray fill row beyond the shaft side walls.
    walk[608 * 2 : 615 * 2, 1335 * 2 : 1368 * 2] = False
    walk[608 * 2 : 613 * 2, 2679:2725] = True
    # SW stair flight: align the carved shaft to x=348..370, open the y669..671
    # threshold, and bridge the empty stair-tread band flush to the lip.
    walk[668 * 2 : 680 * 2, 344 * 2 : 374 * 2] = False
    walk[668 * 2 : 693 * 2, 348 * 2 : 370 * 2] = True

  # Solid 2F NW stairway barrier on the east side at y=189.0..190.5 (north face
  # at y=189.0), sealing the 2F north landing (y<=189.0) from the 2F east
  # flight (y>=190.5) used by the 1F <-> 2F transition. This position leaves a
  # clean collision-clear overlap band with the 3F y=178 top cap (2F north
  # landing y<=185.0 vs 3F stair y>=182.0) for the 2F <-> 3F stair.
  if fl == "2F":
    # Clean NW stair landing/flight shaft: clip both to the side walls
    # x=319..341, preserve the separating wall at y=189.0..190.5, and start
    # the lower flight flush at y=190.5.
    walk[184 * 2 : 191 * 2, 314 * 2 : 344 * 2] = False
    walk[184 * 2 : 189 * 2, 319 * 2 : 341 * 2] = True
    walk[189 * 2 + 1 : 191 * 2, 319 * 2 : 341 * 2] = True
    # Straighten the two square north mezzanine landings above Central Hall
    # 2F into clean rectangles (x=708..750.5 and x=844..885, y=412..444) so the
    # inner collision walls match the straight custom/RE9 wall lines instead
    # of the 1px fill-fade corner steps.
    walk[411 * 2 : 412 * 2, 747 * 2 : 751 * 2] = False
    walk[444 * 2 : 445 * 2, 747 * 2 : 751 * 2] = False
    walk[411 * 2 : 412 * 2, 844 * 2 : 847 * 2] = False
    walk[444 * 2 : 445 * 2, 844 * 2 : 847 * 2] = False
    # SW stair bottom: clip to x=348..370 and end flush at the native y=684
    # wall line so the 2F->1F y=675.5 trigger clears the cap by >R+1.0u.
    walk[672 * 2 : 684 * 2, 344 * 2 : 374 * 2] = False
    walk[672 * 2 : 684 * 2, 348 * 2 : 370 * 2] = True

  for pp in PORTAL_PAIRS_DEF:
    for side in (pp["a"], pp["b"]):
      if side["floor"] != fl:
        continue
      px, py = float(side["x"]), float(side["y"])
      carve_rect_2x(walk, fa, px - 5.0, py - 5.0, px + 5.0, py + 5.0, require_fill=True)

  # Shutter exclusion zones (in world coords)
  shutter_rects = []
  for sh in SHUTTERS_DEF:
    if sh["floor"] != fl:
      continue
    x0, y0, x1, y1 = float(sh["x0"]), float(sh["y0"]), float(sh["x1"]), float(sh["y1"])
    shutter_rects.append((min(x0, x1) - 10.0, min(y0, y1) - 10.0,
                          max(x0, x1) + 10.0, max(y0, y1) + 10.0))

  def near_shutter(wx, wy):
    for sx0, sy0, sx1, sy1 in shutter_rects:
      if sx0 <= wx <= sx1 and sy0 <= wy <= sy1:
        return True
    return False

  # 3. Collect and snap every real RE9 door (scene extract + EXTRA_RE9_DOORS,
  # including all 3 official 1F Restroom toilet stall doors Gm01_055!).
  merged_raw = []
  for d in raw_doors:
    if d["floor"] != fl:
      continue
    entry = dict(d)
    is_dbl = any("Double" in c for c in entry.get("comps", []))
    if not is_dbl and "yaw" in entry:
      yaw = float(entry["yaw"])
      entry["x"] = float(entry["x"]) + 6.0 * math.cos(yaw)
      entry["y"] = float(entry["y"]) - 6.0 * math.sin(yaw)
    merged_raw.append(entry)
  for ed in EXTRA_RE9_DOORS:
    if ed["floor"] != fl:
      continue
    matched_existing = False
    for d in merged_raw:
      if math.hypot(d["x"] - ed["x"], d["y"] - ed["y"]) < 10.0:
        d["force_orient"] = ed["orient"]
        # Keep the exact RE9 hinge+yaw derived center from raw_doors; EXTRA
        # entries only annotate names/orientation/explicit missing doors.
        if ed.get("double"):
          d["double"] = True
        matched_existing = True
    if not matched_existing:
      merged_raw.append({
          "floor": fl, "name": ed["name"], "x": ed["x"], "y": ed["y"],
          "comps": ["app.GmDoubleDoorV3"] if ed.get("double") else ["app.GmDoorV3"],
          "force_orient": ed["orient"],
      })

  # Snap each door to its exact native-2x wall centerline & carve ONLY the narrow wall throat!
  candidate_doors = []
  boundary_doors = []
  for d in merged_raw:
    wx, wy = float(d["x"]), float(d["y"])
    if not (20.0 <= wx < WORLD_W - 20.0 and 20.0 <= wy < WORLD_H - 20.0):
      continue
    if near_shutter(wx, wy):
      continue
    is_double = any("Double" in c for c in d.get("comps", [])) or d.get("double", False)
    is_bnd = is_boundary_sealed_door(fl, d["name"] or f"{fl}_door", wx, wy)
    snapped = snap_door_to_wall_2x(
        wall_solid, fa, wx, wy, d.get("force_orient"), is_double,
        allow_one_sided=is_bnd,
    )
    if snapped is None:
      continue
    ori, p1, p2, lo, hi, g0, g1 = snapped

    # Compute exact doorway span [t0, t1] in 2x pixels:
    # - Pre-gapped walls use the detected gap [g0, g1] (widened minimally to >= 22px = 11u)
    # - Continuous double-line walls use crisp 24px (12u) for single, 38px (19u) for double,
    #   clamped cleanly inside perpendicular walls so adjacent divider walls (like 1F Restroom stalls!) stay intact!
    target_half = 19 if is_double else 12
    min_span = 22  # 11.0u >= 2*IR_PLAYER_RADIUS + 3.0u clearance
    if ori == "H":
      cx2, y_edge = int(round(p1)), int(p2)
      # Find perpendicular wall limits just above & below the wall band (y=lo-5 and y=hi+5)
      lim_l = max(2, cx2 - target_half - 10)
      lim_r = min(W2 - 3, cx2 + target_half + 10)
      for xl in range(cx2, lim_l - 1, -1):
        if wall_solid[max(0, lo - 6) : max(1, lo - 1), xl].any() or wall_solid[min(H2 - 1, hi + 2) : min(H2, hi + 7), xl].any():
          lim_l = xl + 2
          break
      for xr in range(cx2, lim_r + 1):
        if wall_solid[max(0, lo - 6) : max(1, lo - 1), xr].any() or wall_solid[min(H2 - 1, hi + 2) : min(H2, hi + 7), xr].any():
          lim_r = xr - 1
          break
      if g0 is not None and g1 is not None:
        t0, t1 = g0, g1
      else:
        t0, t1 = cx2 - target_half, cx2 + target_half
      t0 = max(t0, lim_l)
      t1 = min(t1, lim_r)
      if t1 - t0 < min_span:
        mid = (t0 + t1) // 2
        t0 = max(lim_l, mid - min_span // 2)
        t1 = min(lim_r, t0 + min_span)
        t0 = max(lim_l, t1 - min_span)
      if t1 - t0 < min_span:
        # Tight perpendicular jambs clamped the span below the minimum playable
        # doorway width; expand symmetrically to >=11.0u so Grace fits cleanly.
        mid = (t0 + t1) // 2
        t0 = max(2, mid - min_span // 2)
        t1 = min(W2 - 2, t0 + min_span)
        t0 = max(2, t1 - min_span)
      if t1 - t0 < 18:
        continue
      if is_bnd:
        boundary_doors.append({
            "name": d["name"] or f"{fl}_door", "orient": "H",
            "x0": t0, "y0": y_edge, "x1": t1, "y1": y_edge,
            "cx": (t0 + t1) // 2, "cy": y_edge, "double": is_double,
        })
        continue
      # Carve ONLY the narrow wall thickness [lo - 1 .. hi + 1] across [t0 .. t1)!
      walk[max(1, lo - 1) : min(H2 - 1, hi + 2), t0:t1] = True
      candidate_doors.append({
          "name": d["name"] or f"{fl}_door",
          "orient": "H", "x0": t0, "y0": y_edge, "x1": t1, "y1": y_edge,
          "cx": (t0 + t1) // 2, "cy": y_edge, "double": is_double,
      })
    else:
      x_edge, cy2 = int(p1), int(round(p2))
      lim_t = max(2, cy2 - target_half - 10)
      lim_b = min(H2 - 3, cy2 + target_half + 10)
      for yt in range(cy2, lim_t - 1, -1):
        if wall_solid[yt, max(0, lo - 6) : max(1, lo - 1)].any() or wall_solid[yt, min(W2 - 1, hi + 2) : min(W2, hi + 7)].any():
          lim_t = yt + 2
          break
      for yb in range(cy2, lim_b + 1):
        if wall_solid[yb, max(0, lo - 6) : max(1, lo - 1)].any() or wall_solid[yb, min(W2 - 1, hi + 2) : min(W2, hi + 7)].any():
          lim_b = yb - 1
          break
      if g0 is not None and g1 is not None:
        t0, t1 = g0, g1
      else:
        t0, t1 = cy2 - target_half, cy2 + target_half
      t0 = max(t0, lim_t)
      t1 = min(t1, lim_b)
      if t1 - t0 < min_span:
        mid = (t0 + t1) // 2
        t0 = max(lim_t, mid - min_span // 2)
        t1 = min(lim_b, t0 + min_span)
        t0 = max(lim_t, t1 - min_span)
      if t1 - t0 < min_span:
        # See H-orientation fallback above: preserve >=11.0u doorway clearance.
        mid = (t0 + t1) // 2
        t0 = max(2, mid - min_span // 2)
        t1 = min(H2 - 2, t0 + min_span)
        t0 = max(2, t1 - min_span)
      if t1 - t0 < 18:
        continue
      if is_bnd:
        boundary_doors.append({
            "name": d["name"] or f"{fl}_door", "orient": "V",
            "x0": x_edge, "y0": t0, "x1": x_edge, "y1": t1,
            "cx": x_edge, "cy": (t0 + t1) // 2, "double": is_double,
        })
        continue
      walk[t0:t1, max(1, lo - 1) : min(W2 - 1, hi + 2)] = True
      candidate_doors.append({
          "name": d["name"] or f"{fl}_door",
          "orient": "V", "x0": x_edge, "y0": t0, "x1": x_edge, "y1": t1,
          "cx": x_edge, "cy": (t0 + t1) // 2, "double": is_double,
      })

  # 4. Seal shutters & dead-end exterior exit stubs cleanly
  if fl == "1F":
    walk[705 * 2 :, 765 * 2 : 830 * 2] = False
    walk[: 136 * 2, 765 * 2 : 830 * 2] = False
  for sh in SHUTTERS_DEF:
    if sh["floor"] != fl:
      continue
    x0, y0, x1, y1 = int(round(sh["x0"] * 2)), int(round(sh["y0"] * 2)), int(round(sh["x1"] * 2)), int(round(sh["y1"] * 2))
    if abs(y1 - y0) <= abs(x1 - x0):
      walk[max(0, y0 - 4) : min(H2, y0 + 5), max(0, min(x0, x1) - 8) : min(W2, max(x0, x1) + 9)] = False
    else:
      walk[max(0, min(y0, y1) - 8) : min(H2, max(y0, y1) + 9), max(0, x0 - 4) : min(W2, x0 + 5)] = False

  # 5. Drop ONLY tiny isolated noise speckles (< 400 2x-px = 100 sq u; keeps all real small rooms/stalls!)
  # and ONLY single-pixel interior dust (< 20 2x-px = 5 sq u; preserves ALL internal walls & pillars!).
  comp, sizes = label_components(walk)
  keep_mask = np.zeros_like(walk)
  for cid, s in enumerate(sizes):
    if s >= 400:
      keep_mask |= (comp == cid)
  walk = keep_mask

  hcomp, hsizes = label_components(~walk)
  bg_id = int(hcomp[0, 0])
  for cid, s in enumerate(hsizes):
    if cid == bg_id:
      continue
    if s < 20:
      walk |= (hcomp == cid)
    elif fl == "B" and s < 120:
      # On Floor B, filter out tiny isolated dashed crawl-tunnel overlay dashes
      # passing over the Collection corridor (x=540..635, y=800..895)
      ys_h, xs_h = np.where(hcomp == cid)
      hx0, hx1 = xs_h.min() * 0.5, xs_h.max() * 0.5
      hy0, hy1 = ys_h.min() * 0.5, ys_h.max() * 0.5
      if 540.0 <= hx0 and hx1 <= 635.0 and 800.0 <= hy0 and hy1 <= 895.0 and max(hx1 - hx0, hy1 - hy0) <= 14.0:
        walk |= (hcomp == cid)

  # 6. Validate clean editable IrDoors on the native-2x grid:
  # Exact span across walk, touching ~walk on both ends, clear approach on both sides!
  clean_doors = []
  for cd in candidate_doors:
    ori = cd["orient"]
    if ori == "V":
      x_edge = cd["x0"]
      ym = cd["cy"]
      if not (walk[ym, x_edge - 1] and walk[ym, x_edge]):
        continue
      max_half = 36 if cd.get("double") else 28
      y0 = ym
      while y0 > 2 and walk[y0 - 1, x_edge - 1] and walk[y0 - 1, x_edge] and (ym - y0) < max_half:
        y0 -= 1
      y1 = ym
      while y1 < H2 - 3 and walk[y1 + 1, x_edge - 1] and walk[y1 + 1, x_edge] and (y1 - ym) < max_half:
        y1 += 1
      span = (y1 + 1) - y0
      if span < 18 or span > 64:
        continue
      # Must terminate at wall on both ends
      if (walk[y0 - 1, x_edge - 1] and walk[y0 - 1, x_edge]) or (walk[y1 + 1, x_edge - 1] and walk[y1 + 1, x_edge]):
        continue
      cy = (y0 + y1 + 1) // 2
      ok_l = bool(np.all(walk[cy - 4 : cy + 5, max(0, x_edge - 16) : max(0, x_edge - 4)]))
      ok_r = bool(np.all(walk[cy - 4 : cy + 5, min(W2, x_edge + 4) : min(W2, x_edge + 16)]))
      if not (ok_l and ok_r):
        continue
      if any(abs(d["cx"] - x_edge) < 24 and abs(d["cy"] - cy) < 24 for d in clean_doors):
        continue
      clean_doors.append({
          "name": cd["name"], "orient": "V", "cx": x_edge, "cy": cy,
          "x0": x_edge, "y0": y0, "x1": x_edge, "y1": y1 + 1,
          "double": cd.get("double", False),
      })
    else:
      y_edge = cd["y0"]
      xm = cd["cx"]
      if not (walk[y_edge - 1, xm] and walk[y_edge, xm]):
        continue
      max_half = 36 if cd.get("double") else 28
      x0 = xm
      while x0 > 2 and walk[y_edge - 1, x0 - 1] and walk[y_edge, x0 - 1] and (xm - x0) < max_half:
        x0 -= 1
      x1 = xm
      while x1 < W2 - 3 and walk[y_edge - 1, x1 + 1] and walk[y_edge, x1 + 1] and (x1 - xm) < max_half:
        x1 += 1
      span = (x1 + 1) - x0
      if span < 18 or span > 64:
        continue
      if (walk[y_edge - 1, x0 - 1] and walk[y_edge, x0 - 1]) or (walk[y_edge - 1, x1 + 1] and walk[y_edge, x1 + 1]):
        continue
      cx = (x0 + x1 + 1) // 2
      ok_u = bool(np.all(walk[max(0, y_edge - 16) : max(0, y_edge - 4), cx - 4 : cx + 5]))
      ok_d = bool(np.all(walk[min(H2, y_edge + 4) : min(H2, y_edge + 16), cx - 4 : cx + 5]))
      if not (ok_u and ok_d):
        continue
      if any(abs(d["cx"] - cx) < 24 and abs(d["cy"] - y_edge) < 24 for d in clean_doors):
        continue
      clean_doors.append({
          "name": cd["name"], "orient": "H", "cx": cx, "cy": y_edge,
          "x0": x0, "y0": y_edge, "x1": x1 + 1, "y1": y_edge,
          "double": cd.get("double", False),
      })

  return walk, clean_doors, boundary_doors


# ---------------------------------------------------------------------------
# Room-split polygonizer (zero-width door cuts -> watertight walls & navmesh!)
# ---------------------------------------------------------------------------

def partition_walk_into_rooms(walk: np.ndarray, clean_doors: list):
  """Flood-fill `walk` using 0-width barrier edges along `clean_doors`.
  If any door has the SAME room_id on both sides (due to a hallway loop),
  drop it from clean_doors? Better: split the loop with a clean 0-width
  OPEN chord, or keep only doors that cleanly separate two rooms after
  adding loop-breaking OPEN chords!
  """
  H, W = walk.shape
  # Barriers:
  #   block_r[y, x] = True blocks moving between (y, x) and (y, x+1) -> vertical edge at X = x+1
  #   block_d[y, x] = True blocks moving between (y, x) and (y+1, x) -> horizontal edge at Y = y+1
  block_r = np.zeros((H, W), dtype=np.bool_)
  block_d = np.zeros((H, W), dtype=np.bool_)

  for d in clean_doors:
    if d["orient"] == "V":
      x = d["x0"]
      for y in range(d["y0"], d["y1"]):
        block_r[y, x - 1] = True
    else:
      y = d["y0"]
      for x in range(d["x0"], d["x1"]):
        block_d[y - 1, x] = True

  def flood_rooms():
    rid = np.full((H, W), -1, dtype=np.int32)
    cur_id = 0
    ys, xs = np.where(walk)
    for y, x in zip(ys.tolist(), xs.tolist()):
      if rid[y, x] >= 0:
        continue
      q = deque([(y, x)])
      rid[y, x] = cur_id
      while q:
        cy, cx = q.popleft()
        if cy > 0 and walk[cy - 1, cx] and not block_d[cy - 1, cx] and rid[cy - 1, cx] < 0:
          rid[cy - 1, cx] = cur_id
          q.append((cy - 1, cx))
        if cy + 1 < H and walk[cy + 1, cx] and not block_d[cy, cx] and rid[cy + 1, cx] < 0:
          rid[cy + 1, cx] = cur_id
          q.append((cy + 1, cx))
        if cx > 0 and walk[cy, cx - 1] and not block_r[cy, cx - 1] and rid[cy, cx - 1] < 0:
          rid[cy, cx - 1] = cur_id
          q.append((cy, cx - 1))
        if cx + 1 < W and walk[cy, cx + 1] and not block_r[cy, cx] and rid[cy, cx + 1] < 0:
          rid[cy, cx + 1] = cur_id
          q.append((cy, cx + 1))
      cur_id += 1
    return rid, cur_id

  rid, num_rooms = flood_rooms()

  # Check which doors cleanly separate two distinct rooms!
  # For any door where both sides have the same room_id (hallway loop), remove its cut
  # ONLY if we can't cleanly split it — wait: let's see how many doors are loop-doors!
  active_doors = []
  loop_doors = []
  for d in clean_doors:
    if d["orient"] == "V":
      ym = (d["y0"] + d["y1"]) // 2
      r_a = int(rid[ym, d["x0"] - 1])
      r_b = int(rid[ym, d["x0"]])
    else:
      xm = (d["x0"] + d["x1"]) // 2
      r_a = int(rid[d["y0"] - 1, xm])
      r_b = int(rid[d["y0"], xm])
    if r_a >= 0 and r_b >= 0 and r_a != r_b:
      active_doors.append(d)
    else:
      loop_doors.append(d)

  # Try to break loops for loop_doors using clean orthogonal open chords across hallways!
  open_chords = []
  for d in loop_doors:
    # Find a narrow corridor cross-section halfway around the loop via BFS from side A to side B
    if d["orient"] == "V":
      ym = (d["y0"] + d["y1"]) // 2
      start = (ym, d["x0"] - 1)
      goal = (ym, d["x0"])
    else:
      xm = (d["x0"] + d["x1"]) // 2
      start = (d["y0"] - 1, xm)
      goal = (d["y0"], xm)
    if rid[start] != rid[goal]:
      active_doors.append(d)
      continue
    # BFS inside rid[start]
    target_rid = int(rid[start])
    prev = {start: None}
    q = deque([start])
    found = False
    while q:
      cy, cx = q.popleft()
      if (cy, cx) == goal:
        found = True
        break
      for ny, nx, blocked in (
          (cy - 1, cx, cy == 0 or block_d[cy - 1, cx]),
          (cy + 1, cx, cy + 1 >= H or block_d[cy, cx]),
          (cy, cx - 1, cx == 0 or block_r[cy, cx - 1]),
          (cy, cx + 1, cx + 1 >= W or block_r[cy, cx]),
      ):
        if not blocked and 0 <= ny < H and 0 <= nx < W and rid[ny, nx] == target_rid and (ny, nx) not in prev:
          prev[(ny, nx)] = (cy, cx)
          q.append((ny, nx))
    if not found:
      active_doors.append(d)
      continue
    path = []
    cur = goal
    while cur is not None:
      path.append(cur)
      cur = prev[cur]
    # Pick narrowest orthogonal cross-section near middle of path
    mid_slice = path[len(path) // 4 : 3 * len(path) // 4]
    best_cut = None
    for py, px in mid_slice[::6]:
      # Measure vertical cross-section at px
      ya, yb = py, py
      while ya > 1 and rid[ya - 1, px] == target_rid and not block_d[ya - 1, px]:
        ya -= 1
      while yb < H - 2 and rid[yb + 1, px] == target_rid and not block_d[yb, px]:
        yb += 1
      if not walk[ya - 1, px] and not walk[yb + 1, px]:
        span_v = (yb + 1) - ya
        if 16 <= span_v <= 160 and not np.any(block_r[ya : yb + 1, px - 1]):
          cand = (span_v, "V", px, ya, px, yb + 1)
          if best_cut is None or cand[0] < best_cut[0]:
            best_cut = cand
      # Measure horizontal cross-section at py
      xa, xb = px, px
      while xa > 1 and rid[py, xa - 1] == target_rid and not block_r[py, xa - 1]:
        xa -= 1
      while xb < W - 2 and rid[py, xb + 1] == target_rid and not block_r[py, xb]:
        xb += 1
      if not walk[py, xa - 1] and not walk[py, xb + 1]:
        span_h = (xb + 1) - xa
        if 16 <= span_h <= 160 and not np.any(block_d[py - 1, xa : xb + 1]):
          cand = (span_h, "H", xa, py, xb + 1, py)
          if best_cut is None or cand[0] < best_cut[0]:
            best_cut = cand
    if best_cut is not None:
      _, orient, x0, y0, x1, y1 = best_cut
      # Make sure it doesn't touch any existing door/chord endpoint
      ok = True
      for existing in clean_doors + open_chords:
        if min(abs(x0 - existing["x0"]), abs(x1 - existing["x1"])) < 6 and min(abs(y0 - existing["y0"]), abs(y1 - existing["y1"])) < 6:
          ok = False
          break
      if ok:
        if orient == "V":
          for y in range(y0, y1):
            block_r[y, x0 - 1] = True
        else:
          for x in range(x0, x1):
            block_d[y0 - 1, x] = True
        open_chords.append({"orient": orient, "x0": x0, "y0": y0, "x1": x1, "y1": y1})
        rid, num_rooms = flood_rooms()
        if rid[start] != rid[goal]:
          active_doors.append(d)
          continue
    # Could not split loop cleanly — remove door's barrier so room stays clean
    if d["orient"] == "V":
      for y in range(d["y0"], d["y1"]):
        block_r[y, d["x0"] - 1] = False
    else:
      for x in range(d["x0"], d["x1"]):
        block_d[d["y0"] - 1, x] = False

  # Final re-flood after any removed loop-doors
  rid, num_rooms = flood_rooms()
  # Verify every active door and open chord still separates two distinct rooms
  final_doors = []
  for d in active_doors:
    if d["orient"] == "V":
      ym = (d["y0"] + d["y1"]) // 2
      if rid[ym, d["x0"] - 1] != rid[ym, d["x0"]]:
        final_doors.append(d)
    else:
      xm = (d["x0"] + d["x1"]) // 2
      if rid[d["y0"] - 1, xm] != rid[d["y0"], xm]:
        final_doors.append(d)
  final_chords = []
  for c in open_chords:
    if c["orient"] == "V":
      ym = (c["y0"] + c["y1"]) // 2
      if rid[ym, c["x0"] - 1] != rid[ym, c["x0"]]:
        final_chords.append(c)
    else:
      xm = (c["x0"] + c["x1"]) // 2
      if rid[c["y0"] - 1, xm] != rid[c["y0"], xm]:
        final_chords.append(c)

  return rid, num_rooms, final_doors, final_chords


# ---------------------------------------------------------------------------
# Wall-chain orthogonal straightening / notch collapsing (before triangulation)
# ---------------------------------------------------------------------------

# Preserve the curved Central Hall stair rails/arches verbatim.
PROTECTED_CURVE_BOXES = {
    "1F": [(732.0, 430.0, 875.0, 525.0)],
    "2F": [(732.0, 430.0, 875.0, 525.0)],
}


def _in_protected_box(p, boxes):
  x, y = p[0] * 0.5, p[1] * 0.5
  for x0, y0, x1, y1 in boxes:
    if x0 - 1.0 <= x <= x1 + 1.0 and y0 - 1.0 <= y <= y1 + 1.0:
      return True
  return False


def dedupe_collinear_pts(pts):
  if len(pts) <= 2:
    return [tuple(p) for p in pts]
  out = []
  for p in pts:
    p = tuple(p)
    if not out or dist2(out[-1], p) > 1e-9:
      out.append(p)
  changed = True
  while changed and len(out) >= 3:
    changed = False
    res = [out[0]]
    for i in range(1, len(out) - 1):
      a, b, c = res[-1], out[i], out[i + 1]
      if abs(cross(a, b, c)) < 1e-6:
        # Drop collinear middle points (including degenerate out-and-back
        # spikes produced by snapping a shallow jog onto its wall baseline).
        changed = True
        continue
      res.append(b)
    res.append(out[-1])
    out = res
  return out


def remove_narrow_wall_spikes(pts, protect_boxes):
  """Collapse narrow (<=1.5u wide) wall spikes protruding from a straight wall."""
  pts = list(pts)
  changed = True
  while changed and len(pts) >= 6:
    changed = False
    n = len(pts)
    for i in range(1, n - 4):
      P, A, B, C, D, E = (pts[i - 1], pts[i], pts[i + 1], pts[i + 2],
                          pts[i + 3], pts[i + 4])
      if any(_in_protected_box(q, protect_boxes)
             for q in (P, A, B, C, D, E)):
        continue
      capx, capy = C[0] - B[0], C[1] - B[1]
      if abs(capx) + abs(capy) > 4.0:
        continue
      ax = 0 if abs(capx) >= abs(capy) else 1
      perp = 1 - ax
      if abs((capx, capy)[perp]) > 1.0 or abs((capx, capy)[ax]) < 0.5:
        continue
      v1 = (B[0] - A[0], B[1] - A[1])
      v2 = (D[0] - C[0], D[1] - C[1])
      if abs(v1[ax]) > 1.0 or abs(v2[ax]) > 1.0:
        continue
      if abs(v1[perp]) < 1.0 or v1[perp] * v2[perp] >= 0.0:
        continue
      if abs(v1[perp]) > 24.0 or abs(v2[perp]) > 24.0:
        continue
      if abs(B[perp] - C[perp]) > 1.0 or abs(A[perp] - D[perp]) > 1.0:
        continue
      pa = (A[0] - P[0], A[1] - P[1])
      de = (E[0] - D[0], E[1] - D[1])
      if abs(pa[perp]) > 1.0 or abs(de[perp]) > 1.0:
        continue
      if abs(A[perp] - P[perp]) > 1.0 or abs(D[perp] - E[perp]) > 1.0:
        continue
      if pa[ax] * capx <= 0.0 and pa[ax] * capy <= 0.0:
        continue
      if (pa[ax] * (capx if ax == 0 else capy) <= 0.0 or
          de[ax] * (capx if ax == 0 else capy) <= 0.0):
        continue
      del pts[i + 1 : i + 3]
      changed = True
      break
  return dedupe_collinear_pts(pts)


def straighten_wall_chain(pts, protect_boxes):
  """Flatten shallow staircase jogs / window bumps along straight H/V runs."""
  pts = remove_narrow_wall_spikes(pts, protect_boxes)
  max_span_px = 10.0   # 5.0u perpendicular tolerance
  min_travel_px = 24.0  # 12.0u minimum straight run
  end_slope_px = 2.0   # 1.0u max endpoint perpendicular drift
  for _ in range(10):
    n = len(pts)
    if n < 4:
      break
    best = None
    for axis in (0, 1):
      perp = 1 - axis
      for i in range(1, n - 2):
        dirsign = 0
        travel = 0.0
        lo = hi = pts[i][perp]
        for j in range(i + 1, n - 1):
          d = pts[j][axis] - pts[j - 1][axis]
          if abs(d) > 1e-9:
            s = 1 if d > 0.0 else -1
            if dirsign == 0:
              dirsign = s
            elif s != dirsign:
              break
            travel += abs(d)
          pj = pts[j][perp]
          if pj < lo:
            lo = pj
          if pj > hi:
            hi = pj
          if hi - lo > max_span_px:
            break
          if j - i < 2 or travel < min_travel_px:
            continue
          if abs(pts[i][perp] - pts[j][perp]) > end_slope_px:
            continue
          if any(_in_protected_box(pts[k], protect_boxes)
                 for k in range(i, j + 1)):
            continue
          weights = {}
          for k in range(i, j):
            w = abs(pts[k + 1][axis] - pts[k][axis])
            if w <= 1e-9:
              continue
            midp = (pts[k][perp] + pts[k + 1][perp]) * 0.5
            key = int(round(midp))
            weights[key] = weights.get(key, 0.0) + w
          if not weights:
            continue
          base = max(weights.items(),
                     key=lambda kv: (kv[1], -abs(kv[0] - pts[i][perp])))[0]
          score = (j - i, travel)
          if best is None or score > best[0]:
            best = (score, i, j, axis, base)
    if best is None:
      break
    _, i, j, axis, base = best
    for k in range(i, j + 1):
      p = list(pts[k])
      p[1 - axis] = base
      pts[k] = tuple(p)
    new_pts = dedupe_collinear_pts(pts)
    if new_pts == pts:
      break
    pts = new_pts
  return pts


def build_floor_geometry(fl: str, fid: int, walk: np.ndarray,
                         rid: np.ndarray, num_rooms: int,
                         doors: list, chords: list, global_door_offset: int):
  """Trace each room's watertight loops, preserve exact door & open-chord edges,
  RDP-simplify wall chains, triangulate each room with holes, and link all triangles!"""
  # Build lookup of exact directed unit edges belonging to doors & open chords
  # Portal segment table: map (p0, p1) -> ("door", global_door_id) or ("open", chord_idx)
  unit_tag = {}
  portal_segments = {}
  for local_di, d in enumerate(doors):
    gid = global_door_offset + local_di
    p0 = (d["x0"], d["y0"])
    p1 = (d["x1"], d["y1"])
    portal_segments[(p0, p1)] = ("door", gid)
    portal_segments[(p1, p0)] = ("door", gid)
    if d["orient"] == "V":
      x = d["x0"]
      for y in range(d["y0"], d["y1"]):
        unit_tag[((x, y), (x, y + 1))] = ("door", gid, p0, p1)
        unit_tag[((x, y + 1), (x, y))] = ("door", gid, p1, p0)
    else:
      y = d["y0"]
      for x in range(d["x0"], d["x1"]):
        unit_tag[((x, y), (x + 1, y))] = ("door", gid, p0, p1)
        unit_tag[((x + 1, y), (x, y))] = ("door", gid, p1, p0)

  for ci, c in enumerate(chords):
    p0 = (c["x0"], c["y0"])
    p1 = (c["x1"], c["y1"])
    portal_segments[(p0, p1)] = ("open", ci)
    portal_segments[(p1, p0)] = ("open", ci)
    if c["orient"] == "V":
      x = c["x0"]
      for y in range(c["y0"], c["y1"]):
        unit_tag[((x, y), (x, y + 1))] = ("open", ci, p0, p1)
        unit_tag[((x, y + 1), (x, y))] = ("open", ci, p1, p0)
    else:
      y = c["y0"]
      for x in range(c["x0"], c["x1"]):
        unit_tag[((x, y), (x + 1, y))] = ("open", ci, p0, p1)
        unit_tag[((x + 1, y), (x, y))] = ("open", ci, p1, p0)

  walls = []  # (x0, y0, x1, y1, wall_kind)
  nav_verts = []
  vert_map = {}

  def get_vid(p):
    # p is in 2x integer pixel coords -> convert to exact 0.5u world coords!
    key = (int(p[0]), int(p[1]))
    vid = vert_map.get(key)
    if vid is None:
      vid = len(nav_verts)
      vert_map[key] = vid
      nav_verts.append((key[0] * 0.5, key[1] * 0.5))
    return vid

  nav_tris = []  # {"v": [v0, v1, v2], "neighbor": [-1,-1,-1], "kind": [0,0,0], "ref": [-1,-1,-1]}
  edge_uses = {}  # (va, vb) -> list of (tri_idx, edge_k)

  def simplify_loop(loop):
    """Collapse tagged portal runs into single straight edges and RDP-simplify wall runs."""
    n = len(loop)
    protect_boxes = PROTECTED_CURVE_BOXES.get(fl, [])
    # Tag each unit edge i -> (i+1)%n
    tags = [unit_tag.get((loop[i], loop[(i + 1) % n])) for i in range(n)]
    # Find a starting index where tag changes (or 0 if all None)
    start = 0
    for i in range(n):
      if tags[i] != tags[(i - 1) % n]:
        start = i
        break
    out_pts = []
    out_edges = []  # (p_start, p_end, tag_or_None)
    i = 0
    while i < n:
      idx = (start + i) % n
      t = tags[idx]
      if t is not None:
        # Advance through entire contiguous run with same tag
        kind, ref_id, pa, pb = t
        while i < n and tags[(start + i) % n] == t:
          i += 1
        end_pt = loop[(start + i) % n]
        start_pt = loop[idx]
        if not out_pts or out_pts[-1] != start_pt:
          out_pts.append(start_pt)
        out_pts.append(end_pt)
        out_edges.append((start_pt, end_pt, (kind, ref_id)))
      else:
        # Collect contiguous wall chain
        chain = [loop[idx]]
        while i < n and tags[(start + i) % n] is None:
          i += 1
          chain.append(loop[(start + i) % n])
        # Simplify closed wall loop vs open wall chain
        if len(chain) > n and chain[0] == chain[-1]:
          # Pure wall loop with no doors: split at 2 farthest points
          p_a = min(chain[:-1])
          ia = chain[:-1].index(p_a)
          rot = chain[ia:-1] + chain[:ia]
          ib = max(range(len(rot)), key=lambda k: dist2(rot[0], rot[k]))
          c1 = straighten_wall_chain(
              rdp_simplify(rot[: ib + 1], 1.30), protect_boxes)
          c2 = straighten_wall_chain(
              rdp_simplify(rot[ib:] + [rot[0]], 1.30), protect_boxes)
          simp = c1[:-1] + c2
        else:
          simp = straighten_wall_chain(rdp_simplify(chain, 1.30), protect_boxes)
        for k in range(len(simp) - 1):
          a, b = simp[k], simp[k + 1]
          if dist2(a, b) > 1e-6:
            if not out_pts or out_pts[-1] != a:
              out_pts.append(a)
            out_pts.append(b)
            out_edges.append((a, b, None))
    # Close loop points list (drop trailing duplicate of first)
    if len(out_pts) >= 2 and out_pts[0] == out_pts[-1]:
      out_pts.pop()
    return out_pts, out_edges

  # Process each room independently!
  for r in range(num_rooms):
    rmask = (rid == r)
    if int(rmask.sum()) < 40:
      continue
    loops = trace_region_loops(rmask, True)
    outers = []
    holes = []
    for lp in loops:
      simp_pts, simp_edges = simplify_loop(lp)
      if len(simp_pts) < 3:
        continue
      a2 = poly_area2(simp_pts)
      if abs(a2) < 8.0:
        continue
      # Emit wall segments for all untagged edges (scaled from 2x px to 0.5u world coords!)
      for a, b, tag in simp_edges:
        if tag is None:
          walls.append((a[0] * 0.5, a[1] * 0.5, b[0] * 0.5, b[1] * 0.5, WALL_OUTLINE))
      if a2 > 0:
        outers.append(simp_pts)
      else:
        holes.append(simp_pts)

    # Assign holes to their enclosing outer polygon and triangulate!
    for outer in outers:
      my_holes = []
      for h in holes:
        if point_in_poly(h[0], outer):
          my_holes.append(h)
      # Sort holes right-to-left by rightmost x for clean bridging
      my_holes.sort(key=lambda h: max(p[0] for p in h), reverse=True)
      poly = list(outer)
      for h in my_holes:
        poly = merge_hole_into_outer(poly, h)
      tris = ear_clip(poly)
      for a, b, c in tris:
        va = get_vid(a)
        vb = get_vid(b)
        vc = get_vid(c)
        if va == vb or vb == vc or vc == va:
          continue
        ti = len(nav_tris)
        nav_tris.append({
            "v": [va, vb, vc],
            "neighbor": [-1, -1, -1],
            "kind": [EDGE_OPEN, EDGE_OPEN, EDGE_OPEN],
            "ref": [-1, -1, -1],
        })
        vs = (va, vb, vc)
        for k in range(3):
          u, v = vs[k], vs[(k + 1) % 3]
          edge_uses.setdefault((u, v), []).append((ti, k))

  # Link every twin edge (u, v) <-> (v, u) across interior edges, doors, and open chords!
  for (u, v), list_uv in edge_uses.items():
    list_vu = edge_uses.get((v, u))
    if not list_vu:
      continue
    # Match first unpaired pair (in manifold meshes each directed edge has 1 use)
    ti_a, ka = list_uv[0]
    ti_b, kb = list_vu[0]
    if ti_a == ti_b:
      continue
    if nav_tris[ti_a]["neighbor"][ka] != -1:
      continue
    pa = (int(round(nav_verts[u][0] * 2.0)), int(round(nav_verts[u][1] * 2.0)))
    pb = (int(round(nav_verts[v][0] * 2.0)), int(round(nav_verts[v][1] * 2.0)))
    ptag = portal_segments.get((pa, pb))
    if ptag is not None and ptag[0] == "door":
      ekind = EDGE_DOOR
      eref = ptag[1]
    else:
      ekind = EDGE_OPEN
      eref = -1
    nav_tris[ti_a]["neighbor"][ka] = ti_b
    nav_tris[ti_a]["kind"][ka] = ekind
    nav_tris[ti_a]["ref"][ka] = eref
    nav_tris[ti_b]["neighbor"][kb] = ti_a
    nav_tris[ti_b]["kind"][kb] = ekind
    nav_tris[ti_b]["ref"][kb] = eref

  return walls, nav_verts, nav_tris


# ---------------------------------------------------------------------------
# String table & IRMP v2 writer
# ---------------------------------------------------------------------------

class StringTable:
  def __init__(self):
    self.buf = bytearray(b"\x00")
    self.offsets = {"": 0}

  def add(self, s: str) -> int:
    if s in self.offsets:
      return self.offsets[s]
    off = len(self.buf)
    self.buf.extend(s.encode("utf-8"))
    self.buf.append(0)
    self.offsets[s] = off
    return off


def nearest_tri_on_floor(nav_verts, nav_tris, first_tri, tri_count, px, py):
  best = None
  for ti in range(first_tri, first_tri + tri_count):
    t = nav_tris[ti]
    a, b, c = nav_verts[t["v"][0]], nav_verts[t["v"][1]], nav_verts[t["v"][2]]
    if point_in_tri((px, py), a, b, c):
      return ti
    d = min(pt_seg_dist2((px, py), a, b), pt_seg_dist2((px, py), b, c), pt_seg_dist2((px, py), c, a))
    if best is None or d < best[0]:
      best = (d, ti)
  return best[1] if best else -1


def pick_boundary_edge_near(nav_verts, nav_tris, first_tri, tri_count, px, py, radius=80.0):
  best = None
  r2 = radius * radius
  for ti in range(first_tri, first_tri + tri_count):
    t = nav_tris[ti]
    for k in range(3):
      if t["neighbor"][k] != -1:
        continue
      a = nav_verts[t["v"][k]]
      b = nav_verts[t["v"][(k + 1) % 3]]
      m = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5)
      d = dist2(m, (px, py))
      if d <= r2 and (best is None or d < best[0]):
        best = (d, ti, k)
  if best is None:
    # Fallback without radius cap
    for ti in range(first_tri, first_tri + tri_count):
      t = nav_tris[ti]
      for k in range(3):
        if t["neighbor"][k] != -1:
          continue
        a = nav_verts[t["v"][k]]
        b = nav_verts[t["v"][(k + 1) % 3]]
        m = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5)
        d = dist2(m, (px, py))
        if best is None or d < best[0]:
          best = (d, ti, k)
  return best[1], best[2]


def compile_care_center():
  with open(os.path.join(ASSETS_FLOORS, "care_center_gui_meta.json"), "r", encoding="utf-8") as f:
    gui_meta = json.load(f)
  with open(os.path.join(ASSETS_FLOORS, "care_center_doors.json"), "r", encoding="utf-8") as f:
    raw_doors = json.load(f)

  ox = float(gui_meta["origin_x"])
  oy = float(gui_meta["origin_y"])

  strings = StringTable()
  all_floors = []
  all_walls = []
  all_doors = []
  all_shutters = []
  all_stairs = []
  all_portals = []
  all_labels = []
  all_nav_verts = []
  all_nav_tris = []

  floor_walks = {}
  floor_tri_ranges = {}

  # 1. Build labels first so doors can reference nearest room labels if desired
  for fid, fl in enumerate(FLOOR_NAMES):
    fmeta = gui_meta["floors"][fl]
    for lb in fmeta["labels"]:
      text = "\n".join(
          " ".join(line.split()) for line in lb["text"].splitlines() if line.strip()
      )
      wx = (float(lb["x"]) - ox) * 0.5
      wy = (float(lb["y"]) - oy) * 0.5
      flat_name = " ".join(text.split())
      # Removed areas: Courtyard (1F) and all other 3F rooms (only M030_003_010
      # remains, which has no label). Basement labels disappear with FLOOR_NAMES.
      if fl == "3F":
        continue
      if fl == "1F" and flat_name == "Courtyard":
        continue
      scls = LABEL_MAJOR if flat_name in ("Central Hall", "Courtyard", "Garage", "Rehabilitation Ward", "Attic") else LABEL_NORMAL
      all_labels.append({
          "floor_id": fid,
          "size_class": scls,
          "flags": 0,
          "text": text,
          "text_offset": strings.add(text),
          "x": wx,
          "y": wy,
          "max_width": 140.0,
      })

  # 2. Per-floor walkability, doors, walls, and navmesh
  for fid, fl in enumerate(FLOOR_NAMES):
    walk, clean_doors, boundary_doors = build_floor_walk_and_doors(fl, fid, raw_doors)
    rid, num_rooms, final_doors, final_chords = partition_walk_into_rooms(walk, clean_doors)
    floor_walks[fl] = walk

    door_offset = len(all_doors)
    vert_offset = len(all_nav_verts)
    tri_offset = len(all_nav_tris)

    walls, nav_verts, nav_tris = build_floor_geometry(
        fl, fid, walk, rid, num_rooms, final_doors, final_chords, door_offset
    )
    if boundary_doors:
      walls = clip_walls_for_boundary_doors(walls, boundary_doors)

    # Verify every final door has exactly 2 EDGE_DOOR links in nav_tris!
    door_links = [0] * len(final_doors)
    for t in nav_tris:
      for k in range(3):
        if t["kind"][k] == EDGE_DOOR and t["neighbor"][k] >= 0:
          li = t["ref"][k] - door_offset
          if 0 <= li < len(final_doors):
            door_links[li] += 1

    # Filter out any door that somehow didn't get 2 links (should be 0)
    bad_gids = set()
    for li, cnt in enumerate(door_links):
      if cnt != 2:
        bad_gids.add(door_offset + li)
    if bad_gids:
      print(f"  WARN {fl}: {len(bad_gids)} door(s) lacked 2 nav links, converting to EDGE_OPEN")
      for t in nav_tris:
        for k in range(3):
          if t["kind"][k] == EDGE_DOOR and t["ref"][k] in bad_gids:
            t["kind"][k] = EDGE_OPEN
            t["ref"][k] = -1

    # Remap surviving doors to compact IDs
    remap = {}
    for li, d in enumerate(final_doors):
      old_gid = door_offset + li
      if old_gid in bad_gids:
        continue
      new_gid = len(all_doors)
      remap[old_gid] = new_gid
      x0, y0, x1, y1 = d["x0"] * 0.5, d["y0"] * 0.5, d["x1"] * 0.5, d["y1"] * 0.5
      dx, dy = x1 - x0, y1 - y0
      ln = math.hypot(dx, dy) or 1.0
      door_cx, door_cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
      door_color = initial_door_color(fl, d["name"], door_cx, door_cy)
      all_doors.append({
          "id": new_gid,
          "floor_id": fid,
          "color": door_color,
          "name": f"{fl}_{d['name']}",
          "name_offset": strings.add(f"{fl} {d['name']}"),
          "x0": x0, "y0": y0, "x1": x1, "y1": y1,
          "nx": -dy / ln, "ny": dx / ln,
          "room_a": IR_NO_ID, "room_b": IR_NO_ID,
      })

    for t in nav_tris:
      t["v"] = [v + vert_offset for v in t["v"]]
      t["neighbor"] = [n + tri_offset if n >= 0 else -1 for n in t["neighbor"]]
      t["floor_id"] = fid
      for k in range(3):
        if t["kind"][k] == EDGE_DOOR:
          t["ref"][k] = remap[t["ref"][k]]

    all_nav_verts.extend(nav_verts)
    all_nav_tris.extend(nav_tris)

    # Append sealed boundary doors (no nav portal into removed areas).
    for bd in boundary_doors:
      x0 = bd["x0"] * 0.5
      y0 = bd["y0"] * 0.5
      x1 = bd["x1"] * 0.5
      y1 = bd["y1"] * 0.5
      dx, dy = x1 - x0, y1 - y0
      ln = math.hypot(dx, dy) or 1.0
      door_cx, door_cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
      door_color = initial_door_color(fl, bd["name"], door_cx, door_cy)
      new_gid = len(all_doors)
      all_doors.append({
          "id": new_gid,
          "floor_id": fid,
          "color": door_color,
          "name": f"{fl}_{bd['name']}",
          "name_offset": strings.add(f"{fl} {bd['name']}"),
          "x0": x0, "y0": y0, "x1": x1, "y1": y1,
          "nx": -dy / ln, "ny": dx / ln,
          "room_a": IR_NO_ID, "room_b": IR_NO_ID,
      })

    for x0, y0, x1, y1, wk in walls:
      all_walls.append((fid, wk, 0, x0, y0, x1, y1, 0))

    ys, xs = np.where(walk)
    bmin_x = float(xs.min()) * 0.5 - 16.0 if len(xs) else 0.0
    bmin_y = float(ys.min()) * 0.5 - 16.0 if len(ys) else 0.0
    bmax_x = float(xs.max()) * 0.5 + 16.0 if len(xs) else float(WORLD_W)
    bmax_y = float(ys.max()) * 0.5 + 16.0 if len(ys) else float(WORLD_H)

    all_floors.append({
        "id": fid,
        "short_name": fl,
        "min_x": bmin_x, "min_y": bmin_y, "max_x": bmax_x, "max_y": bmax_y,
        "first_nav_tri": tri_offset,
        "nav_tri_count": len(nav_tris),
    })
    floor_tri_ranges[fid] = (tri_offset, len(nav_tris))
    print(f"Floor {fl:2s}: rooms={num_rooms:2d}  walls={len(walls):4d}  doors={len(remap):2d}  "
          f"nav_verts={len(nav_verts):4d}  nav_tris={len(nav_tris):4d}")

  # 3. Emit Shutters
  for sh in SHUTTERS_DEF:
    fid = FLOOR_NAMES.index(sh["floor"])
    all_shutters.append({
        "id": len(all_shutters),
        "floor_id": fid,
        "x0": float(sh["x0"]), "y0": float(sh["y0"]),
        "x1": float(sh["x1"]), "y1": float(sh["y1"]),
        "thickness": float(sh["thickness"]),
    })

  # 4. Emit Paired Stairs & wire EDGE_STAIR_PORTAL into NavMesh!
  for pair in STAIR_PAIRS_DEF:
    id_a = len(all_stairs)
    id_b = id_a + 1
    for my_id, partner_id, sdef in ((id_a, id_b, pair["a"]), (id_b, id_a, pair["b"])):
      fid = FLOOR_NAMES.index(sdef["floor"])
      tfid = FLOOR_NAMES.index(sdef["target"])
      qs = sdef["quad"]
      ex, ey = sdef["exit"]
      dx, dy = sdef["exit_dir"]
      ln = math.hypot(dx, dy) or 1.0
      all_stairs.append({
          "id": my_id,
          "floor_id": fid,
          "target_floor_id": tfid,
          "shape": STAIR_STRAIGHT,
          "flags": STAIR_FLAG_TRANSITION,
          "tread_count": int(sdef["treads"]),
          "paired_stair_id": partner_id,
          "qx": [float(p[0]) for p in qs],
          "qy": [float(p[1]) for p in qs],
          "exit_x": float(ex), "exit_y": float(ey),
          "exit_dir_x": dx / ln, "exit_dir_y": dy / ln,
          "travel_cost": 40.0,
      })
    # Wire navmesh cross-floor portal edges between stair A and stair B!
    st_a = all_stairs[id_a]
    st_b = all_stairs[id_b]
    ax = sum(st_a["qx"]) * 0.25
    ay = sum(st_a["qy"]) * 0.25
    bx = sum(st_b["qx"]) * 0.25
    by = sum(st_b["qy"]) * 0.25
    ft_a, cnt_a = floor_tri_ranges[st_a["floor_id"]]
    ft_b, cnt_b = floor_tri_ranges[st_b["floor_id"]]
    ta, ka = pick_boundary_edge_near(all_nav_verts, all_nav_tris, ft_a, cnt_a, ax, ay)
    tb, kb = pick_boundary_edge_near(all_nav_verts, all_nav_tris, ft_b, cnt_b, bx, by)
    all_nav_tris[ta]["neighbor"][ka] = tb
    all_nav_tris[ta]["kind"][ka] = EDGE_STAIR_PORTAL
    all_nav_tris[ta]["ref"][ka] = id_a
    all_nav_tris[tb]["neighbor"][kb] = ta
    all_nav_tris[tb]["kind"][kb] = EDGE_STAIR_PORTAL
    all_nav_tris[tb]["ref"][kb] = id_b

  # 5. Emit Paired Portals & wire EDGE_VERTICAL_PORTAL into NavMesh!
  for pair in PORTAL_PAIRS_DEF:
    id_a = len(all_portals)
    id_b = id_a + 1
    for my_id, partner_id, pdef in ((id_a, id_b, pair["a"]), (id_b, id_a, pair["b"])):
      fid = FLOOR_NAMES.index(pdef["floor"])
      tfid = FLOOR_NAMES.index(pdef["target"])
      ex, ey = pdef["exit"]
      dx, dy = pdef["exit_dir"]
      ln = math.hypot(dx, dy) or 1.0
      all_portals.append({
          "id": my_id,
          "floor_id": fid,
          "target_floor_id": tfid,
          "kind": int(pdef["kind"]),
          "paired_portal_id": partner_id,
          "x": float(pdef["x"]), "y": float(pdef["y"]),
          "radius": float(pdef["radius"]),
          "exit_x": float(ex), "exit_y": float(ey),
          "exit_dir_x": dx / ln, "exit_dir_y": dy / ln,
          "travel_cost": 35.0,
          "icon_angle": float(pdef["icon_angle"]),
          "name_offset": strings.add(pdef["name"]),
      })
    pa = all_portals[id_a]
    pb = all_portals[id_b]
    ft_a, cnt_a = floor_tri_ranges[pa["floor_id"]]
    ft_b, cnt_b = floor_tri_ranges[pb["floor_id"]]
    ta, ka = pick_boundary_edge_near(all_nav_verts, all_nav_tris, ft_a, cnt_a, pa["x"], pa["y"])
    tb, kb = pick_boundary_edge_near(all_nav_verts, all_nav_tris, ft_b, cnt_b, pb["x"], pb["y"])
    all_nav_tris[ta]["neighbor"][ka] = tb
    all_nav_tris[ta]["kind"][ka] = EDGE_VERTICAL_PORTAL
    all_nav_tris[ta]["ref"][ka] = id_a
    all_nav_tris[tb]["neighbor"][kb] = ta
    all_nav_tris[tb]["kind"][kb] = EDGE_VERTICAL_PORTAL
    all_nav_tris[tb]["ref"][kb] = id_b

  # 6. Check global NavMesh reachability from player spawn & prune any unreachable slivers!
  sp_fid, sp_x, sp_y = PLAYER_SPAWN
  ft_sp, cnt_sp = floor_tri_ranges[sp_fid]
  start_tri = nearest_tri_on_floor(all_nav_verts, all_nav_tris, ft_sp, cnt_sp, sp_x, sp_y)
  visited = set([start_tri])
  q = deque([start_tri])
  while q:
    ti = q.popleft()
    for nb in all_nav_tris[ti]["neighbor"]:
      if nb >= 0 and nb not in visited:
        visited.add(nb)
        q.append(nb)
  if len(visited) < len(all_nav_tris):
    dropped = len(all_nav_tris) - len(visited)
    print(f"Pruning {dropped} unreachable sliver nav triangle(s)...")
    old_to_new = {}
    new_tris = []
    for fid in range(len(FLOOR_NAMES)):
      ft, cnt = floor_tri_ranges[fid]
      new_first = len(new_tris)
      for ti in range(ft, ft + cnt):
        if ti in visited:
          old_to_new[ti] = len(new_tris)
          new_tris.append(all_nav_tris[ti])
      all_floors[fid]["first_nav_tri"] = new_first
      all_floors[fid]["nav_tri_count"] = len(new_tris) - new_first
    for t in new_tris:
      t["neighbor"] = [old_to_new[n] if (n >= 0 and n in old_to_new) else -1 for n in t["neighbor"]]
    all_nav_tris = new_tris
    visited = set(range(len(all_nav_tris)))

  print(f"\nTOTAL: walls={len(all_walls)} (max 4096), doors={len(all_doors)}, "
        f"shutters={len(all_shutters)}, stairs={len(all_stairs)}, portals={len(all_portals)}, "
        f"labels={len(all_labels)}, nav_verts={len(all_nav_verts)} (max 16384), "
        f"nav_tris={len(all_nav_tris)} (max 8192)")
  print(f"NavMesh reachability from spawn: {len(visited)}/{len(all_nav_tris)} triangles reachable!")

  # Check hard limits
  assert len(all_walls) <= 4096, f"Too many walls: {len(all_walls)} > 4096"
  assert len(all_nav_verts) <= 16384, f"Too many nav_verts: {len(all_nav_verts)} > 16384"
  assert len(all_nav_tris) <= 8192, f"Too many nav_tris: {len(all_nav_tris)} > 8192"

  # 7. Serialize IRMP v2 binary
  body = bytearray()
  for fl_rec in all_floors:
    sname = fl_rec["short_name"].encode("ascii")[:3]
    sname = sname + b"\x00" * (4 - len(sname))
    body.extend(FLOOR.pack(
        fl_rec["id"], sname, 0, 0, 0,
        fl_rec["min_x"], fl_rec["min_y"], fl_rec["max_x"], fl_rec["max_y"],
        fl_rec["first_nav_tri"], fl_rec["nav_tri_count"],
    ))
  for w in all_walls:
    body.extend(WALL.pack(*w))
  for d in all_doors:
    body.extend(DOOR.pack(
        d["id"], d["floor_id"], d["color"], d["name_offset"],
        d["x0"], d["y0"], d["x1"], d["y1"], d["nx"], d["ny"],
        d["room_a"], d["room_b"],
    ))
  for sh in all_shutters:
    body.extend(SHUTTER.pack(
        sh["id"], sh["floor_id"], 0,
        sh["x0"], sh["y0"], sh["x1"], sh["y1"], sh["thickness"],
    ))
  for st in all_stairs:
    body.extend(STAIR.pack(
        st["id"], st["floor_id"], st["target_floor_id"], st["shape"],
        st["flags"], st["tread_count"], 0, st["paired_stair_id"], 0,
        st["qx"][0], st["qx"][1], st["qx"][2], st["qx"][3],
        st["qy"][0], st["qy"][1], st["qy"][2], st["qy"][3],
        0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
        st["exit_x"], st["exit_y"], st["exit_dir_x"], st["exit_dir_y"],
        st["travel_cost"], b"\x00" * 16,
    ))
  for p in all_portals:
    body.extend(PORTAL.pack(
        p["id"], p["floor_id"], p["target_floor_id"], p["kind"], 0,
        p["paired_portal_id"],
        p["x"], p["y"], p["radius"],
        p["exit_x"], p["exit_y"], p["exit_dir_x"], p["exit_dir_y"],
        p["travel_cost"], p["icon_angle"], p["name_offset"],
    ))
  for lb in all_labels:
    body.extend(LABEL.pack(
        lb["floor_id"], lb["size_class"], lb["flags"],
        lb["text_offset"], lb["x"], lb["y"], lb["max_width"],
    ))
  for vx, vy in all_nav_verts:
    body.extend(NAV_VERT.pack(vx, vy))
  for t in all_nav_tris:
    body.extend(NAV_TRI.pack(
        t["v"][0], t["v"][1], t["v"][2],
        t["neighbor"][0], t["neighbor"][1], t["neighbor"][2],
        t["kind"][0], t["kind"][1], t["kind"][2],
        t["floor_id"],
        t["ref"][0], t["ref"][1], t["ref"][2],
    ))
  body.extend(strings.buf)

  # Header (CRC32 over bytes [12, EOF))
  hdr_tail = struct.pack(
      "<11I2f2I",
      0,  # flags
      len(all_floors),
      len(all_walls),
      len(all_doors),
      len(all_shutters),
      len(all_stairs),
      len(all_portals),
      len(all_labels),
      len(all_nav_verts),
      len(all_nav_tris),
      len(strings.buf),
      float(sp_x), float(sp_y),
      int(sp_fid),
      0,  # reserved
  )
  crc = zlib.crc32(hdr_tail + body) & 0xFFFFFFFF
  hdr_full = struct.pack("<4sII", b"IRMP", 2, crc) + hdr_tail
  assert len(hdr_full) == 72

  os.makedirs(os.path.dirname(OUTPUT), exist_ok=True)
  with open(OUTPUT, "wb") as f:
    f.write(hdr_full)
    f.write(body)
  print(f"Wrote {OUTPUT} ({len(hdr_full) + len(body)} bytes, crc32=0x{crc:08x})")

  # 8. Optional audit PNGs if --audit <dir> is passed
  if len(sys.argv) >= 3 and sys.argv[1] == "--audit":
    out_dir = sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    for fid, fl in enumerate(FLOOR_NAMES):
      base = Image.open(os.path.join(ASSETS_FLOORS, f"floor_{fl}.png")).convert("RGBA").resize((WORLD_W, WORLD_H), Image.LANCZOS)
      im = Image.new("RGBA", (WORLD_W, WORLD_H), (10, 12, 16, 255))
      im.alpha_composite(base)
      dr = ImageDraw.Draw(im)
      # Walls in cyan
      for w in all_walls:
        if w[0] == fid:
          dr.line([(w[3], w[4]), (w[5], w[6])], fill=(0, 230, 255, 220), width=1)
      # Doors in bright green
      for d in all_doors:
        if d["floor_id"] == fid:
          dr.line([(d["x0"], d["y0"]), (d["x1"], d["y1"])], fill=(40, 255, 80, 255), width=3)
      # Shutters in red/orange
      for sh in all_shutters:
        if sh["floor_id"] == fid:
          dr.line([(sh["x0"], sh["y0"]), (sh["x1"], sh["y1"])], fill=(255, 80, 40, 255), width=4)
      # Stairs in yellow
      for st in all_stairs:
        if st["floor_id"] == fid:
          pts = list(zip(st["qx"], st["qy"])) + [(st["qx"][0], st["qy"][0])]
          dr.line(pts, fill=(255, 230, 40, 255), width=2)
      # Portals in magenta
      for p in all_portals:
        if p["floor_id"] == fid:
          r = p["radius"]
          dr.ellipse([p["x"] - r, p["y"] - r, p["x"] + r, p["y"] + r], outline=(255, 60, 220, 255), width=2)
      im.save(os.path.join(out_dir, f"audit_{fl}.png"))
    print(f"Saved audit PNGs to {out_dir}")


if __name__ == "__main__":
  compile_care_center()
