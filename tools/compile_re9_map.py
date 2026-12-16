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

FLOOR_NAMES = ["B", "1F", "2F", "3F"]
PLAYER_SPAWN = (1, 797.0, 483.0)  # Central Hall 1F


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

# 3 Permanent shutters matching RE9 barricades & dead-end exit gates
SHUTTERS_DEF = [
    # 1F Front Entrance Barricade (b000 in ui2500_m030_001.gui at (796, 706))
    {"floor": "1F", "x0": 776.0, "y0": 706.0, "x1": 816.0, "y1": 706.0, "thickness": 8.0},
    # 2F Central Hall South Barricade (b002 in ui2500_m030_002.gui at (796, 606.5))
    {"floor": "2F", "x0": 776.0, "y0": 606.5, "x1": 818.0, "y1": 606.5, "thickness": 8.0},
    # 1F Courtyard North Exit Gate (dead-end north exit of Care Center)
    {"floor": "1F", "x0": 773.0, "y0": 134.0, "x1": 820.0, "y1": 134.0, "thickness": 8.0},
]

# 7 Bidirectional Stairways = 14 paired IrStair transitions (exact RE9 treads!)
# Straight stair quad convention in collision.c:
#   q0--q1 is the entry edge (v = 0); q3--q2 is the exit/trigger edge (v = 1).
#   Player triggers transition when v >= 0.80 and moving along (q3 - q0).
STAIR_PAIRS_DEF = [
    # 1. Central Hall West Stair: 1F <-> 2F
    {
        "a": {
            "key": "1F:central_w", "floor": "1F", "target": "2F",
            "quad": [(708, 434), (728, 434), (728, 480), (708, 480)],
            "exit": (718, 504), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "2F:central_w", "floor": "2F", "target": "1F",
            "quad": [(728, 484), (708, 484), (708, 432), (728, 432)],
            "exit": (718, 418), "exit_dir": (0.0, -1.0), "treads": 10,
        },
    },
    # 2. Central Hall East Stair: 1F <-> 2F
    {
        "a": {
            "key": "1F:central_e", "floor": "1F", "target": "2F",
            "quad": [(847, 434), (867, 434), (867, 480), (847, 480)],
            "exit": (857, 504), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "2F:central_e", "floor": "2F", "target": "1F",
            "quad": [(867, 484), (847, 484), (847, 432), (867, 432)],
            "exit": (857, 418), "exit_dir": (0.0, -1.0), "treads": 10,
        },
    },
    # 3. NW Stairway (Lower): 1F <-> 2F
    {
        "a": {
            "key": "1F:nw_up", "floor": "1F", "target": "2F",
            "quad": [(316, 174), (338, 174), (338, 198), (316, 198)],
            "exit": (327, 250), "exit_dir": (0.0, 1.0), "treads": 8,
        },
        "b": {
            "key": "2F:nw_down", "floor": "2F", "target": "1F",
            "quad": [(338, 234), (316, 234), (316, 188), (338, 188)],
            "exit": (308, 174), "exit_dir": (-1.0, 0.0), "treads": 10,
        },
    },
    # 4. NW Stairway (Upper): 2F <-> 3F
    {
        "a": {
            "key": "2F:nw_up", "floor": "2F", "target": "3F",
            "quad": [(310, 234), (290, 234), (290, 186), (310, 186)],
            "exit": (327, 252), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "3F:nw_down", "floor": "3F", "target": "2F",
            "quad": [(338, 234), (316, 234), (316, 186), (338, 186)],
            "exit": (300, 252), "exit_dir": (0.0, 1.0), "treads": 10,
        },
    },
    # 5. SW Stairway: 1F <-> 2F
    {
        "a": {
            "key": "1F:sw_up", "floor": "1F", "target": "2F",
            "quad": [(318, 634), (338, 634), (338, 680), (318, 680)],
            "exit": (340, 618), "exit_dir": (0.0, -1.0), "treads": 10,
        },
        "b": {
            "key": "2F:sw_down", "floor": "2F", "target": "1F",
            "quad": [(344, 634), (366, 634), (366, 678), (344, 678)],
            "exit": (352, 622), "exit_dir": (1.0, 0.0), "treads": 10,
        },
    },
    # 6. East Wing SE Stairway: 1F <-> 2F (centered x=1350.5)
    {
        "a": {
            "key": "1F:east_se", "floor": "1F", "target": "2F",
            "quad": [(1340, 536), (1361, 536), (1361, 596), (1340, 596)],
            "exit": (1350, 620), "exit_dir": (0.0, 1.0), "treads": 10,
        },
        "b": {
            "key": "2F:east_se", "floor": "2F", "target": "1F",
            "quad": [(1361, 594), (1340, 594), (1340, 534), (1361, 534)],
            "exit": (1330, 520), "exit_dir": (-1.0, 0.0), "treads": 10,
        },
    },
    # 7. South / Rehabilitation Ward Stairway: 1F <-> 2F (y=825)
    {
        "a": {
            "key": "1F:south_rehab", "floor": "1F", "target": "2F",
            "quad": [(1044, 816), (1044, 836), (1004, 836), (1004, 816)],
            "exit": (972, 825), "exit_dir": (-1.0, 0.0), "treads": 9,
        },
        "b": {
            "key": "2F:south_rehab", "floor": "2F", "target": "1F",
            "quad": [(988, 836), (988, 816), (1026, 816), (1026, 836)],
            "exit": (1052, 825), "exit_dir": (1.0, 0.0), "treads": 9,
        },
    },
]

# 2 Bidirectional Portals = 4 paired IrPortal transitions
PORTAL_PAIRS_DEF = [
    # 1. East Elevator: B <-> 1F (Gm25_001 at (1034.5, 659.1))
    {
        "a": {
            "key": "B:east_elev", "floor": "B", "target": "1F", "kind": PORTAL_ELEVATOR,
            "x": 1033.0, "y": 659.0, "radius": 10.0,
            "exit": (1002.0, 659.0), "exit_dir": (-1.0, 0.0),
            "name": "East Elevator (B -> 1F)", "icon_angle": 0.0,
        },
        "b": {
            "key": "1F:east_elev", "floor": "1F", "target": "B", "kind": PORTAL_ELEVATOR,
            "x": 1033.0, "y": 659.0, "radius": 10.0,
            "exit": (1002.0, 659.0), "exit_dir": (-1.0, 0.0),
            "name": "East Elevator (1F -> B)", "icon_angle": 0.0,
        },
    },
    # 2. Attic Ladder: 2F Chairman's Office <-> 3F Attic Storage (Gm05_009 at (556, 598))
    {
        "a": {
            "key": "2F:attic_ladder", "floor": "2F", "target": "3F", "kind": PORTAL_LADDER,
            "x": 564.0, "y": 592.0, "radius": 10.0,
            "exit": (564.0, 560.0), "exit_dir": (0.0, -1.0),
            "name": "Attic Ladder (2F -> 3F)", "icon_angle": 0.0,
        },
        "b": {
            "key": "3F:attic_ladder", "floor": "3F", "target": "2F", "kind": PORTAL_LADDER,
            "x": 564.0, "y": 584.0, "radius": 10.0,
            "exit": (568.0, 564.0), "exit_dir": (0.0, -1.0),
            "name": "Attic Ladder (3F -> 2F)", "icon_angle": 0.0,
        },
    },
]


# ---------------------------------------------------------------------------
# Walkable mask builder + real door & seam integration
# ---------------------------------------------------------------------------

def load_floor_masks(fl: str):
  fill_im = Image.open(os.path.join(ASSETS_FLOORS, f"floor_{fl}_fill.png")).convert("RGBA")
  wall_im = Image.open(os.path.join(ASSETS_FLOORS, f"floor_{fl}_walls.png")).convert("RGBA")
  fa = np.array(fill_im.split()[3], dtype=np.uint8).reshape(WORLD_H, 2, WORLD_W, 2).max(axis=(1, 3))
  wa = np.array(wall_im.split()[3], dtype=np.uint8).reshape(WORLD_H, 2, WORLD_W, 2).max(axis=(1, 3))
  return fa, wa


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


def carve_rect(mask: np.ndarray, fa: np.ndarray, x0: int, y0: int, x1: int, y1: int, require_fill: bool = True):
  H, W = mask.shape
  xa = max(1, min(W - 2, x0))
  xb = max(1, min(W - 2, x1))
  ya = max(1, min(H - 2, y0))
  yb = max(1, min(H - 2, y1))
  if xa > xb:
    xa, xb = xb, xa
  if ya > yb:
    ya, yb = yb, ya
  if require_fill:
    mask[ya : yb + 1, xa : xb + 1] |= (fa[ya : yb + 1, xa : xb + 1] > 8)
  else:
    mask[ya : yb + 1, xa : xb + 1] = True


def detect_door_orientation(fa: np.ndarray, wa: np.ndarray, cx: int, cy: int):
  """Decide whether a doorway at (cx, cy) cuts a Vertical ('V', door spans Y)
  or Horizontal ('H', door spans X) wall."""
  H, W = wa.shape
  # Count wall pixels along vertical line vs horizontal line through (cx, cy)
  v_wall = 0
  h_wall = 0
  for d in range(-12, 13):
    if 0 <= cy + d < H and 0 <= cx < W:
      if wa[cy + d, max(0, cx - 2) : min(W, cx + 3)].max() >= 120:
        v_wall += 1
    if 0 <= cx + d < W and 0 <= cy < H:
      if wa[max(0, cy - 2) : min(H, cy + 3), cx + d].max() >= 120:
        h_wall += 1
  # Also check walkable open space along left/right vs up/down
  lr_open = (
      (cx - 10 >= 0 and fa[cy, cx - 10] > 40)
      and (cx + 10 < W and fa[cy, cx + 10] > 40)
  )
  ud_open = (
      (cy - 10 >= 0 and fa[cy - 10, cx] > 40)
      and (cy + 10 < H and fa[cy + 10, cx] > 40)
  )
  if lr_open and not ud_open:
    return "V"
  if ud_open and not lr_open:
    return "H"
  return "V" if v_wall >= h_wall else "H"


def morph_erode(mask: np.ndarray, r: int) -> np.ndarray:
  m = mask.copy()
  for _ in range(r):
    p = np.pad(m, 1, mode="constant", constant_values=False)
    m = p[1:-1, 1:-1] & p[:-2, 1:-1] & p[2:, 1:-1] & p[1:-1, :-2] & p[1:-1, 2:]
  return m


def morph_dilate(mask: np.ndarray, r: int) -> np.ndarray:
  m = mask.copy()
  for _ in range(r):
    p = np.pad(m, 1, mode="constant", constant_values=False)
    m = p[1:-1, 1:-1] | p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:]
  return m


# Additional verified RE9 doors visible in reference/in-game-map.mp4 and floor textures
# that live in separate chapter/environment scenes outside st30_*_gimmick_common.
EXTRA_RE9_DOORS = [
    # 1F
    {"floor": "1F", "name": "CentralHall_EastDouble", "x": 873.5, "y": 536.5, "orient": "V", "double": True},
    {"floor": "1F", "name": "EastWing_WaitingRoom", "x": 1002.5, "y": 536.5, "orient": "V"},
    {"floor": "1F", "name": "WaitingRoom_North", "x": 1128.0, "y": 486.5, "orient": "H"},
    {"floor": "1F", "name": "BloodLab_South", "x": 1192.0, "y": 404.0, "orient": "H"},
    {"floor": "1F", "name": "BloodLab_NE", "x": 1248.5, "y": 376.5, "orient": "V"},
    {"floor": "1F", "name": "BloodLab_EastRoom", "x": 1268.0, "y": 404.0, "orient": "H"},
    {"floor": "1F", "name": "WaitingRoom_East", "x": 1180.5, "y": 546.5, "orient": "V"},
    {"floor": "1F", "name": "Parlor_North", "x": 648.5, "y": 433.0, "orient": "H"},
    {"floor": "1F", "name": "Medication_East", "x": 648.5, "y": 646.0, "orient": "V"},
    {"floor": "1F", "name": "Medication_West", "x": 588.5, "y": 646.5, "orient": "V"},
    {"floor": "1F", "name": "Medication_South", "x": 634.0, "y": 695.0, "orient": "H"},
    {"floor": "1F", "name": "Custodian_West", "x": 402.0, "y": 659.0, "orient": "V"},
    {"floor": "1F", "name": "DiningRoom_South", "x": 612.0, "y": 351.0, "orient": "H"},
    {"floor": "1F", "name": "Garage_North", "x": 386.5, "y": 755.5, "orient": "H"},
    {"floor": "1F", "name": "EastElevator_1F", "x": 1020.0, "y": 659.0, "orient": "V"},
    {"floor": "1F", "name": "Rehab_East", "x": 1351.5, "y": 818.0, "orient": "V"},
    # 2F
    {"floor": "2F", "name": "CentralHall_East2F", "x": 904.5, "y": 558.0, "orient": "V"},
    {"floor": "2F", "name": "Room201_North", "x": 970.0, "y": 338.5, "orient": "H"},
    {"floor": "2F", "name": "Room201_South", "x": 970.0, "y": 372.5, "orient": "H"},
    {"floor": "2F", "name": "Room202_South", "x": 1074.0, "y": 372.5, "orient": "H"},
    {"floor": "2F", "name": "Room203_South", "x": 1362.0, "y": 267.5, "orient": "H"},
    {"floor": "2F", "name": "NursesStation_North", "x": 1280.0, "y": 404.0, "orient": "H"},
    {"floor": "2F", "name": "Conference_East", "x": 1144.0, "y": 589.5, "orient": "V"},
    {"floor": "2F", "name": "Conference_South", "x": 1111.0, "y": 634.5, "orient": "H"},
    # B
    {"floor": "B", "name": "EastElevator_B", "x": 1020.0, "y": 659.0, "orient": "V"},
    {"floor": "B", "name": "Furnace_WestSlide", "x": 624.5, "y": 624.5, "orient": "V"},
    {"floor": "B", "name": "Collection_WestSlide", "x": 631.5, "y": 807.5, "orient": "V"},
    {"floor": "B", "name": "Processing_SWSlide", "x": 302.5, "y": 902.0, "orient": "V"},
    # 3F
    {"floor": "3F", "name": "Directors_EastSlide", "x": 468.0, "y": 434.0, "orient": "V"},
    {"floor": "3F", "name": "WestElevator_W", "x": 515.0, "y": 379.0, "orient": "V"},
    {"floor": "3F", "name": "WestElevator_E", "x": 540.5, "y": 379.0, "orient": "V"},
]


def build_floor_walk_and_doors(fl: str, fid: int, raw_doors: list):
  fa, wa = load_floor_masks(fl)
  H, W = fa.shape
  # Base walkable area, morphologically opened (r=2) to eliminate 1-2px hollow
  # slivers between RE9's double-line wall outlines!
  raw_walk = (fa > 40) & (wa < 120)
  walk = morph_dilate(morph_erode(raw_walk, 2), 2) & raw_walk

  # Keep 1F Courtyard grand curved stairs smoothly walkable (tread lines in wa aren't walls!)
  if fl == "1F":
    # Courtyard central/curved stair zone: fill is clean, only outer wall is non-fill
    cy_y0, cy_y1, cy_x0, cy_x1 = 195, 340, 700, 895
    walk[cy_y0:cy_y1, cy_x0:cy_x1] |= (fa[cy_y0:cy_y1, cy_x0:cy_x1] > 40)
    # Central Hall inner curved stairs (x=730..860, y=430..505)
    walk[430:505, 730:860] |= (fa[430:505, 730:860] > 40) & (wa[430:505, 730:860] < 200)

  # Ensure stair flights & portal zones are cleanly walkable inside their footprints
  for sp in STAIR_PAIRS_DEF:
    for side in (sp["a"], sp["b"]):
      if side["floor"] != fl:
        continue
      qs = side["quad"]
      xs = [p[0] for p in qs]
      ys = [p[1] for p in qs]
      carve_rect(walk, fa, int(min(xs)) + 1, int(min(ys)) + 1,
                 int(max(xs)) - 1, int(max(ys)) - 1, require_fill=False)
      # Also ensure landing point is clearly open (radius 7)
      ex, ey = side["exit"]
      carve_rect(walk, fa, int(ex) - 7, int(ey) - 7, int(ex) + 7, int(ey) + 7,
                 require_fill=True)

  for pp in PORTAL_PAIRS_DEF:
    for side in (pp["a"], pp["b"]):
      if side["floor"] != fl:
        continue
      px, py = int(round(side["x"])), int(round(side["y"]))
      carve_rect(walk, fa, px - 8, py - 8, px + 8, py + 8, require_fill=True)
      ex, ey = int(round(side["exit"][0])), int(round(side["exit"][1]))
      carve_rect(walk, fa, ex - 7, ey - 7, ex + 7, ey + 7, require_fill=True)

  # Shutters block walk along their line (thick 4px cut so walls/navmesh don't cross!)
  shutter_rects = []
  for sh in SHUTTERS_DEF:
    if sh["floor"] != fl:
      continue
    x0, y0, x1, y1 = int(sh["x0"]), int(sh["y0"]), int(sh["x1"]), int(sh["y1"])
    shutter_rects.append((min(x0, x1) - 10, min(y0, y1) - 10,
                          max(x0, x1) + 10, max(y0, y1) + 10))

  def near_shutter(x, y):
    for sx0, sy0, sx1, sy1 in shutter_rects:
      if sx0 <= x <= sx1 and sy0 <= y <= sy1:
        return True
    return False

  # 1. Carve every real RE9 door (from scene extract + verified EXTRA_RE9_DOORS).
  # In RE Engine scenes, single hinged/sliding doors (GmDoorV3 / GmSlideDoorV2)
  # have their origin at the hinge/edge, offset by (-6*cos(yaw), +6*sin(yaw))
  # from the doorway center; double doors (GmDoubleDoorV3) are already centered.
  candidate_doors = []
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
    # Skip if an identical coordinate is already in merged_raw
    if any(abs(d["x"] - ed["x"]) < 10 and abs(d["y"] - ed["y"]) < 10 for d in merged_raw):
      # Still allow explicit orient override if needed
      for d in merged_raw:
        if abs(d["x"] - ed["x"]) < 10 and abs(d["y"] - ed["y"]) < 10:
          d["force_orient"] = ed["orient"]
          if ed.get("double"):
            d["double"] = True
      continue
    merged_raw.append({
        "floor": fl, "name": ed["name"], "x": ed["x"], "y": ed["y"],
        "comps": ["app.GmDoubleDoorV3"] if ed.get("double") else ["app.GmDoorV3"],
        "force_orient": ed["orient"],
    })

  for d in merged_raw:
    cx, cy = int(round(d["x"])), int(round(d["y"]))
    if not (20 <= cx < W - 20 and 20 <= cy < H - 20):
      continue
    if near_shutter(cx, cy):
      continue
    # Skip tiny 1F Restroom individual toilet stall doors (not shown as map doors in RE9)
    if fl == "1F" and d["name"] == "Gm01_055" and 345 <= cx <= 405 and 305 <= cy <= 325:
      continue
    orient = d.get("force_orient") or detect_door_orientation(fa, wa, cx, cy)
    is_double = any("Double" in c for c in d.get("comps", [])) or d.get("double", False)
    half_span = 11 if is_double else 8
    # Carve clean doorway opening perpendicular to the wall
    if orient == "V":
      carve_rect(walk, fa, cx - 9, cy - half_span, cx + 9, cy + half_span, require_fill=True)
    else:
      carve_rect(walk, fa, cx - half_span, cy - 9, cx + half_span, cy + 9, require_fill=True)
    candidate_doors.append({
        "name": d["name"] or f"{fl}_door",
        "cx": cx, "cy": cy, "orient": orient, "double": is_double,
    })

  # 2. Keep shutter cuts closed BEFORE MST seam detection so 2F South shutter stays sealed!
  for sh in SHUTTERS_DEF:
    if sh["floor"] != fl:
      continue
    x0, y0, x1, y1 = int(sh["x0"]), int(sh["y0"]), int(sh["x1"]), int(sh["y1"])
    if abs(y1 - y0) <= abs(x1 - x0):
      walk[max(0, y0 - 2) : min(H, y0 + 3), max(0, min(x0, x1) - 4) : min(W, max(x0, x1) + 5)] = False
    else:
      walk[max(0, min(y0, y1) - 4) : min(H, max(y0, y1) + 5), max(0, x0 - 2) : min(W, x0 + 3)] = False

  # 3. Connect remaining room-panel seams (open archways, elevator doors, stair openings) via MST!
  comp, sizes = label_components(walk)
  fcomp, _ = label_components(fa > 40)
  large = set(i for i, s in enumerate(sizes) if s >= 180)
  pair_pts = {}
  wy_arr, wx_arr = np.where((fa > 40) & ~walk)
  for y, x in zip(wy_arr.tolist(), wx_arr.tolist()):
    if near_shutter(x, y):
      continue
    if 6 <= x < W - 6:
      c1, c2 = int(comp[y, x - 6]), int(comp[y, x + 6])
      if c1 != c2 and c1 in large and c2 in large and fcomp[y, x - 6] == fcomp[y, x + 6]:
        if np.all(fa[y, x - 6 : x + 7] > 10):
          pair_pts.setdefault((min(c1, c2), max(c1, c2), "V"), []).append((x, y))
    if 6 <= y < H - 6:
      c1, c2 = int(comp[y - 6, x]), int(comp[y + 6, x])
      if c1 != c2 and c1 in large and c2 in large and fcomp[y - 6, x] == fcomp[y + 6, x]:
        if np.all(fa[y - 6 : y + 7, x] > 10):
          pair_pts.setdefault((min(c1, c2), max(c1, c2), "H"), []).append((x, y))

  parent = {c: c for c in large}

  def find(a):
    while parent[a] != a:
      parent[a] = parent[parent[a]]
      a = parent[a]
    return a

  edges = []
  for (c1, c2, orient), pts in pair_pts.items():
    xs_p = [p[0] for p in pts]
    ys_p = [p[1] for p in pts]
    span = (max(ys_p) - min(ys_p)) if orient == "V" else (max(xs_p) - min(xs_p))
    # Median point along the seam so it lands squarely on the doorway!
    pts.sort(key=lambda p: p[1] if orient == "V" else p[0])
    mid = pts[len(pts) // 2]
    edges.append((span, len(pts), c1, c2, orient, mid[0], mid[1]))
  edges.sort(reverse=True)
  for span, cnt, c1, c2, orient, mx, my in edges:
    r1, r2 = find(c1), find(c2)
    if r1 != r2:
      parent[r1] = r2
      if orient == "V":
        carve_rect(walk, fa, mx - 8, my - 10, mx + 8, my + 10, require_fill=True)
      else:
        carve_rect(walk, fa, mx - 10, my - 8, mx + 10, my + 8, require_fill=True)

  # Open the Central Hall 1F north-south grand archway wide & smooth
  if fl == "1F":
    carve_rect(walk, fa, 760, 548, 834, 560, require_fill=True)
    # East Wing SE stair approach on 1F (x=1350, y=520..540)
    carve_rect(walk, fa, 1320, 512, 1362, 545, require_fill=True)
    # South Rehab stair approach on 1F (x=1004..1060, y=814..838)
    carve_rect(walk, fa, 1002, 814, 1060, 838, require_fill=False)
    # SW Stairway 1F North landing connection to East corridor (x=340..382, y=612..635)
    carve_rect(walk, fa, 318, 612, 382, 636, require_fill=True)
    # NW Stairway 1F West flight open to South corridor & North landing
    carve_rect(walk, fa, 290, 166, 338, 198, require_fill=True)
    carve_rect(walk, fa, 290, 174, 311, 250, require_fill=True)
  elif fl == "2F":
    # NW Stairway 2F South landing connects West flight (290..310), East flight (316..338), and South hallway (y=242..276)
    carve_rect(walk, fa, 290, 236, 338, 260, require_fill=True)
    carve_rect(walk, fa, 314, 240, 338, 278, require_fill=True)
    carve_rect(walk, fa, 290, 184, 311, 246, require_fill=True)
    carve_rect(walk, fa, 316, 184, 338, 246, require_fill=True)
    # SW Stairway 2F North landing open to North hallway
    carve_rect(walk, fa, 318, 600, 366, 636, require_fill=True)
    carve_rect(walk, fa, 344, 620, 366, 680, require_fill=True)
    # East Wing SE stair approach on 2F
    carve_rect(walk, fa, 1338, 532, 1362, 628, require_fill=False)
    # South Rehab stair approach on 2F
    carve_rect(walk, fa, 964, 814, 1028, 838, require_fill=False)
  elif fl == "3F":
    # NW Stairway 3F East flight open to South landing
    carve_rect(walk, fa, 316, 184, 338, 260, require_fill=False)
    # Attic Ladder 3F clear approach
    carve_rect(walk, fa, 550, 550, 580, 594, require_fill=True)

  # Re-seal shutters cleanly after any nearby carvings (and drop dead-end exterior stubs behind 1F exit shutters)
  if fl == "1F":
    walk[705:, 765:830] = False
    walk[:136, 765:830] = False
  for sh in SHUTTERS_DEF:
    if sh["floor"] != fl:
      continue
    x0, y0, x1, y1 = int(sh["x0"]), int(sh["y0"]), int(sh["x1"]), int(sh["y1"])
    if abs(y1 - y0) <= abs(x1 - x0):
      walk[max(0, y0 - 2) : min(H, y0 + 3), max(0, min(x0, x1) - 4) : min(W, max(x0, x1) + 5)] = False
    else:
      walk[max(0, min(y0, y1) - 4) : min(H, max(y0, y1) + 5), max(0, x0 - 2) : min(W, x0 + 3)] = False

  # 4. Drop tiny isolated noise speckles (< 180 sq units) & fill tiny pinholes (< 60 sq units)
  comp, sizes = label_components(walk)
  keep_mask = np.zeros_like(walk)
  for cid, s in enumerate(sizes):
    if s >= 180:
      keep_mask |= (comp == cid)
  walk = keep_mask

  # Fill tiny interior pinholes (< 50 sq units) that are surrounded by walk
  hcomp, hsizes = label_components(~walk)
  bg_id = int(hcomp[0, 0])
  for cid, s in enumerate(hsizes):
    if cid != bg_id and s < 50:
      walk |= (hcomp == cid)

  # 5. Select clean editable IrDoors from candidate_doors:
  # Each IrDoor must be an exact straight segment spanning across walk (width 11..28),
  # with both endpoints touching ~walk (wall corners) and clear approach on both sides!
  clean_doors = []
  for cd in candidate_doors:
    cx, cy, orient = cd["cx"], cd["cy"], cd["orient"]
    if not walk[cy, cx]:
      continue
    max_half = 18 if cd.get("double") else 15
    if orient == "V":
      y0 = cy
      while y0 > 1 and walk[y0 - 1, cx] and (cy - y0) < max_half:
        y0 -= 1
      y1 = cy
      while y1 < H - 2 and walk[y1 + 1, cx] and (y1 - cy) < max_half:
        y1 += 1
      span = (y1 + 1) - y0
      if span < 11 or span > 30:
        continue
      if walk[y0 - 1, cx] or walk[y1 + 1, cx]:
        continue
      ym = (y0 + y1 + 1) // 2
      ok_l = np.all(walk[max(0, ym - 3) : min(H, ym + 4), max(0, cx - 13) : max(0, cx - 4)])
      ok_r = np.all(walk[max(0, ym - 3) : min(H, ym + 4), min(W, cx + 5) : min(W, cx + 14)])
      if not (ok_l and ok_r):
        continue
      if any(abs(d["cx"] - cx) < 15 and abs(d["cy"] - ym) < 15 for d in clean_doors):
        continue
      clean_doors.append({
          "name": cd["name"], "orient": "V", "cx": cx, "cy": ym,
          "x0": cx, "y0": y0, "x1": cx, "y1": y1 + 1,
          "double": cd.get("double", False),
      })
    else:
      x0 = cx
      while x0 > 1 and walk[cy, x0 - 1] and (cx - x0) < max_half:
        x0 -= 1
      x1 = cx
      while x1 < W - 2 and walk[cy, x1 + 1] and (x1 - cx) < max_half:
        x1 += 1
      span = (x1 + 1) - x0
      if span < 11 or span > 30:
        continue
      if walk[cy, x0 - 1] or walk[cy, x1 + 1]:
        continue
      xm = (x0 + x1 + 1) // 2
      ok_u = np.all(walk[max(0, cy - 13) : max(0, cy - 4), max(0, xm - 3) : min(W, xm + 4)])
      ok_d = np.all(walk[min(H, cy + 5) : min(H, cy + 14), max(0, xm - 3) : min(W, xm + 4)])
      if not (ok_u and ok_d):
        continue
      if any(abs(d["cx"] - xm) < 15 and abs(d["cy"] - cy) < 15 for d in clean_doors):
        continue
      clean_doors.append({
          "name": cd["name"], "orient": "H", "cx": xm, "cy": cy,
          "x0": x0, "y0": cy, "x1": x1 + 1, "y1": cy,
          "double": cd.get("double", False),
      })

  return walk, clean_doors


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
    for py, px in mid_slice[::3]:
      # Measure vertical cross-section at px
      ya, yb = py, py
      while ya > 1 and rid[ya - 1, px] == target_rid and not block_d[ya - 1, px]:
        ya -= 1
      while yb < H - 2 and rid[yb + 1, px] == target_rid and not block_d[yb, px]:
        yb += 1
      if not walk[ya - 1, px] and not walk[yb + 1, px]:
        span_v = (yb + 1) - ya
        if 8 <= span_v <= 60 and not np.any(block_r[ya : yb + 1, px - 1]):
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
        if 8 <= span_h <= 60 and not np.any(block_d[py - 1, xa : xb + 1]):
          cand = (span_h, "H", xa, py, xb + 1, py)
          if best_cut is None or cand[0] < best_cut[0]:
            best_cut = cand
    if best_cut is not None:
      _, orient, x0, y0, x1, y1 = best_cut
      # Make sure it doesn't touch any existing door/chord endpoint
      ok = True
      for existing in clean_doors + open_chords:
        if min(abs(x0 - existing["x0"]), abs(x1 - existing["x1"])) < 3 and min(abs(y0 - existing["y0"]), abs(y1 - existing["y1"])) < 3:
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
    key = (round(p[0], 2), round(p[1], 2))
    vid = vert_map.get(key)
    if vid is None:
      vid = len(nav_verts)
      vert_map[key] = vid
      nav_verts.append((float(key[0]), float(key[1])))
    return vid

  nav_tris = []  # {"v": [v0, v1, v2], "neighbor": [-1,-1,-1], "kind": [0,0,0], "ref": [-1,-1,-1]}
  edge_uses = {}  # (va, vb) -> list of (tri_idx, edge_k)

  def simplify_loop(loop):
    """Collapse tagged portal runs into single straight edges and RDP-simplify wall runs."""
    n = len(loop)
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
          c1 = rdp_simplify(rot[: ib + 1], 1.65)
          c2 = rdp_simplify(rot[ib:] + [rot[0]], 1.65)
          simp = c1[:-1] + c2
        else:
          simp = rdp_simplify(chain, 1.65)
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
    if int(rmask.sum()) < 10:
      continue
    loops = trace_region_loops(rmask, True)
    outers = []
    holes = []
    for lp in loops:
      simp_pts, simp_edges = simplify_loop(lp)
      if len(simp_pts) < 3:
        continue
      a2 = poly_area2(simp_pts)
      if abs(a2) < 2.0:
        continue
      # Emit wall segments for all untagged edges!
      for a, b, tag in simp_edges:
        if tag is None:
          walls.append((float(a[0]), float(a[1]), float(b[0]), float(b[1]), WALL_OUTLINE))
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
    pa = (int(round(nav_verts[u][0])), int(round(nav_verts[u][1])))
    pb = (int(round(nav_verts[v][0])), int(round(nav_verts[v][1])))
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
    walk, clean_doors = build_floor_walk_and_doors(fl, fid, raw_doors)
    rid, num_rooms, final_doors, final_chords = partition_walk_into_rooms(walk, clean_doors)
    floor_walks[fl] = walk

    door_offset = len(all_doors)
    vert_offset = len(all_nav_verts)
    tri_offset = len(all_nav_tris)

    walls, nav_verts, nav_tris = build_floor_geometry(
        fl, fid, walk, rid, num_rooms, final_doors, final_chords, door_offset
    )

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
      x0, y0, x1, y1 = float(d["x0"]), float(d["y0"]), float(d["x1"]), float(d["y1"])
      dx, dy = x1 - x0, y1 - y0
      ln = math.hypot(dx, dy) or 1.0
      all_doors.append({
          "id": new_gid,
          "floor_id": fid,
          "color": DOOR_WHITE,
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
    for x0, y0, x1, y1, wk in walls:
      all_walls.append((fid, wk, 0, x0, y0, x1, y1, 0))

    ys, xs = np.where(walk)
    bmin_x = float(xs.min()) - 16.0 if len(xs) else 0.0
    bmin_y = float(ys.min()) - 16.0 if len(ys) else 0.0
    bmax_x = float(xs.max()) + 16.0 if len(xs) else float(WORLD_W)
    bmax_y = float(ys.max()) + 16.0 if len(ys) else float(WORLD_H)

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
