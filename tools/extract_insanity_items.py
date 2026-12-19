#!/usr/bin/env python3
"""Extract Grace-accessible Care Center Insanity (ID0040) item spawns.

Filters the RE9 item/gimmick reconnaissance dataset:
  - Insanity difficulty: _AssignDifficulty == "" or contains "ID0040"
  - Grace scenes: chapx_jct001, chap3_01/02/02_00/03/04/05/324 item scenes
    PLUS gimmick-embedded app.ItemCore/app.ItemSpawner pickups in st30_*
    Care Center gimmick scenes
  - Excludes Leon-only chapters chap3_10 / chap3_20 / chap3_40
  - Excludes the 3 Quartz socket placeholders on Central Hall north door Gm01_071
    (st30_005_gimmick_common.scn.21)
  - Excludes Leon-only Warped Closets (folder == "トマホーク棚"): only Leon
    can pry them open with his hatchet, so Grace cannot reach their contents
  - Excludes the orphaned non-Insanity Red Jewel child at 2F (624.8, 466.4)
    (chap3_02_item_00.scn.21); its Unicorn Trinket Box parent is excluded on
    Insanity and moves to 2F (577.9, 614.7) in キーアイテム系/INSANITYONLY
  - Spatial filter: point must fall inside one of the 76 kept sections
    (1F minus Courtyard, all 2F, only 3F M030_003_010)
  - Deduplicates identical (item_id, floor_id, rounded map coords) safe spawners
    exactly like extract_classic_items.py did
  - Remaps floor IDs to kept map order: 0=1F, 1=2F, 2=3F
"""

from __future__ import annotations

import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRATCH = "/home/dylan/.gemini/antigravity-cli/brain/3db9c9c1-7991-44f0-979b-a8cad8b2e6cd/scratch"
RAW_ITEMS = os.path.join(SCRATCH, "all_grace_sources_items_raw.json")
SECTIONS = os.path.join(SCRATCH, "care_center_sections.json")
UVS = os.path.join(ROOT, "assets", "re9", "floors", "re9_item_uvs.json")
OUTPUT = os.path.join(ROOT, "assets", "re9", "floors", "care_center_insanity_items.json")

GRACE_ITEM_SCENES = {
    "chapx_jct001_item.scn.21",
    "chap3_01_item.scn.21",
    "chap3_02_item.scn.21",
    "chap3_02_item_00.scn.21",
    "chap3_03_item.scn.21",
    "chap3_04_item.scn.21",
    "chap3_05_item.scn.21",
    "chap3_324_item.scn.21",
}
LEON_ONLY_SCENES = {
    "chap3_10_item.scn.21",
    "chap3_20_item.scn.21",
    "chap3_40_item.scn.21",
    # chap3_04_st30_085_gimmick_unique is a Leon Care Center revisit gimmick scene.
    "chap3_04_st30_085_gimmick_unique.scn.21",
}
QUARTZ_SOCKET_ITEMS = {"it60_00_048", "it60_00_049", "it60_00_050"}
# Warped Closet ("Tomahawk Cabinet") pickups are Leon-only hatchet openings;
# Grace has no access to any items inside them.
LEON_ONLY_FOLDERS = {"トマホーク棚"}
# In chap3_02_item_00, the 2F (624.8, 466.4) Unicorn Trinket Box is
# non-Insanity (ID0010/0020/0030) and moves on Insanity to (577.9, 614.7).
# Its Red Jewel child kept diff == "" at the old spot, leaving an orphaned
# duplicate at the excluded parent's location. Keep only the Insanity pair.
ORPHANED_KEY_ITEM_EXCLUSIONS = {
    ("chap3_02_item_00.scn.21", "キーアイテム系", "it60_00_047", "2F", 624.8, 466.4),
}
FLOOR_REMAP = {"1F": 0, "2F": 1, "3F": 2}


def point_in_poly(x: float, y: float, poly) -> bool:
  inside = False
  j = len(poly) - 1
  for i in range(len(poly)):
    xi, yi = poly[i]
    xj, yj = poly[j]
    if ((yi > y) != (yj > y)) and (
        x < (xj - xi) * (y - yi) / (yj - yi) + xi
    ):
      inside = not inside
    j = i
  return inside


def is_insanity(diff: str) -> bool:
  d = (diff or "").strip()
  return d == "" or "ID0040" in d


def main() -> None:
  with open(RAW_ITEMS, "r", encoding="utf-8") as f:
    raw = json.load(f)
  with open(SECTIONS, "r", encoding="utf-8") as f:
    sections = json.load(f)
  with open(UVS, "r", encoding="utf-8") as f:
    uvs = json.load(f)

  kept_sections = []
  for sec in sections:
    fn = sec["floor_name"]
    sid = sec["section_id"]
    if fn == "B":
      continue
    if fn == "1F" and sid == "M030_001_400":
      continue
    if fn == "3F" and sid != "M030_003_010":
      continue
    kept_sections.append(sec)
  assert len(kept_sections) == 76

  out = []
  seen = set()
  raw_selected = 0
  for it in raw:
    scene = it["scene"]
    if not is_insanity(it.get("diff", "")):
      continue
    if it.get("folder", "") in LEON_ONLY_FOLDERS:
      continue
    if scene in LEON_ONLY_SCENES:
      continue
    if not (scene in GRACE_ITEM_SCENES or "st30_" in scene):
      continue
    # Exclude the 3 Quartz socket placeholders on Gm01_071 in st30_005.
    if (scene == "st30_005_gimmick_common.scn.21" and
        it["item_id"] in QUARTZ_SOCKET_ITEMS):
      continue
    floor = it["floor"]
    if floor not in FLOOR_REMAP:
      continue
    mx = float(it["map_x"])
    my = float(it["map_y"])
    if any(
        scene == ex_scene
        and it.get("folder", "") == ex_folder
        and it["item_id"] == ex_item
        and floor == ex_floor
        and abs(mx - ex_x) < 0.2
        and abs(my - ex_y) < 0.2
        for (ex_scene, ex_folder, ex_item, ex_floor, ex_x, ex_y)
        in ORPHANED_KEY_ITEM_EXCLUSIONS
    ):
      continue
    hits = [
        s["section_id"]
        for s in kept_sections
        if s["floor_name"] == floor and point_in_poly(mx, my, s["poly"])
    ]
    if not hits:
      continue
    raw_selected += 1
    new_fid = FLOOR_REMAP[floor]
    key = (it["item_id"], new_fid, round(mx * 2.0), round(my * 2.0))
    if key in seen:
      continue
    seen.add(key)

    iid = it["item_id"]
    uvrec = uvs.get("by_name", {}).get(it["name"].lower())
    if uvrec is None:
      for k, v in uvs.get("by_name", {}).items():
        if v.get("item_id") == iid:
          uvrec = v
          break
    icon = None
    if uvrec is not None:
      icon = {"item_id": uvrec["item_id"], "uv": uvrec["uv"]}
    out.append({
        "scene": scene,
        "folder": it.get("folder", ""),
        "src": it.get("src", ""),
        "note": it.get("note", ""),
        "item_id": iid,
        "name": it["name"],
        "desc": uvrec.get("desc", "") if uvrec else "",
        "amount": max(1, int(it.get("amount", 1))),
        "diff": it.get("diff", ""),
        "world": it.get("world", []),
        "map_x": round(mx, 2),
        "map_y": round(my, 2),
        "floor_id": new_fid,
        "floor": floor,
        "sections": sorted(set(hits)),
        "icon": icon,
    })

  out.sort(key=lambda x: (x["floor_id"], x["map_y"], x["map_x"], x["item_id"]))
  with open(OUTPUT, "w", encoding="utf-8") as f:
    json.dump(out, f, indent=1, ensure_ascii=False)
  print(f"Wrote {OUTPUT}: {len(out)} spawns "
        f"(before dedup {raw_selected}), "
        f"{len(set(x['item_id'] for x in out))} unique item IDs")
  for fid, fn in ((0, "1F"), (1, "2F"), (2, "3F")):
    print(f"  {fn}: {sum(1 for x in out if x['floor_id'] == fid)} spawns")


if __name__ == "__main__":
  main()
