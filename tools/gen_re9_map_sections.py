#!/usr/bin/env python3
"""Generate src/re9_map_sections.h from RE9 Care Center section metadata.

Keeps only Grace-reachable sections:
  - 1F: all sections except Courtyard M030_001_400 (43 kept)
  - 2F: all sections (32 kept)
  - 3F: only NW staircase vestibule M030_003_010 (1 kept)
  - Basement (floor_B, M030_102_*) removed entirely

Floor IDs are remapped to 0=1F, 1=2F, 2=3F.
Atlas IDs are remapped to 0=1F-0, 1=1F-1, 2=2F, 3=3F.
"""

from __future__ import annotations

import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRATCH = "/home/dylan/.gemini/antigravity-cli/brain/3db9c9c1-7991-44f0-979b-a8cad8b2e6cd/scratch"
SOURCE = os.path.join(SCRATCH, "care_center_sections.json")
OUTPUT = os.path.join(ROOT, "src", "re9_map_sections.h")

FLOOR_REMAP = {"1F": 0, "2F": 1, "3F": 2}
ATLAS_BY_TEX = {
    "ui2500_m030_001_0_0_iam.png": 0,
    "ui2500_m030_001_0_1_iam.png": 0,
    "ui2500_m030_001_1_0_iam.png": 1,
    "ui2500_m030_001_1_1_iam.png": 1,
    "ui2500_m030_002_0_iam.png": 2,
    "ui2500_m030_002_1_iam.png": 2,
    "ui2500_m030_003_0_iam.png": 3,
    "ui2500_m030_003_1_iam.png": 3,
}


def keep_section(sec: dict) -> bool:
  fn = sec["floor_name"]
  sid = sec["section_id"]
  if fn == "B":
    return False
  if fn == "1F":
    return sid != "M030_001_400"
  if fn == "2F":
    return True
  if fn == "3F":
    return sid == "M030_003_010"
  return False


def fmt_piece(p: dict) -> str:
  tex = p["tex"]
  if tex not in ATLAS_BY_TEX:
    raise RuntimeError(f"unmapped atlas texture {tex!r} for section piece")
  atlas = ATLAS_BY_TEX[tex]
  return (
      f"{{ {atlas}u, {int(p.get('flags', 0)) & 0xFF}u, "
      f"{p['wx0']:.2f}f, {p['wy0']:.2f}f, {p['wx1']:.2f}f, {p['wy1']:.2f}f, "
      f"{p['u0']:.6f}f, {p['v0']:.6f}f, {p['u1']:.6f}f, {p['v1']:.6f}f }}"
  )


def fmt_pieces(pieces: list[dict]) -> str:
  if not pieces:
    return "{ }"
  return "{ " + ", ".join(fmt_piece(p) for p in pieces) + " }"


def main() -> None:
  with open(SOURCE, "r", encoding="utf-8") as f:
    all_secs = json.load(f)

  kept = [s for s in all_secs if keep_section(s)]
  assert len(kept) == 76, f"expected 76 kept sections, got {len(kept)}"
  assert sum(1 for s in kept if s["floor_name"] == "1F") == 43
  assert sum(1 for s in kept if s["floor_name"] == "2F") == 32
  assert sum(1 for s in kept if s["floor_name"] == "3F") == 1

  lines: list[str] = []
  lines.append("#ifndef IR_RE9_MAP_SECTIONS_H")
  lines.append("#define IR_RE9_MAP_SECTIONS_H")
  lines.append("")
  lines.append("#include <stdint.h>")
  lines.append("")
  lines.append("/* Auto-generated from official RE9 Care Center map metadata:")
  lines.append("   - natives/stm/gameassets/gui/userdata/map/guimaparea_m030.user.3")
  lines.append("   - natives/stm/gameassets/gui/userdata/guimapitemsetdata.user.3")
  lines.append("   - natives/stm/gui/ui2500/tex/ui2500_m030_*.uvs.8")
  lines.append("   - natives/stm/gui/ui2500/gui/ui2500_m030_*.gui.900043")
  lines.append("   Filtered to 76 Grace-reachable Care Center sections:")
  lines.append("   43 on 1F (floor_id=0, Courtyard M030_001_400 removed),")
  lines.append("   32 on 2F (floor_id=1), 1 on 3F (floor_id=2, M030_003_010 only).")
  lines.append("   Basement floor_B (M030_102_*) and removed 3F 020..120 sections omitted. */")
  lines.append("")
  lines.append(f"#define IR_RE9_SECTION_COUNT {len(kept)}u")
  lines.append("#define IR_RE9_SECTION_MAX_VERTS 18u")
  lines.append("#define IR_RE9_SECTION_MAX_PIECES 4u")
  lines.append("#define IR_RE9_MAP_ATLAS_COUNT 4u")
  lines.append("")
  lines.append("#define IR_RE9_MAP_BIT_WEST_WING 1u")
  lines.append("#define IR_RE9_MAP_BIT_EAST_WING 2u")
  lines.append("#define IR_RE9_MAP_BIT_BASEMENT  4u")
  lines.append("")
  lines.append("typedef struct IrRe9MapPiece {")
  lines.append("  uint8_t atlas_id; /* 0=1F-0, 1=1F-1, 2=2F, 3=3F */")
  lines.append("  uint8_t uv_flags; /* 0=normal, 1=90deg UV rotation */")
  lines.append("  float wx0;")
  lines.append("  float wy0;")
  lines.append("  float wx1;")
  lines.append("  float wy1;")
  lines.append("  float u0;")
  lines.append("  float v0;")
  lines.append("  float u1;")
  lines.append("  float v1;")
  lines.append("} IrRe9MapPiece;")
  lines.append("")
  lines.append("typedef struct IrRe9MapSectionDef {")
  lines.append("  uint8_t floor_id;")
  lines.append("  uint8_t map_item_mask;")
  lines.append("  uint8_t poly_count;")
  lines.append("  uint8_t line_count;")
  lines.append("  uint8_t fill_count;")
  lines.append("  float min_x;")
  lines.append("  float min_y;")
  lines.append("  float max_x;")
  lines.append("  float max_y;")
  lines.append("  float poly_x[IR_RE9_SECTION_MAX_VERTS];")
  lines.append("  float poly_y[IR_RE9_SECTION_MAX_VERTS];")
  lines.append("  IrRe9MapPiece line_pieces[IR_RE9_SECTION_MAX_PIECES];")
  lines.append("  IrRe9MapPiece fill_pieces[IR_RE9_SECTION_MAX_PIECES];")
  lines.append("} IrRe9MapSectionDef;")
  lines.append("")
  lines.append("static const IrRe9MapSectionDef IR_RE9_SECTIONS[IR_RE9_SECTION_COUNT] = {")
  for idx, sec in enumerate(kept):
    poly = sec["poly"]
    line_pieces = sec.get("line_pieces", [])
    fill_pieces = sec.get("fill_pieces", [])
    assert len(poly) <= 18
    assert len(line_pieces) <= 4 and len(fill_pieces) <= 4
    xs = [p[0] for p in poly]
    ys = [p[1] for p in poly]
    fid = FLOOR_REMAP[sec["floor_name"]]
    lines.append(
        f"  /* [{idx:3d}] {sec['section_id']} ({sec['floor_name']} / {sec['panel_name']}) */"
    )
    lines.append("  {")
    lines.append(
        f"    {fid}u, {int(sec.get('map_item_mask', 0)) & 0xFF}u, "
        f"{len(poly)}u, {len(line_pieces)}u, {len(fill_pieces)}u,"
    )
    lines.append(
        f"    {min(xs):.2f}f, {min(ys):.2f}f, {max(xs):.2f}f, {max(ys):.2f}f,"
    )
    lines.append("    { " + ", ".join(f"{p[0]:.2f}f" for p in poly) + " },")
    lines.append("    { " + ", ".join(f"{p[1]:.2f}f" for p in poly) + " },")
    lines.append(f"    {fmt_pieces(line_pieces)},")
    lines.append(f"    {fmt_pieces(fill_pieces)}")
    lines.append("  },")
  lines.append("};")
  lines.append("")
  lines.append("#endif")
  lines.append("")

  with open(OUTPUT, "w", encoding="utf-8") as f:
    f.write("\n".join(lines))
  print(f"Wrote {OUTPUT}: {len(kept)} kept sections "
        f"(43 1F, 32 2F, 1 3F), atlas_count=4")


if __name__ == "__main__":
  main()
