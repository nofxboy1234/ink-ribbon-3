#!/usr/bin/env python3
"""Generate src/items_data.h from Care Center Insanity items and render the
Grace-accessible Insanity item icon contact sheet."""

from __future__ import annotations

import json
import math
import os
import re
import struct
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASSETS_FLOORS = os.path.join(ROOT, "assets", "re9", "floors")
IRMAP_PATH = os.path.join(ROOT, "data", "care_center.irmap")
ITEMS_DATA_H = os.path.join(ROOT, "src", "items_data.h")
ITEMS_JSON = os.path.join(ASSETS_FLOORS, "care_center_insanity_items.json")
ICON_ATLAS = os.path.join(ROOT, "assets", "re9", "sprites", "ui0110_items.png")
CONTACT_SHEET = os.path.join(ROOT, "notes", "grace_insanity_item_icons.png")
FONT_PATH = os.path.join(ROOT, "assets", "re9", "fonts", "UniversNextPro-Cond.otf")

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
  for _ in range(floor_cnt):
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


NEW_DEFS = [
    {
        "enum": "IR_ITEM_RIP_KNIFE",
        "slug": "rip-knife",
        "name": "R.I.P. Knife",
        "cat": "IR_ITEM_CAT_WEAPON",
        "actions": "IR_ITEM_ACT_EQUIP | IR_ITEM_ACT_EXAMINE | IR_ITEM_ACT_DISCARD",
        "max_stack": 1, "heal": 0, "mag": 0,
        "desc": "A knife coated in a special chemical. It has an anticoagulant agent, which allows more blood to be collected from an infected enemy.",
        "item_id": "it10_20_007",
    },
    {
        "enum": "IR_ITEM_BLOOD_SPECIMEN_POLYMERIZED",
        "slug": "blood-specimen-polymerized",
        "name": "Blood Specimen (Polymerized)",
        "cat": "IR_ITEM_CAT_KEY",
        "actions": "IR_ITEM_ACT_USE | IR_ITEM_ACT_EXAMINE",
        "max_stack": 1, "heal": 0, "mag": 0,
        "desc": "A sample of mutated blood. Analyzing it with a laser microscope allows you to craft an R.I.P. Knife and large amounts of handgun ammo.",
        "item_id": "it60_00_120",
    },
]


# Grace-craftable items that do not appear as Care Center Insanity map pickups.
# Included on the contact sheet even though their spawn count is 0.
CRAFT_ONLY_ITEM_IDS = {
    "IR_ITEM_HEMOLYTIC_INJECTOR": "it99_50_001",
    "IR_ITEM_MOLOTOV_COCKTAIL": "it20_00_002",
    "IR_ITEM_BOTTLE_OF_ACID": "it20_00_005",
    "IR_ITEM_MIXED_HERB_GG": "it00_00_100",
    "IR_ITEM_MIXED_HERB_GGG": "it00_00_200",
}


def build_contact_sheet(defs, spawn_counts, uv_by_id=None):
  from PIL import Image, ImageDraw, ImageFont

  if uv_by_id is None:
    with open(os.path.join(ASSETS_FLOORS, "re9_item_uvs.json"), "r", encoding="utf-8") as f:
      uv_by_id = json.load(f)["by_id"]

  def load_font(size):
    try:
      return ImageFont.truetype(FONT_PATH, size)
    except Exception:
      return ImageFont.load_default()

  group_order = [
      ("Weapons", "IR_ITEM_CAT_WEAPON", (198, 68, 74)),
      ("Ammo", "IR_ITEM_CAT_AMMO", (206, 146, 58)),
      ("Recovery", "IR_ITEM_CAT_RECOVERY", (89, 176, 108)),
      ("Crafting", "IR_ITEM_CAT_CRAFTING", (150, 116, 202)),
      ("Keys / Puzzle / Tools", "IR_ITEM_CAT_KEY", (67, 157, 207)),
      ("Upgrades / Charms / Misc", "MISC", (132, 148, 166)),
  ]
  cat_to_group = {}
  for gi, (label, cat, col) in enumerate(group_order):
    if cat == "MISC":
      for c in ("IR_ITEM_CAT_UPGRADE", "IR_ITEM_CAT_CHARM", "IR_ITEM_CAT_MISC"):
        cat_to_group[c] = (gi, label, col)
    else:
      cat_to_group[cat] = (gi, label, col)
  badge_short = {
      "Weapons": "WEAPON",
      "Ammo": "AMMO",
      "Recovery": "RECOVERY",
      "Crafting": "CRAFTING",
      "Keys / Puzzle / Tools": "KEY / TOOL",
      "Upgrades / Charms / Misc": "MISC",
  }

  unique = []
  for i, d in enumerate(defs):
    cnt = spawn_counts.get(d["enum"], 0)
    is_craft_only = d["enum"] in CRAFT_ONLY_ITEM_IDS
    if cnt > 0 or is_craft_only:
      crafted = cnt == 0 and is_craft_only
      if crafted:
        uv = uv_by_id.get(CRAFT_ONLY_ITEM_IDS[d["enum"]])
        if uv is not None:
          d = dict(d)
          d["u0"] = uv[0] + UV_INSET
          d["v0"] = uv[1] + UV_INSET
          d["u1"] = uv[2] - UV_INSET
          d["v1"] = uv[3] - UV_INSET
      gi, glabel, gcol = cat_to_group.get(d["cat"], (5, "Misc", (132, 148, 166)))
      unique.append((gi, d["name"].casefold(), d, cnt, glabel, gcol, crafted))
  unique.sort(key=lambda x: (x[0], x[1]))

  atlas = Image.open(ICON_ATLAS).convert("RGBA")
  aw, ah = atlas.size
  cols = 8
  card_w, card_h = 180, 210
  gap = 12
  margin = 24
  banner_h = 92
  rows = (len(unique) + cols - 1) // cols
  width = margin * 2 + cols * card_w + (cols - 1) * gap
  height = banner_h + margin + rows * card_h + (rows - 1) * gap + margin
  sheet = Image.new("RGBA", (width, height), (18, 21, 27, 255))
  draw = ImageDraw.Draw(sheet)

  # Title banner
  draw.rectangle((0, 0, width, banner_h), fill=(29, 34, 43, 255))
  draw.line((0, banner_h - 1, width, banner_h - 1), fill=(196, 168, 96, 255), width=2)
  title = f"Care Center \u2014 Grace Accessible & Craftable Items (Insanity) \u2014 {len(unique)} Unique Icons"
  title_font = load_font(32)
  tb = draw.textbbox((0, 0), title, font=title_font)
  tw, th = tb[2] - tb[0], tb[3] - tb[1]
  draw.text(((width - tw) / 2, (banner_h - th) / 2 - 4), title,
            font=title_font, fill=(238, 232, 214, 255))

  name_font = load_font(15)
  small_font = load_font(11)
  badge_font = load_font(9)

  def wrap_text(text, font, max_w, max_lines=2):
    words = text.split()
    lines = []
    cur = ""
    for w in words:
      cand = w if not cur else cur + " " + w
      if draw.textlength(cand, font=font) <= max_w:
        cur = cand
      else:
        if cur:
          lines.append(cur)
        cur = w
    if cur:
      lines.append(cur)
    if len(lines) > max_lines:
      # Try smaller font handled by caller; truncate as last resort.
      lines = lines[:max_lines]
      last = lines[-1]
      while len(last) > 1 and draw.textlength(last + "\u2026", font=font) > max_w:
        last = last[:-1]
      lines[-1] = last.rstrip() + "\u2026"
    return lines

  for idx, (_gi, _sortname, d, cnt, glabel, gcol, crafted) in enumerate(unique):
    r = idx // cols
    c = idx % cols
    x = margin + c * (card_w + gap)
    y = banner_h + margin + r * (card_h + gap)

    # Card background + border + category color bar
    draw.rounded_rectangle((x, y, x + card_w - 1, y + card_h - 1),
                           radius=10, fill=(31, 36, 45, 255),
                           outline=(62, 70, 84, 255), width=2)
    draw.rounded_rectangle((x + 1, y + 1, x + card_w - 2, y + 11),
                           radius=10, fill=(*gcol, 255))
    draw.rectangle((x + 1, y + 8, x + card_w - 2, y + 11), fill=(*gcol, 255))

    # Category badge pill
    badge = badge_short.get(glabel, "MISC")
    bbf = draw.textbbox((0, 0), badge, font=badge_font)
    bw = bbf[2] - bbf[0] + 12
    bh = 16
    bx = x + 8
    by = y + 17
    draw.rounded_rectangle((bx, by, bx + bw, by + bh), radius=5,
                           fill=(*gcol, 230))
    draw.text((bx + 6, by + 2), badge, font=badge_font, fill=(250, 250, 250, 255))

    # Crop official UV icon and center on card
    u0, v0, u1, v1 = d["u0"], d["v0"], d["u1"], d["v1"]
    ix0 = max(0, int(math.floor(u0 * aw)))
    iy0 = max(0, int(math.floor(v0 * ah)))
    ix1 = min(aw, int(math.ceil(u1 * aw)))
    iy1 = min(ah, int(math.ceil(v1 * ah)))
    icon = atlas.crop((ix0, iy0, ix1, iy1))
    target = 106
    scale = min(target / max(1, icon.width), target / max(1, icon.height))
    nw = max(1, int(round(icon.width * scale)))
    nh = max(1, int(round(icon.height * scale)))
    icon = icon.resize((nw, nh), Image.LANCZOS)
    ix = x + (card_w - nw) // 2
    iy = y + 18 + (target - nh) // 2
    sheet.alpha_composite(icon, (ix, iy))

    # Item name (wrapped, shrink if needed)
    nf = name_font
    max_text_w = card_w - 18
    lines = wrap_text(d["name"], nf, max_text_w, max_lines=2)
    if len(lines) > 2 or any(draw.textlength(ln, font=nf) > max_text_w for ln in lines):
      nf = load_font(13)
      lines = wrap_text(d["name"], nf, max_text_w, max_lines=2)
    line_h = 17
    total_h = len(lines) * line_h
    ty = y + 132 + (36 - total_h) // 2
    for ln in lines:
      lw = draw.textlength(ln, font=nf)
      draw.text((x + (card_w - lw) / 2, ty), ln, font=nf,
                fill=(238, 238, 238, 255))
      ty += line_h

    # Slug + spawn count
    slug_line = f"{d['slug']} (crafted)" if crafted else f"{d['slug']} (x{cnt})"
    sf = small_font
    while sf.size > 8 and draw.textlength(slug_line, font=sf) > max_text_w:
      sf = load_font(sf.size - 1)
    sw = draw.textlength(slug_line, font=sf)
    draw.text((x + (card_w - sw) / 2, y + card_h - 27), slug_line,
              font=sf, fill=(164, 178, 196, 255))

  os.makedirs(os.path.dirname(CONTACT_SHEET), exist_ok=True)
  sheet.save(CONTACT_SHEET)
  return width, height, len(unique)


def main():
  with open(os.path.join(ASSETS_FLOORS, "re9_item_uvs.json"), "r", encoding="utf-8") as f:
    uv_cat = json.load(f)
  with open(ITEMS_JSON, "r", encoding="utf-8") as f:
    insanity_items = json.load(f)

  # Parse existing IR_ITEM_DEFS from src/items_data.h so every existing
  # enum/stat/description referenced by the C runtime is preserved.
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

  existing_enums = {d["enum"] for d in defs}
  # Preserve the 3 extra Classic item definitions from the previous build.
  classic_extras = [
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
  for ex in classic_extras + NEW_DEFS:
    if ex["enum"] not in existing_enums:
      defs.append(dict(ex))
      existing_enums.add(ex["enum"])
    else:
      # Ensure appended Insanity definitions stay in sync on repeated builds.
      for d in defs:
        if d["enum"] == ex["enum"]:
          for k in ("slug", "name", "cat", "actions", "max_stack", "heal", "mag", "desc"):
            d[k] = ex[k]
          break

  # Map each def to its official RE9 ui0110_items.png UV.
  by_name = uv_cat["by_name"]
  by_id = uv_cat["by_id"]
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
      "West Wing Keycard": "it60_00_045",
      "Pantry Key": "it60_00_069",
      "Steroids": "it00_01_000",
      "Stabilizer": "it00_01_000",
      "Override Manual": "it99_00_006",
      "Tracking Module (Rare)": "it99_50_008",
      "Tracking Module (Legendary)": "it99_50_008",
      "Tracking Module (Common)": "it99_50_008",
      "R.I.P. Knife": "it10_20_007",
      "Blood Specimen (Polymerized)": "it60_00_120",
      "Machine Gun Ammo": "it40_03_000",
      "Rifle Ammo": "it40_05_000",
      "Lighter": "it99_05_000",
      "Cherub Key": "it60_00_013",
      "Connoisseur Charm": "it30_00_702",
      "Eye Spy Charm": "it99_07_003",
      "Stakeout Takeout Charm": "it99_07_001",
      "Hip Pouch": "it99_01_000",
      "Leatherbound Notebook": "it60_00_122",
      "Raccoon Roundup Map (Rhodes Hill)": "it99_00_008",
      "Pencil": "it60_00_004",
  }
  explicit_item_ids = {ex["name"]: ex["item_id"] for ex in classic_extras + NEW_DEFS}
  fallback_uv = by_id.get("it00_00_000", [0.0, 0.0, 0.0625, 0.0625])
  for d in defs:
    uv = None
    iid = explicit_item_ids.get(d["name"]) or name_to_re9_id.get(d["name"])
    if iid and iid in by_id:
      uv = by_id[iid]
    elif d["name"].lower() in by_name:
      uv = by_name[d["name"].lower()]["uv"]
    else:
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
  tris_by_floor = {0: [], 1: [], 2: []}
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

  name_to_def_idx = {d["name"].lower(): i for i, d in enumerate(defs)}
  item_id_to_def_idx = {}
  for d in defs:
    iid = explicit_item_ids.get(d["name"]) or name_to_re9_id.get(d["name"])
    if iid:
      item_id_to_def_idx[iid] = name_to_def_idx[d["name"].lower()]

  spawns = []
  nudged_count = 0
  max_nudge = 0.0
  for it in insanity_items:
    nm = it["name"]
    def_idx = name_to_def_idx.get(nm.lower())
    if def_idx is None:
      def_idx = item_id_to_def_idx.get(it["item_id"])
    if def_idx is None:
      raise RuntimeError(f"Unmapped RE9 Insanity item name: {nm!r} ({it['item_id']})")
    if it.get("icon") and it["icon"].get("uv"):
      uv = it["icon"]["uv"]
      defs[def_idx]["u0"] = uv[0] + UV_INSET
      defs[def_idx]["v0"] = uv[1] + UV_INSET
      defs[def_idx]["u1"] = uv[2] - UV_INSET
      defs[def_idx]["v1"] = uv[3] - UV_INSET

    fid = int(it["floor_id"])
    if fid not in (0, 1, 2):
      raise RuntimeError(f"Invalid remapped floor_id {fid} for {nm}")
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

  lines = []
  lines.append("/* Auto-generated by tools/build_re9_items.py from Grace-accessible RE9 Care Center Insanity (ID0040) items. */")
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

  by_fl = [0, 0, 0]
  for s in spawns:
    by_fl[s[1]] += 1
  spawn_counts = Counter(s[0] for s in spawns)
  print(f"Wrote {ITEMS_DATA_H}: {len(defs)} item defs, {len(spawns)} Insanity spawns "
        f"(1F:{by_fl[0]} 2F:{by_fl[1]} 3F:{by_fl[2]}), "
        f"nudged={nudged_count} (max={max_nudge:.2f} world units)")
  w, h, n = build_contact_sheet(defs, spawn_counts, by_id)
  print(f"Wrote {CONTACT_SHEET}: {w}x{h} contact sheet, {n} unique icons")


if __name__ == "__main__":
  main()
