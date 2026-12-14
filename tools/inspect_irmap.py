#!/usr/bin/env python3
"""Inspect and validate a compiled .irmap file."""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import irmap_format as fmt  # noqa: E402


def main(argv: list[str]) -> int:
  if len(argv) != 2:
    print("usage: inspect_irmap.py <data/care_center.irmap>", file=sys.stderr)
    return 2
  path = argv[1]
  try:
    m = fmt.load(path)
  except (OSError, fmt.IrmapError) as exc:
    print(f"inspect_irmap: error: {exc}", file=sys.stderr)
    return 1

  print(f"== {path} ==")
  print(f"version {m['version']}  size {os.path.getsize(path)} bytes  flags {m['flags']}")
  spawn_x, spawn_y, spawn_floor = m["spawn"]
  print(f"spawn floor {spawn_floor} at ({spawn_x:.2f}, {spawn_y:.2f})")
  print(f"counts: walls {len(m['walls'])}  doors {len(m['doors'])}  shutters {len(m['shutters'])}")
  print(f"        stairs {len(m['stairs'])}  portals {len(m['portals'])}  labels {len(m['labels'])}")
  print(f"        nav verts {len(m['nav_verts'])}  nav tris {len(m['nav_tris'])}")

  for floor in m["floors"]:
    fid = floor["id"]
    walls = sum(1 for w in m["walls"] if w["floor_id"] == fid)
    doors = sum(1 for d in m["doors"] if d["floor_id"] == fid)
    shutters = sum(1 for s in m["shutters"] if s["floor_id"] == fid)
    stairs = sum(1 for s in m["stairs"] if s["floor_id"] == fid)
    portals = sum(1 for p in m["portals"] if p["floor_id"] == fid)
    labels = sum(1 for l in m["labels"] if l["floor_id"] == fid)
    print(f"\n{floor['short_name']}: bounds ({floor['min_x']:.1f},{floor['min_y']:.1f})"
          f" - ({floor['max_x']:.1f},{floor['max_y']:.1f})")
    print(f"  walls {walls}  doors {doors}  shutters {shutters}  stairs {stairs}"
          f"  portals {portals}  labels {labels}  nav tris {floor['nav_tri_count']}")

  print("\ndoors:")
  for door in m["doors"]:
    name = m["get_string"](door["name_offset"], "door")
    color = {fmt.DOOR_WHITE: "white", fmt.DOOR_RED: "red", fmt.DOOR_BLUE: "blue"}[door["color"]]
    print(f"  {door['id']:3d} {m['floors'][door['floor_id']]['short_name']:>2s} {color:5s}"
          f" ({door['x0']:.1f},{door['y0']:.1f})->({door['x1']:.1f},{door['y1']:.1f})  {name}")

  if m["shutters"]:
    print("\nshutters:")
    for shutter in m["shutters"]:
      print(f"  {shutter['id']:3d} {m['floors'][shutter['floor_id']]['short_name']:>2s}"
            f" ({shutter['x0']:.1f},{shutter['y0']:.1f})->({shutter['x1']:.1f},{shutter['y1']:.1f})"
            f" thickness {shutter['thickness']:.1f}")

  print("\nlabels:")
  for label in m["labels"]:
    text = m["get_string"](label["text_offset"], "label")
    print(f"  {m['floors'][label['floor_id']]['short_name']:>2s} ({label['x']:.1f},{label['y']:.1f})"
          f"  {text}")

  # Connectivity sanity: count boundary edges and linked portals.
  boundary = 0
  portal_edges = 0
  for tri in m["nav_tris"]:
    for k in range(3):
      if tri["neighbor"][k] == -1:
        boundary += 1
      elif tri["edge_kind"][k] == fmt.EDGE_VERTICAL_PORTAL:
        portal_edges += 1
  print(f"\nnav: {boundary} boundary edges, {portal_edges} vertical-portal edges")
  print("inspect_irmap: OK")
  return 0


if __name__ == "__main__":
  sys.exit(main(sys.argv))
