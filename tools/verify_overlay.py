#!/usr/bin/env python3
"""Project the compiled IRMP v2 vectors over each MapGenie reference image.

Also implements the hard Silhouette Alignment Gate: the union of every floor's
walkable NavMesh triangles is projected back into the reference PNG pixel space
and compared with the non-black map silhouette.  Any floor below IoU 0.94 makes
this tool exit non-zero.
"""

from __future__ import annotations

import json
import os
import sys

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import irmap_format as fmt  # noqa: E402

IRMAP = os.path.join(ROOT, "data", "care_center.irmap")
SOURCE = os.path.join(ROOT, "tools", "map_source.json")
OUTDIR = os.path.join(ROOT, "build", "audit")
FONT = os.path.join(ROOT, "assets", "fonts", "ui.ttf")
IOU_MIN = 0.94

CYAN = (80, 220, 255, 255)
MAGENTA = (255, 70, 255, 255)
RED = (255, 60, 60, 255)
YELLOW = (255, 235, 90, 255)
GREEN = (90, 255, 140, 255)
WHITE = (255, 255, 255, 255)
FILL = (40, 180, 120, 34)


def load_source() -> dict:
    with open(SOURCE, "r", encoding="utf-8") as f:
        return json.load(f)


def reference_silhouette(name: str) -> np.ndarray:
    path = os.path.join(ROOT, "reference", f"floor_{name}.png")
    a = np.asarray(Image.open(path).convert("L"))
    m = (a > 20).astype(np.uint8)
    m[:130, :] = 0
    m[:, 2470:] = 0
    m[1140:, 2470:] = 0
    m[:260, :30] = 0
    if name == "2F":
        m[:440, 2020:] = 0
    n, lab, stats, _ = cv2.connectedComponentsWithStats(m, 8)
    keep = np.zeros_like(m)
    for i in range(1, n):
        if stats[i, 4] >= 3000:
            keep[lab == i] = 1
    return keep.astype(bool)


def project_floor(floor: dict):
    cal = floor["calibration"]
    ox, oy = float(cal["px_origin_x"]), float(cal["px_origin_y"])
    s = float(cal["px_per_world_unit"])

    def px(p):
        return (p[0] * s + ox, p[1] * s + oy)

    return px


def rasterize_nav(m: dict, floor: dict, sfloor: dict, size):
    px = project_floor(sfloor)
    img = Image.new("L", size, 0)
    d = ImageDraw.Draw(img)
    for tri in m["nav_tris"]:
        if tri["floor_id"] != floor["id"]:
            continue
        pts = [px(m["nav_verts"][v]) for v in tri["v"]]
        d.polygon(pts, fill=255)
    return np.asarray(img) > 127


def draw_arrow(d: ImageDraw.ImageDraw, p, q, color, width=2):
    d.line([p, q], fill=color, width=width)


def draw_stairs(d, m, floor, sfloor, px):
    for st in m["stairs"]:
        if st["floor_id"] != floor["id"]:
            continue
        q = [px(p) for p in st["quad"]]
        n = max(1, st["tread_count"])
        if st["shape"] == fmt.STAIR_CURVED_ARC:
            cx, cy = px((st["arc_cx"], st["arc_cy"]))
            s = float(sfloor["calibration"]["px_per_world_unit"])
            ri, ro = st["arc_inner_r"] * s, st["arc_outer_r"] * s
            a0, a1 = st["arc_angle_start"], st["arc_angle_end"]
            for r in (ri, ro):
                pts = [(cx + r * np.cos(a0 + (a1 - a0) * i / 36),
                        cy + r * np.sin(a0 + (a1 - a0) * i / 36)) for i in range(37)]
                d.line(pts, fill=YELLOW, width=2)
            for k in range(1, n):
                a = a0 + (a1 - a0) * k / n
                d.line([(cx + ri * np.cos(a), cy + ri * np.sin(a)),
                        (cx + ro * np.cos(a), cy + ro * np.sin(a))], fill=YELLOW, width=1)
        else:
            d.line(q + [q[0]], fill=YELLOW, width=2)
            for k in range(1, n):
                t = k / n
                a = (q[0][0] + (q[3][0] - q[0][0]) * t,
                     q[0][1] + (q[3][1] - q[0][1]) * t)
                b = (q[1][0] + (q[2][0] - q[1][0]) * t,
                     q[1][1] + (q[2][1] - q[1][1]) * t)
                d.line([a, b], fill=YELLOW, width=1)


def draw_portals(d, m, floor, sfloor, px):
    for p in m["portals"]:
        if p["floor_id"] != floor["id"]:
            continue
        x, y = px((p["x"], p["y"]))
        s = float(sfloor["calibration"]["px_per_world_unit"])
        r = max(10.0, p["radius"] * s)
        d.ellipse([x - r, y - r, x + r, y + r], outline=GREEN, width=2)
        if p["portal_kind"] == fmt.PORTAL_LADDER:
            for k in range(-1, 2):
                d.line([(x - 0.55 * r, y + k * 0.35 * r),
                        (x + 0.55 * r, y + k * 0.35 * r)], fill=GREEN, width=1)
            d.line([(x - 0.55 * r, y - 0.7 * r), (x - 0.55 * r, y + 0.7 * r)], fill=GREEN, width=1)
            d.line([(x + 0.55 * r, y - 0.7 * r), (x + 0.55 * r, y + 0.7 * r)], fill=GREEN, width=1)
        else:
            d.rectangle([x - 0.55 * r, y - 0.7 * r, x + 0.55 * r, y + 0.7 * r],
                        outline=GREEN, width=2)


def main() -> int:
    os.makedirs(OUTDIR, exist_ok=True)
    try:
        m = fmt.load(IRMAP)
    except (OSError, fmt.IrmapError) as exc:
        print(f"verify_overlay: error: {exc}", file=sys.stderr)
        return 1
    src = load_source()
    floors = {f["short_name"]: f for f in src["floors"]}
    results = []
    for floor in m["floors"]:
        name = floor["short_name"]
        if name not in floors:
            print(f"verify_overlay: error: no source calibration for {name}", file=sys.stderr)
            return 1
        sfloor = floors[name]
        px = project_floor(sfloor)
        ref_path = os.path.join(ROOT, sfloor["reference"])
        ref = Image.open(ref_path).convert("RGB")
        size = ref.size
        W = rasterize_nav(m, floor, sfloor, size)
        S = reference_silhouette(name)
        inter = int((W & S).sum())
        union = int((W | S).sum())
        iou = inter / union if union else 0.0
        prec = inter / W.sum() if W.sum() else 0.0
        rec = inter / S.sum() if S.sum() else 0.0
        results.append((name, iou, prec, rec, W.sum(), S.sum()))
        # overlay
        ov = Image.new("RGBA", size, (0, 0, 0, 0))
        d = ImageDraw.Draw(ov)
        # walkable fill
        fill = Image.new("RGBA", size, (0, 0, 0, 0))
        fd = ImageDraw.Draw(fill)
        for tri in m["nav_tris"]:
            if tri["floor_id"] != floor["id"]:
                continue
            pts = [px(m["nav_verts"][v]) for v in tri["v"]]
            fd.polygon(pts, fill=FILL)
        ov = Image.alpha_composite(ov, fill)
        d = ImageDraw.Draw(ov)
        # walls
        for w in m["walls"]:
            if w["floor_id"] != floor["id"]:
                continue
            a = px((w["x0"], w["y0"]))
            b = px((w["x1"], w["y1"]))
            d.line([a, b], fill=CYAN, width=3 if w["wall_kind"] == fmt.WALL_OUTLINE else 2)
        # openings
        # (there is no explicit opening record; door edges are drawn below)
        # shutters
        for sh in m["shutters"]:
            if sh["floor_id"] != floor["id"]:
                continue
            a = px((sh["x0"], sh["y0"]))
            b = px((sh["x1"], sh["y1"]))
            s = float(sfloor["calibration"]["px_per_world_unit"])
            th = max(4.0, sh["thickness"] * s * 0.5)
            nx, ny = -(b[1] - a[1]), b[0] - a[0]
            ln = (nx * nx + ny * ny) ** 0.5 or 1.0
            nx, ny = nx / ln * th, ny / ln * th
            d.polygon([(a[0] + nx, a[1] + ny), (b[0] + nx, b[1] + ny),
                       (b[0] - nx, b[1] - ny), (a[0] - nx, a[1] - ny)],
                      fill=(28, 18, 22, 230), outline=RED)
            steps = max(2, int((((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2) ** 0.5) / 6))
            for k in range(steps):
                t0 = k / steps
                t1 = min(1.0, (k + 0.55) / steps)
                p0 = (a[0] + (b[0] - a[0]) * t0 + nx, a[1] + (b[1] - a[1]) * t0 + ny)
                p1 = (a[0] + (b[0] - a[0]) * t1 - nx, a[1] + (b[1] - a[1]) * t1 - ny)
                d.line([p0, p1], fill=RED, width=2)
        # doors
        for door in m["doors"]:
            if door["floor_id"] != floor["id"]:
                continue
            a = px((door["x0"], door["y0"]))
            b = px((door["x1"], door["y1"]))
            color = {fmt.DOOR_WHITE: (255, 255, 255, 255),
                     fmt.DOOR_RED: RED, fmt.DOOR_BLUE: (77, 166, 255, 255)}[door["color"]]
            d.line([a, b], fill=MAGENTA, width=6)
            d.line([a, b], fill=color, width=2)
        # stairs
        draw_stairs(d, m, floor, sfloor, px)
        # portals
        draw_portals(d, m, floor, sfloor, px)
        # labels
        for lab in m["labels"]:
            if lab["floor_id"] != floor["id"]:
                continue
            text = m["get_string"](lab["text_offset"], "label")
            size_px = {fmt.LABEL_SMALL: 14, fmt.LABEL_NORMAL: 17, fmt.LABEL_MAJOR: 21}[lab["size_class"]]
            try:
                font = ImageFont.truetype(FONT, size_px)
            except OSError:
                font = ImageFont.load_default()
            x, y = px((lab["x"], lab["y"]))
            d.multiline_text((x, y), text, font=font, fill=WHITE, anchor="mm",
                             align="center", stroke_width=2, stroke_fill=(0, 0, 0, 255))
        out = Image.alpha_composite(ref.convert("RGBA"), ov).convert("RGB")
        out.save(os.path.join(OUTDIR, f"overlay_{name}.png"))
        # diff for review
        diff = np.zeros((size[1], size[0], 3), np.uint8)
        diff[S] = (35, 35, 35)
        diff[W] = (0, 110, 0)
        diff[W & S] = (0, 200, 0)
        diff[W & ~S] = (255, 0, 0)
        diff[S & ~W] = (0, 0, 255)
        Image.fromarray(diff).save(os.path.join(OUTDIR, f"iou_{name}.png"))
    print("verify_overlay: silhouette alignment gate")
    ok = True
    for name, iou, prec, rec, wsum, ssum in results:
        status = "PASS" if iou >= IOU_MIN else "FAIL"
        if iou < IOU_MIN:
            ok = False
        print(f"  {name:>2s}: IoU {iou:.4f}  precision {prec:.4f}  recall {rec:.4f}  "
              f"({status}, walkable {wsum} px, silhouette {ssum} px)")
    print(f"  required IoU >= {IOU_MIN:.2f} on every floor")
    if ok:
        print("verify_overlay: PASS")
    else:
        print("verify_overlay: FAIL", file=sys.stderr)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
