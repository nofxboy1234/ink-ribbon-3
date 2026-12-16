#!/usr/bin/env python3
"""Generate src/items_data.h from real RE9 Care Center Standard (Classic) items
and official ui0110_items.png (1280x1280) UVs."""

from __future__ import annotations

import json
import math
import os
import re
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS_FLOORS = os.path.join(ROOT, "assets", "re9", "floors")
IRMAP_PATH = os.path.join(ROOT, "data", "care_center.irmap")
ITEMS_DATA_H = os.path.join(ROOT, "src", "items_data.h")

ATLAS_W = 1280
ATLAS_H = 1280
UV_INSET = 0.5 / 1280.0


def load_irmap_nav(path: str):
  with open(path, "rb") as f:
    data = f.read()
  hdr = struct.unpack_from("<4s13I2f2I", data, 0)
  (
      _magic, _ver, _crc, _flags,
      floor_cnt, wall_cnt, door_cnt, shutter_cnt, stair_cnt, portal_cnt,
      label_cnt, vert_cnt, tri_cnt, str_bytes, _sx, _sy, _sf, _res,
  ) = hdr
  off = 72
  floors = []
  for _ in range(floor_cnt):
    floors.append(struct.unpack_from("<B4s3B4f2I", data, off))
    off += 32
  off += wall_cnt * 24 + door_cnt * 36 + shutter_cnt * 24 + stair_cnt * 104 + portal_cnt * 48
  labels_raw = []
  for _ in range(label_cnt):
    labels_raw.append(struct.unpack_from("<BBHI3f", data, off))
    off += 20
  verts = []
  for _ in range(vert_cnt):
    verts.append(struct.unpack_from("<2f", data, off))
    off += 8
  tris = []
  for _ in range(tri_cnt):
    t = struct.unpack_from("<3I3h3BB3h", data, off)
    tris.append((t[0], t[1], t[2], t[9]))  # v0, v1, v2, floor_id
    off += 28
  strtab = data[off : off + str_bytes]
  labels = []
  for fid, _sc, _fl, toff, lx, ly, _mw in labels_raw:
    end = strtab.find(b"\x00", toff)
    txt = strtab[toff:end].decode("utf-8", errors="replace")
    labels.append((fid, lx, ly, txt))
  return verts, tris, labels


def cross(a, b, c):
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def pt_in_tri(p, a, b, c):
  d1 = cross(a, b, p)
  d2 = cross(b, c, p)
  d3 = cross(c, a, p)
  neg = d1 < -1e-5 or d2 < -1e-5 or d3 < -1e-5
  pos = d1 > 1e-5 or d2 > 1e-5 or d3 > 1e-5
  return not (neg and pos)


def closest_pt_on_seg(p, a, b):
  abx, aby = b[0] - a[0], b[1] - a[1]
  l2 = abx * abx + aby * aby
  if l2 <= 1e-12:
    return a
  t = ((p[0] - a[0]) * abx + (p[1] - a[1]) * aby) / l2
  t = max(0.0, min(1.0, t))
  return (a[0] + t * abx, a[1] + t * aby)


def snap_into_navmesh(fid, x, y, verts, tris_by_floor):
  fl_tris = tris_by_floor[fid]
  for v0, v1, v2 in fl_tris:
    a, b, c = verts[v0], verts[v1], verts[v2]
    if pt_in_tri((x, y), a, b, c):
      return x, y, 0.0
  # Find closest point on any triangle edge, then nudge 0.35 units toward its centroid
  best_d2 = 1e30
  best_pt = (x, y)
  for v0, v1, v2 in fl_tris:
    a, b, c = verts[v0], verts[v1], verts[v2]
    cx = (a[0] + b[0] + c[0]) / 3.0
    cy = (a[1] + b[1] + c[1]) / 3.0
    for ea, eb in ((a, b), (b, c), (c, a)):
      q = closest_pt_on_seg((x, y), ea, eb)
      d2 = (q[0] - x) ** 2 + (q[1] - y) ** 2
      if d2 < best_d2:
        best_d2 = d2
        dx, dy = cx - q[0], cy - q[1]
        ln = math.hypot(dx, dy)
        if ln > 1e-6:
          step = min(0.5, ln * 0.25)
          cand = (q[0] + dx / ln * step, q[1] + dy / ln * step)
        else:
          cand = (cx, cy)
        best_pt = cand
  return best_pt[0], best_pt[1], math.sqrt(best_d2)


def c_escape(s: str) -> str:
  return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", " ").replace("\r", "")


def main():
  with open(os.path.join(ASSETS_FLOORS, "re9_item_uvs.json"), "r", encoding="utf-8") as f:
    uv_cat = json.load(f)
  with open(os.path.join(ASSETS_FLOORS, "care_center_classic_items.json"), "r", encoding="utf-8") as f:
    classic_items = json.load(f)

  # Parse existing 74 IR_ITEM_DEFS from src/items_data.h so every existing enum/stat/description is preserved!
  with open(ITEMS_DATA_H, "r", encoding="utf-8") as f:
    old_h = f.read()

  enum_re = re.compile(r"^\s*(IR_ITEM_[A-Z0-9_]+)\s*=\s*(\d+),", re.M)
  old_enums = [(m.group(1), int(m.group(2))) for m in enum_re.finditer(old_h)]
  def_re = re.compile(
      r'^\s*\{\s*(\d+)u,\s*"([^"]+)",\s*"([^"]+)",\s*(IR_ITEM_CAT_[A-Z_]+),\s*([^,]+),\s*(\d+)u,\s*(\d+)u,\s*(\d+)u,\s*[-0-9.]+f,\s*[-0-9.]+f,\s*[-0-9.]+f,\s*[-0-9.]+f,\s*"([^"]*)"\s*\},',
      re.M,
  )
  defs = []
  for m in def_re.finditer(old_h):
    idx = int(m.group(1))
    defs.append({
        "enum": old_enums[idx][0],
        "slug": m.group(2),
        "name": m.group(3),
        "cat": m.group(4),
        "actions": m.group(5).strip(),
        "max_stack": int(m.group(6)),
        "heal": int(m.group(7)),
        "mag": int(m.group(8)),
        "desc": m.group(9),
    })

  # Append the 3 extra real RE9 Care Center Standard (Classic) items if not already present
  existing_enums = {d["enum"] for d in defs}
  extras = [
      {
          "enum": "IR_ITEM_FIRE_AXE",
          "slug": "fire-axe",
          "name": "Fire Axe",
          "cat": "IR_ITEM_CAT_WEAPON",
          "actions": "IR_ITEM_ACT_EQUIP | IR_ITEM_ACT_EXAMINE | IR_ITEM_ACT_DISCARD",
          "max_stack": 1, "heal": 0, "mag": 0,
          "desc": "Heavy red emergency fire axe recovered from the Care Center attic.",
          "item_id": "it10_10_003",
      },
      {
          "enum": "IR_ITEM_MACHINE_GUN_AMMO",
          "slug": "machine-gun-ammo",
          "name": "Machine Gun Ammo",
          "cat": "IR_ITEM_CAT_AMMO",
          "actions": "IR_ITEM_ACT_COMBINE | IR_ITEM_ACT_EXAMINE | IR_ITEM_ACT_DISCARD",
          "max_stack": 120, "heal": 0, "mag": 0,
          "desc": "High-rate automatic rounds compatible with Care Center submachine guns.",
          "item_id": "it40_03_000",
      },
      {
          "enum": "IR_ITEM_RIFLE_AMMO",
          "slug": "rifle-ammo",
          "name": "Rifle Ammo",
          "cat": "IR_ITEM_CAT_AMMO",
          "actions": "IR_ITEM_ACT_COMBINE | IR_ITEM_ACT_EXAMINE | IR_ITEM_ACT_DISCARD",
          "max_stack": 20, "heal": 0, "mag": 0,
          "desc": "High-velocity bolt-action rifle cartridges for the Classic 70.",
          "item_id": "it40_05_000",
      },
  ]
  for ex in extras:
    if ex["enum"] not in existing_enums:
      defs.append(ex)

  # Map each def to its real RE9 ui0110_items.png UV!
  by_name = uv_cat["by_name"]
  by_id = uv_cat["by_id"]

  # Explicit item_id overrides for craft-only / variant names
  name_to_re9_id = {
      "Fire Axe": "it10_10_003",
      "Mixed Herb (G+G+G)": "it00_00_200",
      "Bottle of Acid": "it20_00_004",
      "Crafting Recipes - Molotov Cocktail": "it99_00_006",
      "Care Center West Wing Map": "it99_00_006",
      "Care Center East Wing Map": "it99_00_006",
      "Raccoon Roundup Map (Rhodes Hill)": "it99_00_006",
      "Classic 70": "it10_05_000",
      "Hunting Knife": "it10_20_000",
      "Moon Quartz": "it60_00_048",
      "Sun Quartz": "it60_00_049",
      "Star Quartz": "it60_00_050",
      "Joint Plug": "it60_00_057",
      "Fuse": "it60_00_058",
      "Screwdriver": "it60_00_074",
      "Leatherbound Notebook": "it60_00_004",
      "East Wing Keycard": "it60_00_045",
      "Steroids": "it00_01_000",
      "Stabilizer": "it00_01_000",
      "Override Manual": "it99_00_006",
      "Tracking Module (Rare)": "it99_50_008",
      "Tracking Module (Legendary)": "it99_50_008",
  }

  # Also build item_id -> def_idx lookup from classic_items names
  name_to_def_idx = {d["name"].lower(): i for i, d in enumerate(defs)}

  fallback_uv = by_id.get("it00_00_000", [0.0, 0.0, 0.0625, 0.0625])
  for i, d in enumerate(defs):
    uv = None
    if "item_id" in d and d["item_id"] in by_id:
      uv = by_id[d["item_id"]]
    elif d["name"].lower() in by_name:
      uv = by_name[d["name"].lower()]["uv"]
    elif d["name"] in name_to_re9_id and name_to_re9_id[d["name"]] in by_id:
      uv = by_id[name_to_re9_id[d["name"]]]
    else:
      # Fuzzy match by name substring in by_name
      nl = d["name"].lower()
      for k, v in by_name.items():
        if nl in k or k in nl:
          uv = v["uv"]
          break
    if uv is None:
      uv = fallback_uv
    d["u0"] = uv[0] + UV_INSET
    d["v0"] = uv[1] + UV_INSET
    d["u1"] = uv[2] - UV_INSET
    d["v1"] = uv[3] - UV_INSET

  # Load compiled navmesh & room labels so every map item is snapped inside a valid navmesh tri
  verts, tris, labels = load_irmap_nav(IRMAP_PATH)
  tris_by_floor = {0: [], 1: [], 2: [], 3: []}
  for v0, v1, v2, fid in tris:
    tris_by_floor[fid].append((v0, v1, v2))

  def nearest_room_name(fid, x, y):
    best = None
    for lfid, lx, ly, txt in labels:
      if lfid != fid:
        continue
      d2 = (lx - x) ** 2 + (ly - y) ** 2
      if best is None or d2 < best[0]:
        best = (d2, txt)
    return best[1] if best else "Care Center"

  # Build IR_MAP_ITEM_SPAWNS from the 225 real Standard (Classic) items!
  spawns = []
  nudged_count = 0
  max_nudge = 0.0
  for it in classic_items:
    nm = it["name"]
    def_idx = name_to_def_idx.get(nm.lower())
    if def_idx is None:
      raise RuntimeError(f"Unmapped RE9 Classic item name: {nm!r} ({it['item_id']})")
    # Also ensure this def has the EXACT UV from the item's own icon record!
    if it.get("icon") and it["icon"].get("uv"):
      uv = it["icon"]["uv"]
      defs[def_idx]["u0"] = uv[0] + UV_INSET
      defs[def_idx]["v0"] = uv[1] + UV_INSET
      defs[def_idx]["u1"] = uv[2] - UV_INSET
      defs[def_idx]["v1"] = uv[3] - UV_INSET

    fid = int(it["floor_id"])
    mx = float(it["map_x"])
    my = float(it["map_y"])
    sx, sy, nd = snap_into_navmesh(fid, mx, my, verts, tris_by_floor)
    if nd > 0.0:
      nudged_count += 1
      if nd > max_nudge:
        max_nudge = nd
    qty = max(1, int(it.get("amount", 1)))
    room = nearest_room_name(fid, sx, sy)
    spawns.append((defs[def_idx]["enum"], fid, sx, sy, qty, room))

  # Sort cleanly by floor, then y, then x
  spawns.sort(key=lambda s: (s[1], s[3], s[2]))

  # Emit src/items_data.h
  lines = []
  lines.append("/* Auto-generated by tools/build_re9_items.py from real RE9 Care Center Standard (Classic) assets. */")
  lines.append("#ifndef IR_ITEMS_DATA_H")
  lines.append("#define IR_ITEMS_DATA_H")
  lines.append("")
  lines.append('#include "items.h"')
  lines.append("")
  lines.append(f"#define IR_ITEM_ATLAS_WIDTH {ATLAS_W}u")
  lines.append(f"#define IR_ITEM_ATLAS_HEIGHT {ATLAS_H}u")
  lines.append(f"#define IR_ITEM_DEF_COUNT {len(defs)}u")
  lines.append(f"#define IR_MAP_ITEM_COUNT {len(spawns)}u")
  lines.append("")
  lines.append("typedef enum IrItemId {")
  for i, d in enumerate(defs):
    lines.append(f"  {d['enum']} = {i},")
  lines.append("} IrItemId;")
  lines.append("")
  lines.append("static const IrItemDef IR_ITEM_DEFS[IR_ITEM_DEF_COUNT] = {")
  for i, d in enumerate(defs):
    lines.append(
        f'  {{ {i}u, "{c_escape(d["slug"])}", "{c_escape(d["name"])}", {d["cat"]}, '
        f'{d["actions"]}, {d["max_stack"]}u, {d["heal"]}u, {d["mag"]}u, '
        f'{d["u0"]:.6f}f, {d["v0"]:.6f}f, {d["u1"]:.6f}f, {d["v1"]:.6f}f, '
        f'"{c_escape(d["desc"])}" }},'
    )
  lines.append("};")
  lines.append("")
  lines.append("static const IrMapItemInit IR_MAP_ITEM_SPAWNS[IR_MAP_ITEM_COUNT] = {")
  for enum_nm, fid, sx, sy, qty, room in spawns:
    lines.append(
        f'  {{ (uint16_t){enum_nm}, {fid}u, {sx:.2f}f, {sy:.2f}f, {qty}u, "{c_escape(room)}" }},'
    )
  lines.append("};")
  lines.append("")
  lines.append("#endif")
  lines.append("")

  with open(ITEMS_DATA_H, "w", encoding="utf-8") as f:
    f.write("\n".join(lines))

  by_fl = [0, 0, 0, 0]
  for s in spawns:
    by_fl[s[1]] += 1
  print(f"Wrote {ITEMS_DATA_H}: {len(defs)} item defs, {len(spawns)} Standard (Classic) spawns "
        f"(B:{by_fl[0]} 1F:{by_fl[1]} 2F:{by_fl[2]} 3F:{by_fl[3]}), "
        f"nudged={nudged_count} (max={max_nudge:.2f} world units)")


if __name__ == "__main__":
  main()
