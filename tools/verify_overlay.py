#!/usr/bin/env python3
"""Project a compiled .irmap back over the MapGenie reference screenshots.

Outputs build/audit/overlay_{B,1F,2F,3F}.png plus a per-floor summary and a
cross-floor staircase/elevator/ladder anchor alignment report.
"""

from __future__ import annotations

import json
import math
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import irmap_format as fmt  # noqa: E402

SOURCE = os.path.join(ROOT, "tools", "map_source.json")
MAP = os.path.join(ROOT, "data", "care_center.irmap")
AUDIT = os.path.join(ROOT, "build", "audit")

CYAN = (80, 210, 255)
MAGENTA = (255, 80, 255)
RED = (255, 70, 70)
BLUE = (90, 170, 255)
YELLOW = (255, 235, 90)
GREEN = (90, 255, 140)
WHITE = (245, 245, 245)

FONT_PATH = os.path.join(ROOT, "assets", "fonts", "ui.ttf")
LABEL_SIZES = {fmt.LABEL_SMALL: 13, fmt.LABEL_NORMAL: 15, fmt.LABEL_MAJOR: 20}


def world_to_px(x: float, y: float, cal: dict) -> tuple[float, float]:
  return (cal["px_origin_x"] + x * cal["px_per_world_unit"],
          cal["px_origin_y"] + y * cal["px_per_world_unit"])


def draw_door(d: ImageDraw.ImageDraw, door: dict, cal: dict) -> None:
  p0 = world_to_px(door["x0"], door["y0"], cal)
  p1 = world_to_px(door["x1"], door["y1"], cal)
  color = {fmt.DOOR_WHITE: MAGENTA, fmt.DOOR_RED: RED, fmt.DOOR_BLUE: BLUE}[door["color"]]
  d.line([p0, p1], fill=color, width=3)
  # Small endpoint ticks make the editable doorway read clearly.
  mx = (p0[0] + p1[0]) * 0.5
  my = (p0[1] + p1[1]) * 0.5
  nx = -(p1[1] - p0[1])
  ny = p1[0] - p0[0]
  ln = math.hypot(nx, ny) or 1.0
  nx /= ln
  ny /= ln
  d.line([(mx - nx * 4, my - ny * 4), (mx + nx * 4, my + ny * 4)], fill=color, width=1)


def draw_shutter(d: ImageDraw.ImageDraw, shutter: dict, cal: dict) -> None:
  p0 = world_to_px(shutter["x0"], shutter["y0"], cal)
  p1 = world_to_px(shutter["x1"], shutter["y1"], cal)
  half = max(2.0, shutter["thickness"] * cal["px_per_world_unit"] * 0.5)
  dx = p1[0] - p0[0]
  dy = p1[1] - p0[1]
  ln = math.hypot(dx, dy) or 1.0
  nx = -dy / ln * half
  ny = dx / ln * half
  poly = [(p0[0] + nx, p0[1] + ny), (p1[0] + nx, p1[1] + ny),
          (p1[0] - nx, p1[1] - ny), (p0[0] - nx, p0[1] - ny)]
  d.polygon(poly, fill=(28, 18, 22), outline=WHITE)
  steps = max(2, int(ln / 8))
  for i in range(steps):
    t = (i + 0.5) / steps
    cx = p0[0] + dx * t
    cy = p0[1] + dy * t
    d.line([(cx - nx * 0.9, cy - ny * 0.9), (cx + nx * 0.9, cy + ny * 0.9)],
           fill=(201, 74, 90), width=2)


def draw_stair(d: ImageDraw.ImageDraw, stair: dict, cal: dict) -> None:
  if stair["shape"] == fmt.STAIR_STRAIGHT:
    pts = [world_to_px(x, y, cal) for x, y in stair["quad"]]
    d.line([pts[0], pts[1]], fill=YELLOW, width=2)
    d.line([pts[2], pts[3]], fill=YELLOW, width=2)
    d.line([pts[0], pts[3]], fill=YELLOW, width=2)
    d.line([pts[1], pts[2]], fill=YELLOW, width=2)
    n = max(1, stair["tread_count"])
    for i in range(1, n):
      t = i / n
      a = (pts[0][0] + (pts[3][0] - pts[0][0]) * t,
           pts[0][1] + (pts[3][1] - pts[0][1]) * t)
      b = (pts[1][0] + (pts[2][0] - pts[1][0]) * t,
           pts[1][1] + (pts[2][1] - pts[1][1]) * t)
      d.line([a, b], fill=YELLOW, width=1)
  else:
    cx, cy = world_to_px(stair["arc_cx"], stair["arc_cy"], cal)
    ri = stair["arc_inner_r"] * cal["px_per_world_unit"]
    ro = stair["arc_outer_r"] * cal["px_per_world_unit"]
    a0 = stair["arc_angle_start"]
    a1 = stair["arc_angle_end"]
    bbox_i = [cx - ri, cy - ri, cx + ri, cy + ri]
    bbox_o = [cx - ro, cy - ro, cx + ro, cy + ro]
    d.arc(bbox_i, a0, a1, fill=YELLOW, width=2)
    d.arc(bbox_o, a0, a1, fill=YELLOW, width=2)
    n = max(1, stair["tread_count"])
    for i in range(n + 1):
      a = math.radians(a0 + (a1 - a0) * i / n)
      p0 = (cx + ri * math.cos(a), cy + ri * math.sin(a))
      p1 = (cx + ro * math.cos(a), cy + ro * math.sin(a))
      d.line([p0, p1], fill=YELLOW, width=1)


def draw_portal(d: ImageDraw.ImageDraw, portal: dict, cal: dict) -> None:
  x, y = world_to_px(portal["x"], portal["y"], cal)
  r = max(6.0, portal["radius"] * cal["px_per_world_unit"])
  d.ellipse([x - r, y - r, x + r, y + r], outline=GREEN, width=2)
  if portal["portal_kind"] == fmt.PORTAL_ELEVATOR:
    d.rectangle([x - 8, y - 8, x + 8, y + 8], outline=GREEN, width=2)
    d.line([x - 8, y - 8, x + 8, y + 8], fill=GREEN, width=1)
    d.line([x - 8, y + 8, x + 8, y - 8], fill=GREEN, width=1)
  else:
    for k in range(-1, 2):
      d.line([(x - 6, y + k * 5), (x + 6, y + k * 5)], fill=GREEN, width=1)
    d.line([(x - 6, y - 10), (x - 6, y + 10)], fill=GREEN, width=1)
    d.line([(x + 6, y - 10), (x + 6, y + 10)], fill=GREEN, width=1)


def load_font(size: int) -> ImageFont.ImageFont:
  try:
    return ImageFont.truetype(FONT_PATH, size)
  except OSError:
    return ImageFont.load_default()


def render_floor(floor: dict, m: dict, source_floor: dict) -> dict:
  cal = source_floor["calibration"]
  ref_path = os.path.join(ROOT, source_floor["reference"])
  img = Image.open(ref_path).convert("RGB")
  d = ImageDraw.Draw(img)
  fid = floor["id"]

  for wall in m["walls"]:
    if wall["floor_id"] != fid:
      continue
    color = YELLOW if wall["wall_kind"] == fmt.WALL_STAIR_RAILING else CYAN
    d.line([world_to_px(wall["x0"], wall["y0"], cal),
            world_to_px(wall["x1"], wall["y1"], cal)], fill=color, width=1)
  for door in m["doors"]:
    if door["floor_id"] == fid:
      draw_door(d, door, cal)
  for shutter in m["shutters"]:
    if shutter["floor_id"] == fid:
      draw_shutter(d, shutter, cal)
  for stair in m["stairs"]:
    if stair["floor_id"] == fid:
      draw_stair(d, stair, cal)
  for portal in m["portals"]:
    if portal["floor_id"] == fid:
      draw_portal(d, portal, cal)
  for label in m["labels"]:
    if label["floor_id"] != fid:
      continue
    text = m["get_string"](label["text_offset"], "label")
    x, y = world_to_px(label["x"], label["y"], cal)
    font = load_font(LABEL_SIZES.get(label["size_class"], 15))
    d.multiline_text((x, y), text.replace(" <-> ", "\n"), font=font, fill=WHITE,
                     anchor="mm", align="center", stroke_width=2, stroke_fill=(0, 0, 0))

  out_dir = AUDIT
  os.makedirs(out_dir, exist_ok=True)
  out_path = os.path.join(out_dir, f"overlay_{floor['short_name']}.png")
  img.save(out_path)
  return {
      "walls": sum(1 for w in m["walls"] if w["floor_id"] == fid),
      "doors": sum(1 for x in m["doors"] if x["floor_id"] == fid),
      "shutters": sum(1 for x in m["shutters"] if x["floor_id"] == fid),
      "stairs": sum(1 for x in m["stairs"] if x["floor_id"] == fid),
      "portals": sum(1 for x in m["portals"] if x["floor_id"] == fid),
      "labels": sum(1 for x in m["labels"] if x["floor_id"] == fid),
      "path": out_path,
  }


def stair_entry(stair: dict) -> tuple[float, float]:
  if stair["shape"] == fmt.STAIR_CURVED_ARC:
    a = math.radians(stair["arc_angle_start"])
    r = (stair["arc_inner_r"] + stair["arc_outer_r"]) * 0.5
    return (stair["arc_cx"] + r * math.cos(a), stair["arc_cy"] + r * math.sin(a))
  q = stair["quad"]
  return ((q[0][0] + q[1][0]) * 0.5, (q[0][1] + q[1][1]) * 0.5)


def main() -> int:
  try:
    m = fmt.load(MAP)
    source = json.load(open(SOURCE, "r", encoding="utf-8"))
  except (OSError, fmt.IrmapError, json.JSONDecodeError) as exc:
    print(f"verify_overlay: error: {exc}", file=sys.stderr)
    return 1

  source_by_id = {int(f["id"]): f for f in source["floors"]}
  print("== overlay audit ==")
  for floor in m["floors"]:
    stats = render_floor(floor, m, source_by_id[floor["id"]])
    print(f"{floor['short_name']:>2s}: walls {stats['walls']:4d}  doors {stats['doors']:3d}"
          f"  shutters {stats['shutters']:2d}  stairs {stats['stairs']:2d}"
          f"  portals {stats['portals']:2d}  labels {stats['labels']:2d}"
          f"  -> {os.path.relpath(stats['path'], ROOT)}")

  print("\n== vertical anchor alignment ==")
  any_pair = False
  stairs = {s["id"]: s for s in m["stairs"]}
  for stair in m["stairs"]:
    paired = stair["paired_stair_id"]
    if paired == fmt.IR_NO_ID or paired not in stairs or paired <= stair["id"]:
      continue
    other = stairs[paired]
    e0 = stair_entry(other)
    e1 = stair_entry(stair)
    d0 = math.hypot(stair["exit_x"] - e0[0], stair["exit_y"] - e0[1])
    d1 = math.hypot(other["exit_x"] - e1[0], other["exit_y"] - e1[1])
    status = "OK" if max(d0, d1) <= 12.0 else "FAIL"
    print(f"  stair {stair['id']:2d} <-> {paired:2d}: {d0:6.2f} / {d1:6.2f} world units  {status}")
    any_pair = True
  portals = {p["id"]: p for p in m["portals"]}
  for portal in m["portals"]:
    paired = portal["paired_portal_id"]
    if paired == fmt.IR_NO_ID or paired not in portals or paired <= portal["id"]:
      continue
    other = portals[paired]
    d = math.hypot(portal["x"] - other["x"], portal["y"] - other["y"])
    status = "OK" if d <= 2.0 else "FAIL"
    print(f"  portal {portal['id']:2d} <-> {paired:2d}: shaft delta {d:6.2f} world units  {status}")
    any_pair = True
  if not any_pair:
    print("  (no paired stairs or portals in this map)")
  print("\nverify_overlay: wrote 4 overlays to build/audit/")
  return 0


if __name__ == "__main__":
  sys.exit(main())
