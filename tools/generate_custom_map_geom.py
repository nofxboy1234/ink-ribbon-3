#!/usr/bin/env python3
"""Generate src/custom_map_geom.h: pure-vector Sokol geometry for the custom
Care Center map (1F / 2F / 3F), derived offline from the 76 official RE9
section line/fill atlases and the hand-measured stair table.

The generator never ships textures: it emits static C arrays of world-space
triangles with per-vertex fade alpha for every section:
  - room fill triangles traced from each section's exact official fill mask
    (including curved stairwell boundaries and alpha fade-offs);
  - inner/outer double wall triangles traced from each section's exact line
    mask (inner dark / outer bright line layers kept separate, with exact
    corner joins, T-junctions, curved walls and stair-transition fades);
  - smooth stair tread geometry (curved fans are extracted as true curved
    bars from the fill atlas; straight flights are subdivided with fade).

Run from the repo root:
  python3 tools/generate_custom_map_geom.py
"""

from __future__ import annotations

import bisect
import ctypes
import ctypes.util
import math
import os
import re
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import compile_re9_map as cm  # noqa: E402  (shared polygon helpers)

SECTIONS_HEADER = os.path.join(ROOT, "src", "re9_map_sections.h")
THEME_HEADER = os.path.join(ROOT, "src", "theme.h")
STAIRS_HEADER = os.path.join(ROOT, "src", "custom_stairs.h")
OUTPUT_HEADER = os.path.join(ROOT, "src", "custom_map_geom.h")

ATLAS_PATHS = {
    0: ("assets/re9/raw_textures/ui2500_m030_001_0_0_iam.png",
        "assets/re9/raw_textures/ui2500_m030_001_0_1_iam.png"),
    1: ("assets/re9/raw_textures/ui2500_m030_001_1_0_iam.png",
        "assets/re9/raw_textures/ui2500_m030_001_1_1_iam.png"),
    2: ("assets/re9/raw_textures/ui2500_m030_002_0_iam.png",
        "assets/re9/raw_textures/ui2500_m030_002_1_iam.png"),
    3: ("assets/re9/raw_textures/ui2500_m030_003_0_iam.png",
        "assets/re9/raw_textures/ui2500_m030_003_1_iam.png"),
}

WORLD_W_PX = 3136
WORLD_H_PX = 2070
PIXELS_PER_WORLD = 2.0

# Base line-art RGB classes measured from the official line atlases.
LINE_INNER_RGB = np.array([109.0, 119.0, 115.0])
LINE_OUTER_RGB = np.array([158.0, 171.0, 166.0])
LINE_BG_RGB = 61.0
TINT_RGB = np.array([143.0, 143.0, 138.0])  # IR_COLOR_RE9_ROOM_ENTERED_TINT

FADE_TOL = 0.04
FADE_MAX_DEPTH = 6
SIMPLIFY_EPS = 0.14


class _GluTessellator:
    """Thin ctypes wrapper around libGLU's robust polygon-with-holes
    tessellator (offline generator only; the shipped app never links it)."""

    def __init__(self):
        libname = ctypes.util.find_library("GLU") or "libGLU.so.1"
        self.lib = ctypes.CDLL(libname)
        lib = self.lib
        lib.gluNewTess.restype = ctypes.c_void_p
        lib.gluDeleteTess.argtypes = [ctypes.c_void_p]
        lib.gluTessBeginPolygon.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        lib.gluTessBeginContour.argtypes = [ctypes.c_void_p]
        lib.gluTessEndContour.argtypes = [ctypes.c_void_p]
        lib.gluTessEndPolygon.argtypes = [ctypes.c_void_p]
        lib.gluTessVertex.argtypes = [
            ctypes.c_void_p, ctypes.POINTER(ctypes.c_double),
            ctypes.c_void_p]
        lib.gluTessProperty.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_double]
        lib.gluTessCallback.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p]
        self.tess = lib.gluNewTess()
        if not self.tess:
            raise RuntimeError("gluNewTess failed")
        self.tris = []
        self.cur = []
        self.mode = 4
        self.alive = []
        self.cb_begin = ctypes.CFUNCTYPE(None, ctypes.c_int)(self._begin)
        self.cb_vertex = ctypes.CFUNCTYPE(None, ctypes.c_void_p)(self._vertex)
        self.cb_end = ctypes.CFUNCTYPE(None)(self._end)
        self.cb_combine = ctypes.CFUNCTYPE(
            None, ctypes.POINTER(ctypes.c_double),
            ctypes.POINTER(ctypes.c_void_p),
            ctypes.POINTER(ctypes.c_float),
            ctypes.POINTER(ctypes.c_void_p))(self._combine)
        lib.gluTessCallback(self.tess, 100100, ctypes.cast(
            self.cb_begin, ctypes.c_void_p))
        lib.gluTessCallback(self.tess, 100101, ctypes.cast(
            self.cb_vertex, ctypes.c_void_p))
        lib.gluTessCallback(self.tess, 100102, ctypes.cast(
            self.cb_end, ctypes.c_void_p))
        lib.gluTessCallback(self.tess, 100105, ctypes.cast(
            self.cb_combine, ctypes.c_void_p))
        lib.gluTessProperty(self.tess, 100140, 100130.0)  # ODD winding

    def __del__(self):
        try:
            if getattr(self, "tess", None):
                self.lib.gluDeleteTess(self.tess)
                self.tess = None
        except Exception:
            pass

    def _begin(self, mode):
        self.mode = mode
        self.cur = []

    def _vertex(self, data):
        if not data:
            return
        p = ctypes.cast(data, ctypes.POINTER(ctypes.c_double))
        self.cur.append((p[0], p[1]))

    def _end(self):
        cur = self.cur
        mode = self.mode
        if mode == 4:  # GL_TRIANGLES
            for i in range(0, len(cur) - 2, 3):
                self.tris.append((cur[i], cur[i + 1], cur[i + 2]))
        elif mode == 5:  # GL_TRIANGLE_STRIP
            for i in range(len(cur) - 2):
                if i % 2 == 0:
                    self.tris.append((cur[i], cur[i + 1], cur[i + 2]))
                else:
                    self.tris.append((cur[i + 1], cur[i], cur[i + 2]))
        elif mode == 6:  # GL_TRIANGLE_FAN
            for i in range(1, len(cur) - 1):
                self.tris.append((cur[0], cur[i], cur[i + 1]))

    def _combine(self, coords, data, weight, out_data):
        arr = (ctypes.c_double * 3)(coords[0], coords[1], coords[2])
        self.alive.append(arr)
        out_data[0] = ctypes.cast(arr, ctypes.c_void_p)

    def tessellate(self, contours):
        self.tris = []
        self.alive = []
        self.cur = []
        lib = self.lib
        lib.gluTessBeginPolygon(self.tess, None)
        for loop in contours:
            if len(loop) < 3:
                continue
            lib.gluTessBeginContour(self.tess)
            for x, y in loop:
                arr = (ctypes.c_double * 3)(x, y, 0.0)
                self.alive.append(arr)
                lib.gluTessVertex(
                    self.tess, arr, ctypes.cast(arr, ctypes.c_void_p))
            lib.gluTessEndContour(self.tess)
        lib.gluTessEndPolygon(self.tess)
        out = self.tris
        self.tris = []
        self.cur = []
        self.alive = []
        return out


_GLU = None


def tessellate_loops(loops):
    global _GLU
    if _GLU is None:
        _GLU = _GluTessellator()
    return _GLU.tessellate(loops)


# ---------------------------------------------------------------------------
# Header / table parsing
# ---------------------------------------------------------------------------

def load_sections():
    text = open(SECTIONS_HEADER, "r", encoding="utf-8").read()
    secs = []
    pat = re.compile(
        r"/\* \[\s*(\d+)\] (\S+) \(([^ ]+) / ([^)]+)\) \*/\s*\{(.*?)\n  \},",
        re.S)
    for m in pat.finditer(text):
        idx = int(m.group(1))
        sid = m.group(2)
        fl = m.group(3)
        panel = m.group(4)
        body = m.group(5)
        pieces = []
        for ln in body.splitlines():
            if ln.strip().startswith("{ {"):
                ps = []
                pp = re.compile(
                    r"\{ (\d+)u, (\d+)u, ([-\d.]+)f, ([-\d.]+)f, "
                    r"([-\d.]+)f, ([-\d.]+)f, ([-\d.]+)f, ([-\d.]+)f, "
                    r"([-\d.]+)f, ([-\d.]+)f \}")
                for pm in pp.finditer(ln):
                    ps.append(dict(
                        atlas=int(pm.group(1)),
                        flags=int(pm.group(2)),
                        wx0=float(pm.group(3)), wy0=float(pm.group(4)),
                        wx1=float(pm.group(5)), wy1=float(pm.group(6)),
                        u0=float(pm.group(7)), v0=float(pm.group(8)),
                        u1=float(pm.group(9)), v1=float(pm.group(10))))
                pieces.append(ps)
        assert len(pieces) == 2, f"section {idx} piece parse failed"
        secs.append(dict(idx=idx, sid=sid, fl=fl, panel=panel,
                         line=pieces[0], fill=pieces[1]))
    assert len(secs) == 76, f"expected 76 sections, got {len(secs)}"
    return secs


def floor_id_of(fl):
    return {"1F": 0, "2F": 1, "3F": 2}[fl]


def load_stair_palette():
    text = open(THEME_HEADER, "r", encoding="utf-8").read()
    palette = []
    for m in re.finditer(
            r"#define\s+(IR_COLOR_CUSTOM_STAIR_\w+)\s+(0x[0-9A-Fa-f]+)u",
            text):
        name = m.group(1)
        val = int(m.group(2), 16)
        r = val & 0xFF
        g = (val >> 8) & 0xFF
        b = (val >> 16) & 0xFF
        a = (val >> 24) & 0xFF
        palette.append(dict(name=name, r=r, g=g, b=b, a=a, val=val))
    by_name = {p["name"]: i for i, p in enumerate(palette)}
    return palette, by_name


def parse_stairs():
    text = open(STAIRS_HEADER, "r", encoding="utf-8").read()
    entries = []
    for m in re.finditer(r"\{([^{}]*\.floor_id[^{}]*)\}", text, re.S):
        body = m.group(1)
        fields = {}
        for fm in re.finditer(r"\.(\w+)\s*=\s*([^,\n]+)", body):
            fields[fm.group(1)] = fm.group(2).strip()
        if not fields:
            continue
        entries.append(fields)
    return entries


def _num(tok):
    tok = tok.strip()
    if tok.endswith("f"):
        tok = tok[:-1]
    return float(tok)


def _uint(tok):
    tok = tok.strip()
    if tok.endswith("u"):
        tok = tok[:-1]
    return int(tok)


# ---------------------------------------------------------------------------
# Official section atlas extraction (exact piece UV/world mapping)
# ---------------------------------------------------------------------------

class AtlasCache:
    def __init__(self):
        self.tex = {}

    def get(self, atlas_id, kind):
        key = (atlas_id, kind)
        if key not in self.tex:
            path = os.path.join(ROOT, ATLAS_PATHS[atlas_id][0 if kind == "line" else 1])
            self.tex[key] = np.array(Image.open(path).convert("RGBA"))
        return self.tex[key]


def piece_pixels(cache, p, kind):
    atlas = cache.get(p["atlas"], kind)
    H, W = atlas.shape[:2]
    u0 = int(round(p["u0"] * W))
    u1 = int(round(p["u1"] * W))
    v0 = int(round(p["v0"] * H))
    v1 = int(round(p["v1"] * H))
    crop = atlas[v0:v1, u0:u1]
    if p["flags"] == 1:
        crop = np.rot90(crop, k=3)
    dx0 = int(round(p["wx0"] * PIXELS_PER_WORLD))
    dx1 = int(round(p["wx1"] * PIXELS_PER_WORLD))
    dy0 = int(round(p["wy0"] * PIXELS_PER_WORLD))
    dy1 = int(round(p["wy1"] * PIXELS_PER_WORLD))
    tw = max(1, dx1 - dx0)
    th = max(1, dy1 - dy0)
    if crop.shape[1] != tw or crop.shape[0] != th:
        crop = np.array(Image.fromarray(crop).resize((tw, th), Image.BILINEAR))
    return crop


def render_crop(cache, sec, kind):
    """Render a section's official atlas pieces into a world-aligned RGBA crop.
    Returns (rgba, origin_col_px, origin_row_px) where canvas pixel (col,row)
    center maps to world ((origin_col+col+0.5)/2, (origin_row+row+0.5)/2)."""
    x0 = min(int(round(p["wx0"] * PIXELS_PER_WORLD)) for p in sec[kind])
    y0 = min(int(round(p["wy0"] * PIXELS_PER_WORLD)) for p in sec[kind])
    x1 = max(int(round(p["wx1"] * PIXELS_PER_WORLD)) for p in sec[kind])
    y1 = max(int(round(p["wy1"] * PIXELS_PER_WORLD)) for p in sec[kind])
    x0 = max(0, x0)
    y0 = max(0, y0)
    x1 = min(WORLD_W_PX, x1)
    y1 = min(WORLD_H_PX, y1)
    h, w = y1 - y0, x1 - x0
    canvas = np.zeros((h, w, 4), dtype=np.uint8)
    for p in sec[kind]:
        crop = piece_pixels(cache, p, kind)
        px0 = int(round(p["wx0"] * PIXELS_PER_WORLD))
        py0 = int(round(p["wy0"] * PIXELS_PER_WORLD))
        sx0 = max(0, x0 - px0)
        sy0 = max(0, y0 - py0)
        sx1 = crop.shape[1] - max(0, (px0 + crop.shape[1]) - x1)
        sy1 = crop.shape[0] - max(0, (py0 + crop.shape[0]) - y1)
        if sx1 <= sx0 or sy1 <= sy0:
            continue
        crop = crop[sy0:sy1, sx0:sx1]
        dx0 = px0 + sx0 - x0
        dy0 = py0 + sy0 - y0
        dst = canvas[dy0:dy0 + crop.shape[0], dx0:dx0 + crop.shape[1]]
        sa = crop[:, :, 3:4].astype(np.float32) / 255.0
        da = dst[:, :, 3:4].astype(np.float32) / 255.0
        oa = sa + da * (1.0 - sa)
        rgb = (crop[:, :, :3].astype(np.float32) * sa +
               dst[:, :, :3].astype(np.float32) * da * (1.0 - sa))
        rgb = np.where(oa > 1e-6, rgb / np.maximum(oa, 1e-6), 0.0)
        dst[:, :, :3] = np.clip(rgb + 0.5, 0, 255).astype(np.uint8)
        dst[:, :, 3] = np.clip(oa[:, :, 0] * 255.0 + 0.5, 0, 255).astype(np.uint8)
    return canvas, x0, y0


# ---------------------------------------------------------------------------
# Fade-off detection from fill alpha + 1D profile extraction
# ---------------------------------------------------------------------------

def _find_partial_run(line, c):
    n = len(line)
    if c < 0 or c >= n:
        return None
    if not (2 < line[c] < 250):
        best = None
        for d in range(1, 8):
            for q in (c - d, c + d):
                if 0 <= q < n and 2 < line[q] < 250:
                    best = q
                    break
            if best is not None:
                c = best
                break
        if best is None:
            return None
    lo = c
    while lo > 0 and 2 < line[lo - 1] < 250:
        lo -= 1
    hi = c
    while hi < n - 1 and 2 < line[hi + 1] < 250:
        hi += 1
    return lo, hi


def detect_fades(A, ox, oy):
    """Find linear alpha fade-off bands in a fill alpha crop.
    Returns list of dicts with world-space axis/v extents and sampled profile."""
    H, W = A.shape
    if A.max() < 10:
        return []
    Af = A.astype(np.float32)
    solid = (Af >= 245).astype(np.uint8)
    zero = (Af <= 8).astype(np.uint8)
    k = np.ones((5, 5), np.uint8)
    import cv2
    e0 = cv2.dilate(zero, k).astype(bool)
    e1 = cv2.dilate(solid, k).astype(bool)
    partial = (Af > 8) & (Af < 245)
    deep = (partial & ~e0 & ~e1).astype(np.uint8)
    if deep.sum() < 60:
        return []
    n, lab, stats, _cent = cv2.connectedComponentsWithStats(
        cv2.dilate(deep, np.ones((5, 5), np.uint8)), 8)
    fades = []
    for i in range(1, n):
        _x, _y, _w, _h, area = stats[i]
        if area < 50:
            continue
        m = (lab == i) & (deep > 0)
        ys, xs = np.where(m)
        if len(xs) < 25:
            continue
        wx = (ox + xs + 0.5) / 2.0
        wy = (oy + ys + 0.5) / 2.0
        vals = A[ys, xs] / 255.0
        Amat = np.stack([wx, wy, np.ones_like(wx)], axis=1)
        coef, _, _, _ = np.linalg.lstsq(Amat, vals, rcond=None)
        axis = "x" if abs(coef[0]) >= abs(coef[1]) else "y"
        found = None
        if axis == "x":
            base_r = int(round(np.median(ys)))
            for dr in (0, -1, 1, -2, 2, -3, 3):
                r = base_r + dr
                if not (0 <= r < H):
                    continue
                line = Af[r, :]
                c = int(round(np.median(xs)))
                run = _find_partial_run(line, c)
                if run is None:
                    continue
                lo, hi = run
                bL, bR = lo - 1, hi + 1
                if bL < 0 or bR >= W:
                    continue
                if not ((line[bL] <= 2 and line[bR] >= 250) or
                        (line[bL] >= 250 and line[bR] <= 2)):
                    continue
                prof_u = []
                prof_a = []
                for p in range(bL, bR + 1):
                    prof_u.append((ox + p + 0.5) / 2.0)
                    if line[p] <= 2:
                        prof_a.append(0.0)
                    elif line[p] >= 250:
                        prof_a.append(1.0)
                    else:
                        prof_a.append(float(line[p]) / 255.0)
                mid_px = min(range(lo, hi + 1),
                             key=lambda p: abs(line[p] - 127.5))
                runv = _find_partial_run(Af[:, mid_px], base_r)
                if runv is None:
                    continue
                vlo, vhi = runv
                found = dict(
                    axis="x",
                    v_lo=(oy + vlo) / 2.0,
                    v_hi=(oy + vhi + 1) / 2.0,
                    prof=prof_u, alpha=prof_a)
                break
        else:
            base_c = int(round(np.median(xs)))
            for dc in (0, -1, 1, -2, 2, -3, 3):
                c = base_c + dc
                if not (0 <= c < W):
                    continue
                line = Af[:, c]
                c0 = int(round(np.median(ys)))
                run = _find_partial_run(line, c0)
                if run is None:
                    continue
                lo, hi = run
                bT, bB = lo - 1, hi + 1
                if bT < 0 or bB >= H:
                    continue
                if not ((line[bT] <= 2 and line[bB] >= 250) or
                        (line[bT] >= 250 and line[bB] <= 2)):
                    continue
                prof_u = []
                prof_a = []
                for p in range(bT, bB + 1):
                    prof_u.append((oy + p + 0.5) / 2.0)
                    if line[p] <= 2:
                        prof_a.append(0.0)
                    elif line[p] >= 250:
                        prof_a.append(1.0)
                    else:
                        prof_a.append(float(line[p]) / 255.0)
                mid_px = min(range(lo, hi + 1),
                             key=lambda p: abs(line[p] - 127.5))
                runv = _find_partial_run(Af[mid_px, :], base_c)
                if runv is None:
                    continue
                vlo, vhi = runv
                found = dict(
                    axis="y",
                    v_lo=(ox + vlo) / 2.0,
                    v_hi=(ox + vhi + 1) / 2.0,
                    prof=prof_u, alpha=prof_a)
                break
        if found is not None:
            fades.append(found)
    return fades


def eval_fade(fades, x, y):
    F = 1.0
    for fd in fades:
        if fd["axis"] == "x":
            u, v = x, y
        else:
            u, v = y, x
        if v < fd["v_lo"] - 0.6 or v > fd["v_hi"] + 0.6:
            continue
        pu = fd["prof"]
        pa = fd["alpha"]
        if u < pu[0] - 0.8 or u > pu[-1] + 0.8:
            continue
        if u <= pu[0]:
            val = pa[0]
        elif u >= pu[-1]:
            val = pa[-1]
        else:
            idx = bisect.bisect_right(pu, u) - 1
            if idx >= len(pu) - 1:
                val = pa[-1]
            else:
                t = (u - pu[idx]) / (pu[idx + 1] - pu[idx])
                val = pa[idx] + (pa[idx + 1] - pa[idx]) * t
        F *= val
    return max(0.0, min(1.0, F))


def simplify_profile(prof, alpha, tol=0.012):
    """Simplify a sampled 1D fade profile with value-error tolerance."""
    n = len(prof)
    if n <= 2:
        return list(prof)
    keep = [False] * n
    keep[0] = True
    keep[-1] = True
    stack = [(0, n - 1)]
    while stack:
        i0, i1 = stack.pop()
        if i1 <= i0 + 1:
            continue
        u0, u1 = prof[i0], prof[i1]
        a0, a1 = alpha[i0], alpha[i1]
        best_err = -1.0
        best_idx = -1
        for i in range(i0 + 1, i1):
            t = (prof[i] - u0) / (u1 - u0) if u1 > u0 else 0.0
            pred = a0 + (a1 - a0) * t
            err = abs(alpha[i] - pred)
            if err > best_err:
                best_err = err
                best_idx = i
        if best_err > tol:
            keep[best_idx] = True
            stack.append((i0, best_idx))
            stack.append((best_idx, i1))
    return [prof[i] for i in range(n) if keep[i]]


# ---------------------------------------------------------------------------
# Coverage field normalization (fade-aware, antialias-preserving)
# ---------------------------------------------------------------------------

def build_world_fields(im, ox, oy, fades):
    H, W = im.shape[:2]
    ys, xs = np.mgrid[0:H, 0:W]
    wx = (ox + xs + 0.5) / 2.0
    wy = (oy + ys + 0.5) / 2.0
    band = np.zeros((H, W), dtype=bool)
    F = np.ones((H, W), dtype=np.float64)
    for fd in fades:
        if fd["axis"] == "x":
            u, v = wx, wy
        else:
            u, v = wy, wx
        pu = fd["prof"]
        pa = fd["alpha"]
        inb = ((v >= fd["v_lo"] - 1e-6) & (v <= fd["v_hi"] + 1e-6) &
               (u >= pu[0] - 1e-6) & (u <= pu[-1] + 1e-6))
        if not inb.any():
            continue
        band |= inb
        F[inb] *= np.interp(u[inb], pu, pa)
    return band, F


def coverage_fill(im, ox, oy, fades):
    band, F = build_world_fields(im, ox, oy, fades)
    A = im[:, :, 3].astype(np.float64)
    denom = np.maximum(F * 255.0, 1.0)
    C = np.where(F > 1e-4, A / denom, 0.0)
    return np.clip(C, 0.0, 1.0)


def coverage_lines(im, ox, oy, fades):
    band, F = build_world_fields(im, ox, oy, fades)
    A = im[:, :, 3].astype(np.float64)
    L = np.maximum(A - 1.0, 0.0)
    denom = np.maximum(F * 255.0, 1.0)
    C = np.where(F > 1e-4, L / denom, 0.0)
    C = np.clip(C, 0.0, 1.0)
    # Classify inner (darker) vs outer (brighter) line art. In alpha fade
    # bands the atlas dims RGB toward the 61 grey background with an
    # empirically measured curve g(F) = 1-(1-F)^6.4; compensate before
    # comparing to the two base line classes.
    rgb = im[:, :, :3].astype(np.float64)
    Fuse = np.maximum(F, 1e-4)
    g = 1.0 - np.power(np.clip(1.0 - Fuse, 0.0, 1.0), 6.4)
    bg = LINE_BG_RGB
    scale = np.where(F > 1e-4, g, 1.0)
    in_rgb = bg + (LINE_INNER_RGB - bg) * scale[:, :, None]
    out_rgb = bg + (LINE_OUTER_RGB - bg) * scale[:, :, None]
    din = ((rgb - in_rgb) ** 2).sum(axis=2)
    dout = ((rgb - out_rgb) ** 2).sum(axis=2)
    is_outer = dout <= din
    return np.where(is_outer, C, 0.0), np.where(is_outer, 0.0, C)


# ---------------------------------------------------------------------------
# Subpixel marching-squares contour extraction
# ---------------------------------------------------------------------------

def marching_squares_loops(C, ox, oy, level=0.5, min_area=0.03):
    H, W = C.shape
    P = np.zeros((H + 2, W + 2), dtype=np.float64)
    P[1:H + 1, 1:W + 1] = C
    coords = {}
    adj = {}

    def add_seg(k1, k2):
        adj.setdefault(k1, []).append(k2)
        adj.setdefault(k2, []).append(k1)

    def h_coord(yp, xp):
        k = (0, yp, xp)
        if k in coords:
            return coords[k]
        v0 = P[yp, xp]
        v1 = P[yp, xp + 1]
        t = (level - v0) / (v1 - v0) if v1 != v0 else 0.5
        gx = (xp - 1) + t
        gy = yp - 1
        coords[k] = (gx, gy)
        return coords[k]

    def v_coord(yp, xp):
        k = (1, yp, xp)
        if k in coords:
            return coords[k]
        v0 = P[yp, xp]
        v1 = P[yp + 1, xp]
        t = (level - v0) / (v1 - v0) if v1 != v0 else 0.5
        gx = xp - 1
        gy = (yp - 1) + t
        coords[k] = (gx, gy)
        return coords[k]

    for yp in range(0, H + 1):
        row0 = P[yp]
        row1 = P[yp + 1]
        for xp in range(0, W + 1):
            v00 = row0[xp]
            v10 = row0[xp + 1]
            v11 = row1[xp + 1]
            v01 = row1[xp]
            bits = ((1 if v00 >= level else 0) |
                    (2 if v10 >= level else 0) |
                    (4 if v11 >= level else 0) |
                    (8 if v01 >= level else 0))
            if bits == 0 or bits == 15:
                continue
            edges = []
            if (bits & 1) != ((bits >> 1) & 1):
                edges.append(("t", (0, yp, xp)))
            if ((bits >> 1) & 1) != ((bits >> 2) & 1):
                edges.append(("r", (1, yp, xp + 1)))
            if ((bits >> 2) & 1) != ((bits >> 3) & 1):
                edges.append(("b", (0, yp + 1, xp)))
            if ((bits >> 3) & 1) != (bits & 1):
                edges.append(("l", (1, yp, xp)))
            for typ, k in edges:
                if k[0] == 0:
                    h_coord(k[1], k[2])
                else:
                    v_coord(k[1], k[2])
            if len(edges) == 2:
                add_seg(edges[0][1], edges[1][1])
            elif len(edges) == 4:
                d = {typ: k for typ, k in edges}
                center = (v00 + v10 + v11 + v01) * 0.25
                if bits == 5:
                    if center >= level:
                        add_seg(d["t"], d["r"])
                        add_seg(d["b"], d["l"])
                    else:
                        add_seg(d["t"], d["l"])
                        add_seg(d["r"], d["b"])
                elif bits == 10:
                    if center >= level:
                        add_seg(d["t"], d["l"])
                        add_seg(d["r"], d["b"])
                    else:
                        add_seg(d["t"], d["r"])
                        add_seg(d["b"], d["l"])
                else:
                    add_seg(edges[0][1], edges[1][1])
                    add_seg(edges[2][1], edges[3][1])
    visited = set()
    loops = []
    for start in list(adj.keys()):
        if start in visited:
            continue
        loop = []
        cur = start
        prev = None
        guard = 0
        while guard < len(adj) * 3 + 16:
            guard += 1
            visited.add(cur)
            loop.append(cur)
            nbrs = adj.get(cur, [])
            if not nbrs:
                break
            nxt = None
            if prev is None:
                nxt = nbrs[0]
            else:
                for nb in nbrs:
                    if nb != prev:
                        nxt = nb
                        break
                if nxt is None:
                    nxt = nbrs[0]
            prev, cur = cur, nxt
            if cur == start:
                break
            if cur in visited and cur != start:
                break
        if len(loop) >= 3:
            pts = []
            for k in loop:
                gx, gy = coords[k]
                pts.append(((ox + gx + 0.5) / 2.0,
                            (oy + gy + 0.5) / 2.0))
            area2 = sum(pts[i][0] * pts[(i + 1) % len(pts)][1] -
                        pts[(i + 1) % len(pts)][0] * pts[i][1]
                        for i in range(len(pts)))
            if abs(area2) * 0.5 >= min_area:
                loops.append(pts)
    return loops


def closed_rdp(pts, eps):
    n = len(pts)
    if n < 4:
        return list(pts)
    p0 = pts[0]
    j = max(range(1, n), key=lambda k: cm.dist2(p0, pts[k]))
    c1 = cm.rdp_simplify(pts[:j + 1], eps)
    c2 = cm.rdp_simplify(pts[j:] + [pts[0]], eps)
    out = c1[:-1] + c2[:-1]
    # drop consecutive near-duplicates
    clean = []
    for p in out:
        if not clean or cm.dist2(clean[-1], p) > 1e-8:
            clean.append(p)
    if len(clean) >= 2 and cm.dist2(clean[0], clean[-1]) <= 1e-8:
        clean.pop()
    return clean


def simplify_loops(loops, eps=SIMPLIFY_EPS):
    out = []
    for lp in loops:
        s = closed_rdp(lp, eps)
        s = sharpen_loop(s)
        if len(s) >= 3:
            out.append(s)
    return out


def sharpen_loop(pts, max_short=0.85):
    """Remove the tiny diagonal bevels left at sharp corners by marching
    squares by intersecting the two adjacent straight edges; this restores
    crisp 90-degree / mitered RE9 double-wall corner joins."""
    pts = list(pts)
    for _ in range(64):
        n = len(pts)
        if n < 4:
            break
        changed = False
        for i in range(n):
            j = (i + 1) % n
            l = math.sqrt(cm.dist2(pts[i], pts[j]))
            if l > max_short:
                continue
            prev = (i - 1) % n
            nxt = (j + 1) % n
            lp = math.sqrt(cm.dist2(pts[prev], pts[i]))
            ln = math.sqrt(cm.dist2(pts[j], pts[nxt]))
            if lp < max(0.4, 2.0 * l) or ln < max(0.4, 2.0 * l):
                continue
            p = pts[prev]
            q = pts[i]
            r = pts[j]
            s = pts[nxt]
            d1x, d1y = q[0] - p[0], q[1] - p[1]
            d2x, d2y = s[0] - r[0], s[1] - r[1]
            denom = d1x * d2y - d1y * d2x
            if abs(denom) < 1e-7:
                continue
            t = ((r[0] - p[0]) * d2y - (r[1] - p[1]) * d2x) / denom
            x = (p[0] + d1x * t, p[1] + d1y * t)
            lim = max(0.9, 2.2 * l)
            if (math.sqrt(cm.dist2(x, q)) > lim or
                    math.sqrt(cm.dist2(x, r)) > lim):
                continue
            nxt_pts = []
            for k in range(n):
                if k == i:
                    nxt_pts.append(x)
                elif k == j:
                    continue
                else:
                    nxt_pts.append(pts[k])
            pts = nxt_pts
            changed = True
            break
        if not changed:
            break
    return pts


def _sample_field(C, ox, oy, wx, wy):
    gx = 2.0 * wx - ox - 0.5
    gy = 2.0 * wy - oy - 0.5
    H, W = C.shape
    x0 = int(math.floor(gx))
    y0 = int(math.floor(gy))
    fx = gx - x0
    fy = gy - y0

    def get(x, y):
        x = max(0, min(W - 1, x))
        y = max(0, min(H - 1, y))
        return C[y, x]

    return (get(x0, y0) * (1 - fx) * (1 - fy) +
            get(x0 + 1, y0) * fx * (1 - fy) +
            get(x0, y0 + 1) * (1 - fx) * fy +
            get(x0 + 1, y0 + 1) * fx * fy)


def orient_loops_to_field(C, ox, oy, loops):
    """Orient loops so each loop keeps the high-coverage region on its right
    (in Y-down world coords), matching positive outer / negative hole area."""
    out = []
    for pts in loops:
        n = len(pts)
        if n < 3:
            continue
        # choose up to 8 longest edges as probe samples
        order = sorted(range(n), key=lambda i: cm.dist2(
            pts[i], pts[(i + 1) % n]), reverse=True)[:8]
        score = 0.0
        for i in order:
            if cm.dist2(pts[i], pts[(i + 1) % n]) < 0.04:
                continue
            ax, ay = pts[i]
            bx, by = pts[(i + 1) % n]
            mx, my = (ax + bx) * 0.5, (ay + by) * 0.5
            dx, dy = bx - ax, by - ay
            dl = math.hypot(dx, dy)
            if dl < 1e-8:
                continue
            nx, ny = -dy / dl, dx / dl  # right side in Y-down
            eps = 0.22
            cr = _sample_field(C, ox, oy, mx + nx * eps, my + ny * eps)
            cl = _sample_field(C, ox, oy, mx - nx * eps, my - ny * eps)
            score += cr - cl
        if score < 0.0:
            pts = list(reversed(pts))
        out.append(pts)
    return out


def interior_point(poly):
    ys = sorted(p[1] for p in poly)
    for frac in (0.5, 0.37, 0.63, 0.23, 0.77):
        cy = ys[0] + (ys[-1] - ys[0]) * frac
        if min(abs(cy - y) for y in ys) < 1e-6:
            cy += 0.013
        xs = []
        n = len(poly)
        for i in range(n):
            x1, y1 = poly[i]
            x2, y2 = poly[(i + 1) % n]
            if (y1 > cy) != (y2 > cy):
                xs.append(x1 + (x2 - x1) * (cy - y1) / (y2 - y1))
        xs.sort()
        if len(xs) >= 2:
            best = None
            for i in range(0, len(xs) - 1, 2):
                w = xs[i + 1] - xs[i]
                if best is None or w > best[0]:
                    best = (w, (xs[i] + xs[i + 1]) * 0.5, cy)
            if best is not None and best[0] > 1e-6:
                return (best[1], best[2])
    return (sum(p[0] for p in poly) / len(poly),
            sum(p[1] for p in poly) / len(poly))


def triangulate_loops(loops):
    if not loops:
        return []
    return tessellate_loops(loops)


def _remove_collinear(poly):
    pts = []
    for p in poly:
        if not pts or cm.dist2(pts[-1], p) > 1e-12:
            pts.append(p)
    if len(pts) >= 2 and cm.dist2(pts[0], pts[-1]) <= 1e-12:
        pts.pop()
    changed = True
    while changed and len(pts) > 3:
        changed = False
        keep = []
        n = len(pts)
        for i in range(n):
            a = pts[(i - 1) % n]
            b = pts[i]
            c = pts[(i + 1) % n]
            cr = cm.cross(a, b, c)
            if abs(cr) <= 1e-7:
                # remove only when b lies between a and c
                if ((b[0] - a[0]) * (c[0] - b[0]) +
                        (b[1] - a[1]) * (c[1] - b[1])) >= -1e-9:
                    changed = True
                    continue
            keep.append(b)
        if len(keep) >= 3:
            pts = keep
    return pts


def ear_clip_polygon(poly):
    pts = _remove_collinear(poly)
    if len(pts) < 3:
        return []
    if cm.poly_area2(pts) < 0:
        pts.reverse()
    idx = list(range(len(pts)))
    tris = []
    guard = len(pts) * len(pts) + 400
    it = 0
    while len(idx) > 3 and it < guard:
        it += 1
        n = len(idx)
        best = None
        for i in range(n):
            ia = idx[(i - 1) % n]
            ib = idx[i]
            ic = idx[(i + 1) % n]
            a, b, c = pts[ia], pts[ib], pts[ic]
            cr = cm.cross(a, b, c)
            if cr <= 1e-8:
                continue
            contains = False
            for j in range(n):
                ij = idx[j]
                if ij == ia or ij == ib or ij == ic:
                    continue
                p = pts[ij]
                if (cm.dist2(p, a) <= 1e-12 or cm.dist2(p, b) <= 1e-12 or
                        cm.dist2(p, c) <= 1e-12):
                    continue
                d1 = cm.cross(a, b, p)
                d2 = cm.cross(b, c, p)
                d3 = cm.cross(c, a, p)
                if d1 > 1e-7 and d2 > 1e-7 and d3 > 1e-7:
                    contains = True
                    break
            if contains:
                continue
            # The new diagonal a-c must stay inside the polygon; guard
            # against crossing zero-width hole bridge slits.
            for j in range(n):
                ij = idx[j]
                ik = idx[(j + 1) % n]
                if (ij == ia or ij == ib or ij == ic or
                        ik == ia or ik == ib or ik == ic):
                    continue
                if cm.segs_intersect_strict(a, c, pts[ij], pts[ik]):
                    contains = True
                    break
            if contains:
                continue
            per2 = (cm.dist2(a, b) + cm.dist2(b, c) + cm.dist2(c, a) + 1e-12)
            score = cr / per2
            if best is None or score > best[0]:
                best = (score, i, a, b, c)
        if best is not None:
            _, i, a, b, c = best
            tris.append((a, b, c))
            idx.pop(i)
            continue
        # Retry after dropping any near-collinear vertex.
        removed = False
        for i in range(n):
            ia = idx[(i - 1) % n]
            ib = idx[i]
            ic = idx[(i + 1) % n]
            if abs(cm.cross(pts[ia], pts[ib], pts[ic])) <= 1e-5:
                idx.pop(i)
                removed = True
                break
        if not removed:
            # Last resort: clip the widest convex corner so we always finish.
            best_i = -1
            best_cr = 1e-12
            for i in range(n):
                ia = idx[(i - 1) % n]
                ib = idx[i]
                ic = idx[(i + 1) % n]
                cr = cm.cross(pts[ia], pts[ib], pts[ic])
                if cr > best_cr:
                    best_cr = cr
                    best_i = i
            if best_i < 0:
                break
            ia = idx[(best_i - 1) % n]
            ib = idx[best_i]
            ic = idx[(best_i + 1) % n]
            tris.append((pts[ia], pts[ib], pts[ic]))
            idx.pop(best_i)
    if len(idx) == 3:
        a, b, c = pts[idx[0]], pts[idx[1]], pts[idx[2]]
        if abs(cm.cross(a, b, c)) > 1e-8:
            tris.append((a, b, c))
    return tris


def _clip_halfplane(poly, nx, ny, c):
    if not poly:
        return []
    out = []
    n = len(poly)
    for i in range(n):
        p = poly[i]
        q = poly[(i + 1) % n]
        vp = nx * p[0] + ny * p[1] + c
        vq = nx * q[0] + ny * q[1] + c
        pin = vp >= -1e-9
        qin = vq >= -1e-9
        if pin:
            if not out or cm.dist2(out[-1], p) > 1e-12:
                out.append(p)
        if pin != qin:
            denom = vp - vq
            if abs(denom) > 1e-15:
                t = vp / denom
                ip = (p[0] + (q[0] - p[0]) * t,
                      p[1] + (q[1] - p[1]) * t)
                if not out or cm.dist2(out[-1], ip) > 1e-12:
                    out.append(ip)
    if len(out) >= 2 and cm.dist2(out[0], out[-1]) <= 1e-12:
        out.pop()
    return out if len(out) >= 3 else []


def _poly_area2_abs(poly):
    return abs(cm.poly_area2(poly))


def _split_poly_line(poly, axis, value):
    """Split a convex polygon by an axis-aligned line; returns list of pieces."""
    xs = [p[0] for p in poly]
    ys = [p[1] for p in poly]
    if axis == "x":
        if max(xs) <= value + 1e-9 or min(xs) >= value - 1e-9:
            return [poly]
        left = _clip_halfplane(poly, 1.0, 0.0, -value)
        right = _clip_halfplane(poly, -1.0, 0.0, value)
    else:
        if max(ys) <= value + 1e-9 or min(ys) >= value - 1e-9:
            return [poly]
        left = _clip_halfplane(poly, 0.0, 1.0, -value)
        right = _clip_halfplane(poly, 0.0, -1.0, value)
    out = []
    if left and _poly_area2_abs(left) > 1e-9:
        out.append(left)
    if right and _poly_area2_abs(right) > 1e-9:
        out.append(right)
    return out if out else [poly]


def _fade_cut_lines(fades):
    lines = []
    for fd in fades:
        perp_axis = "y" if fd["axis"] == "x" else "x"
        lines.append((perp_axis, fd["v_lo"]))
        lines.append((perp_axis, fd["v_hi"]))
        for u in simplify_profile(fd["prof"], fd["alpha"]):
            lines.append((fd["axis"], u))
    return lines


def emit_faded_triangles(tris, fades):
    """Partition triangles along fade profile breakpoints so per-vertex alpha
    reproduces the exact fade field without local smearing or runaway splits."""
    if not fades:
        for (a, b, c) in tris:
            yield (a, 1.0, b, 1.0, c, 1.0)
        return
    cut_lines = _fade_cut_lines(fades)
    for (a, b, c) in tris:
        pieces = [[a, b, c]]
        for axis, value in cut_lines:
            next_pieces = []
            for poly in pieces:
                if len(poly) < 3:
                    continue
                xs = [p[0] for p in poly]
                ys = [p[1] for p in poly]
                if axis == "x":
                    if max(xs) < value - 1e-9 or min(xs) > value + 1e-9:
                        next_pieces.append(poly)
                        continue
                else:
                    if max(ys) < value - 1e-9 or min(ys) > value + 1e-9:
                        next_pieces.append(poly)
                        continue
                next_pieces.extend(_split_poly_line(poly, axis, value))
            pieces = next_pieces
        for poly in pieces:
            if len(poly) < 3 or _poly_area2_abs(poly) < 1e-7:
                continue
            cx = sum(p[0] for p in poly) / len(poly)
            cy = sum(p[1] for p in poly) / len(poly)
            alphas = []
            for p in poly:
                qx = p[0] + (cx - p[0]) * 1e-3
                qy = p[1] + (cy - p[1]) * 1e-3
                alphas.append(eval_fade(fades, qx, qy))
            for i in range(1, len(poly) - 1):
                yield (poly[0], alphas[0],
                       poly[i], alphas[i],
                       poly[i + 1], alphas[i + 1])


class MeshBuilder:
    def __init__(self):
        self.verts = []
        self.vmap = {}
        self.indices = []      # 3 uint16 per triangle
        self.tris = 0

    def add_vert(self, x, y, a):
        key = (round(x, 4), round(y, 4), round(a, 4))
        idx = self.vmap.get(key)
        if idx is None:
            idx = len(self.verts)
            if idx >= 65536:
                raise RuntimeError("vertex pool exceeds uint16 range")
            self.verts.append((round(x, 4), round(y, 4), round(a, 4)))
            self.vmap[key] = idx
        return idx

    def add_tri(self, p0, a0, p1, a1, p2, a2):
        i0 = self.add_vert(p0[0], p0[1], a0)
        i1 = self.add_vert(p1[0], p1[1], a1)
        i2 = self.add_vert(p2[0], p2[1], a2)
        if i0 == i1 or i1 == i2 or i2 == i0:
            return
        self.indices.extend((i0, i1, i2))
        self.tris += 1


class StairBuilder:
    def __init__(self):
        self.verts = []
        self.vmap = {}
        self.indices = []
        self.tris = 0

    def add_vert(self, x, y, a, low_idx, high_idx, mix):
        key = (round(x, 4), round(y, 4), round(a, 4),
               low_idx, high_idx, mix)
        idx = self.vmap.get(key)
        if idx is None:
            idx = len(self.verts)
            if idx >= 65536:
                raise RuntimeError("stair vertex pool exceeds uint16 range")
            self.verts.append((round(x, 4), round(y, 4), round(a, 4),
                               low_idx, high_idx, mix))
            self.vmap[key] = idx
        return idx

    def add_tri(self, p0, a0, p1, a1, p2, a2, low_idx, high_idx, mix):
        i0 = self.add_vert(p0[0], p0[1], a0, low_idx, high_idx, mix)
        i1 = self.add_vert(p1[0], p1[1], a1, low_idx, high_idx, mix)
        i2 = self.add_vert(p2[0], p2[1], a2, low_idx, high_idx, mix)
        if i0 == i1 or i1 == i2 or i2 == i0:
            return
        self.indices.extend((i0, i1, i2))
        self.tris += 1


def append_polygon_geometry(builder, tris, fades):
    for (p0, a0, p1, a1, p2, a2) in emit_faded_triangles(tris, fades):
        builder.add_tri(p0, a0, p1, a1, p2, a2)


# ---------------------------------------------------------------------------
# Stair geometry (table + curved bars extracted from fill atlas)
# ---------------------------------------------------------------------------

def sample_fill_bilinear(fill, ox, oy, wx, wy):
    gx = 2.0 * wx - ox - 0.5
    gy = 2.0 * wy - oy - 0.5
    H, W = fill.shape[:2]
    x0 = int(math.floor(gx))
    y0 = int(math.floor(gy))
    fx = gx - x0
    fy = gy - y0

    def get(x, y):
        x = max(0, min(W - 1, x))
        y = max(0, min(H - 1, y))
        return fill[y, x].astype(np.float64)

    return (get(x0, y0) * (1 - fx) * (1 - fy) +
            get(x0 + 1, y0) * fx * (1 - fy) +
            get(x0, y0 + 1) * (1 - fx) * fy +
            get(x0 + 1, y0 + 1) * fx * fy)


def nearest_palette_color(rgb, palette):
    best = 0
    best_d = None
    for i, p in enumerate(palette):
        d = ((p["r"] - rgb[0]) ** 2 + (p["g"] - rgb[1]) ** 2 +
             (p["b"] - rgb[2]) ** 2)
        if best_d is None or d < best_d:
            best_d = d
            best = i
    return best


def add_stair_tri_with_fade(stair_builder, p0, p1, p2, fades,
                            low_idx, high_idx, mix):
    for (q0, a0, q1, a1, q2, a2) in emit_faded_triangles(
            [(p0, p1, p2)], fades):
        stair_builder.add_tri(q0, a0, q1, a1, q2, a2,
                              low_idx, high_idx, mix)


def sample_bar_color(entry, lp, fill, fox, foy, palette,
                     fallback_mix=0.0):
    cx = sum(p[0] for p in lp) / len(lp)
    cy = sum(p[1] for p in lp) / len(lp)
    raw = sample_fill_bilinear(fill, fox, foy, cx, cy)[:3]
    if float(np.max(raw)) >= 28.0:
        rgb = raw * TINT_RGB / 255.0
        idx = nearest_palette_color(rgb, palette)
        return idx, idx, 0
    # Fallback: interpolate the table's endpoint palette colors.
    by_name = {p["name"]: i for i, p in enumerate(palette)}
    lo = palette[by_name[entry["low_color"]]]
    hi = palette[by_name[entry["high_color"]]]
    t = max(0.0, min(1.0, fallback_mix))
    rgb = (lo["r"] + (hi["r"] - lo["r"]) * t,
           lo["g"] + (hi["g"] - lo["g"]) * t,
           lo["b"] + (hi["b"] - lo["b"]) * t)
    idx = nearest_palette_color(rgb, palette)
    return idx, idx, 0


def extract_straight_stair_bars(entry, fill, fox, foy):
    """Extract exact straight stair tread bars from the fill atlas inside the
    table's tight flight rectangle (centroid-of-pixel grid inside bbox)."""
    x0 = min(_num(entry["x0"]), _num(entry["x1"]))
    x1 = max(_num(entry["x0"]), _num(entry["x1"]))
    y0 = min(_num(entry["y0"]), _num(entry["y1"]))
    y1 = max(_num(entry["y0"]), _num(entry["y1"]))
    H, W = fill.shape[:2]
    gx0 = int(math.ceil(2.0 * x0 - fox - 0.5 - 1e-9))
    gx1 = int(math.floor(2.0 * x1 - fox - 0.5 + 1e-9))
    gy0 = int(math.ceil(2.0 * y0 - foy - 0.5 - 1e-9))
    gy1 = int(math.floor(2.0 * y1 - foy - 0.5 + 1e-9))
    # Expand one pixel around so local-max has context, then mask out.
    rx0 = max(0, gx0 - 1)
    ry0 = max(0, gy0 - 1)
    rx1 = min(W - 1, gx1 + 1)
    ry1 = min(H - 1, gy1 + 1)
    sub = fill[ry0:ry1 + 1, rx0:rx1 + 1].astype(np.float64)
    lum = sub[:, :, 0]
    import cv2
    local_max = cv2.dilate(
        lum.astype(np.float32), np.ones((3, 3), np.uint8)).astype(np.float64)
    bg = 20.0
    C = np.clip((lum - bg) / np.maximum(local_max - bg, 24.0), 0.0, 1.0)
    hh, ww = C.shape
    yy, xx = np.mgrid[0:hh, 0:ww]
    gcx = rx0 + xx
    gcy = ry0 + yy
    inside = ((gcx >= gx0) & (gcx <= gx1) &
              (gcy >= gy0) & (gcy <= gy1))
    C = np.where(inside, C, 0.0)
    loops = marching_squares_loops(
        C, fox + rx0, foy + ry0, level=0.5, min_area=2.0)
    loops = simplify_loops(loops, 0.14)
    loops = [lp for lp in loops if abs(cm.poly_area2(lp)) * 0.5 >= 20.0]
    if not loops:
        return []
    # Drop tiny artifacts / neighbour bleed, keeping true tread bars.
    tcnt = _uint(entry["tread_count"]) or 1
    if len(loops) > tcnt:
        loops = sorted(loops, key=lambda lp: -abs(cm.poly_area2(lp)))[:tcnt]
    return loops


def generate_curved_bar_geometry(entry, fill, fox, foy, fades,
                                 stair_builder, palette):
    """Extract the true curved stair bar bars from the fill atlas inside the
    table's annulus/sector; they form smooth curved wedges with exact gaps."""
    cx = _num(entry["arc_cx"])
    cy = _num(entry["arc_cy"])
    r_in = _num(entry["arc_r_in"])
    r_out = _num(entry["arc_r_out"])
    a_low = _num(entry["arc_angle_low"])
    a_high = _num(entry["arc_angle_high"])
    sweep = a_high - a_low
    bbox_x0 = min(_num(entry["x0"]), _num(entry["x1"]))
    bbox_x1 = max(_num(entry["x0"]), _num(entry["x1"]))
    bbox_y0 = min(_num(entry["y0"]), _num(entry["y1"]))
    bbox_y1 = max(_num(entry["y0"]), _num(entry["y1"]))
    # build a small scalar brightness grid aligned to the fill atlas pixels
    gx0 = int(math.floor(2 * (bbox_x0 - 1.5) - fox - 0.5))
    gx1 = int(math.ceil(2 * (bbox_x1 + 1.5) - fox - 0.5))
    gy0 = int(math.floor(2 * (bbox_y0 - 1.5) - foy - 0.5))
    gy1 = int(math.ceil(2 * (bbox_y1 + 1.5) - foy - 0.5))
    gx0 = max(0, gx0)
    gy0 = max(0, gy0)
    gx1 = min(fill.shape[1] - 1, gx1)
    gy1 = min(fill.shape[0] - 1, gy1)
    sub = fill[gy0:gy1 + 1, gx0:gx1 + 1].astype(np.float64)
    lum = sub[:, :, 0]
    # local max brightness to normalize antialiased bar edges
    import cv2
    local_max = cv2.dilate(lum.astype(np.float32),
                           np.ones((3, 3), np.uint8)).astype(np.float64)
    bg = 20.0
    denom = np.maximum(local_max - bg, 24.0)
    C = np.clip((lum - bg) / denom, 0.0, 1.0)
    # restrict to annulus sector (with small margin)
    H, W = C.shape
    yy, xx = np.mgrid[0:H, 0:W]
    wx = (fox + gx0 + xx + 0.5) / 2.0
    wy = (foy + gy0 + yy + 0.5) / 2.0
    dx = wx - cx
    dy = wy - cy
    rr = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)
    # unwrap relative to sweep direction
    if sweep >= 0:
        t = (ang - a_low) / sweep
    else:
        t = (ang - a_low) / sweep
    # angular wrap: bring t into [-0.5,1.5]
    t = np.where(t < -0.5, t + (2 * math.pi) / abs(sweep),
                 np.where(t > 1.5, t - (2 * math.pi) / abs(sweep), t))
    inside = ((rr >= r_in - 1.8) & (rr <= r_out + 1.8) &
              (t >= -0.03) & (t <= 1.03))
    C = np.where(inside, C, 0.0)
    loops = marching_squares_loops(
        C, fox + gx0, foy + gy0, level=0.5, min_area=0.4)
    loops = simplify_loops(loops, 0.14)
    bars = [lp for lp in loops if abs(cm.poly_area2(lp)) * 0.5 >= 5.0]
    if not bars:
        print(f"  WARN curved stair {entry.get('floor_id')} no bars found")
        return
    # each bar is a separate loop; sort by sweep progression t
    def loop_t(lp):
        cxw = sum(p[0] for p in lp) / len(lp)
        cyw = sum(p[1] for p in lp) / len(lp)
        d = math.atan2(math.sin(math.atan2(cyw - cy, cxw - cx) - a_low),
                       math.cos(math.atan2(cyw - cy, cxw - cx) - a_low))
        return d / sweep
    bars.sort(key=loop_t)
    nb = len(bars)
    for k, lp in enumerate(bars):
        fallback_mix = (k / (nb - 1)) if nb > 1 else 0.0
        pal_idx, _hi, _mix = sample_bar_color(
            entry, lp, fill, fox, foy, palette, fallback_mix)
        polys = triangulate_loops([lp])
        for (a, b, c) in polys:
            add_stair_tri_with_fade(stair_builder, a, b, c, fades,
                                    pal_idx, pal_idx, 0)


def generate_stairs(stair_builder, secs, cache, sec_fades, sec_fill_cache,
                    palette, palette_by_name):
    entries = parse_stairs()
    by_sec = {}
    for entry in entries:
        sid = _uint(entry["section_id"])
        by_sec.setdefault(sid, []).append(entry)
    ranges = [(0, 0)] * len(secs)
    for sec in secs:
        idx = sec["idx"]
        start = stair_builder.tris
        for entry in by_sec.get(idx, []):
            floor = _uint(entry["floor_id"])
            if floor_id_of(sec["fl"]) != floor:
                continue
            fades = sec_fades[idx]
            if idx not in sec_fill_cache:
                sec_fill_cache[idx] = render_crop(cache, sec, "fill")
            fill, fox, foy = sec_fill_cache[idx]
            low_idx = palette_by_name[entry["low_color"]]
            high_idx = palette_by_name[entry["high_color"]]
            shape = entry["shape"]
            tcnt = _uint(entry["tread_count"])
            if tcnt == 0:
                tcnt = 1
            if shape.endswith("CURVED"):
                generate_curved_bar_geometry(
                    entry, fill, fox, foy, fades,
                    stair_builder, palette)
                continue
            bars = extract_straight_stair_bars(entry, fill, fox, foy)
            for k, lp in enumerate(bars):
                fallback_mix = (k / (len(bars) - 1)) if len(bars) > 1 else 0.0
                pal_idx, _hi, _mix = sample_bar_color(
                    entry, lp, fill, fox, foy, palette, fallback_mix)
                for (a, b, c) in triangulate_loops([lp]):
                    add_stair_tri_with_fade(stair_builder, a, b, c, fades,
                                            pal_idx, pal_idx, 0)
        ranges[idx] = (start, stair_builder.tris - start)
    return ranges


# ---------------------------------------------------------------------------
# Main build
# ---------------------------------------------------------------------------

def fmt_f(v, nd=3):
    s = f"{v:.{nd}f}"
    if "." in s:
        s = s.rstrip("0").rstrip(".")
    if s == "-0":
        s = "0"
    return s


def main():
    secs = load_sections()
    cache = AtlasCache()
    palette, palette_by_name = load_stair_palette()
    builder = MeshBuilder()
    stair_builder = StairBuilder()

    sec_geom = []
    sec_fades = {}
    sec_fill_cache = {}

    for sec in secs:
        idx = sec["idx"]
        fill_im, fox, foy = render_crop(cache, sec, "fill")
        sec_fill_cache[idx] = (fill_im, fox, foy)
        fades = detect_fades(fill_im[:, :, 3], fox, foy)
        sec_fades[idx] = fades

        # ---- room fill ----
        Cfill = coverage_fill(fill_im, fox, foy, fades)
        floops = marching_squares_loops(Cfill, fox, foy, 0.5, 0.02)
        floops = simplify_loops(floops)
        ftris = triangulate_loops(floops)
        fill_start = builder.tris
        append_polygon_geometry(builder, ftris, fades)
        fill_count = builder.tris - fill_start

        # ---- wall lines (outer bright / inner dark) ----
        line_im, lox, loy = render_crop(cache, sec, "line")
        Cout, Cin = coverage_lines(line_im, lox, loy, fades)
        ranges = []
        for Cmask in (Cout, Cin):
            loops = marching_squares_loops(Cmask, lox, loy, 0.5, 0.02)
            loops = simplify_loops(loops)
            tris = triangulate_loops(loops)
            start = builder.tris
            append_polygon_geometry(builder, tris, fades)
            ranges.append((start, builder.tris - start))
        sec_geom.append(dict(
            idx=idx,
            fill=(fill_start, fill_count),
            outer=ranges[0],
            inner=ranges[1],
            stair=(0, 0)))
        if fades:
            print(f"section {idx:2d} {sec['fl']} {sec['sid']}: "
                  f"fades={len(fades)} fill_tris={fill_count} "
                  f"outer={ranges[0][1]} inner={ranges[1][1]}")

    # ---- stairs ----
    stair_builder = StairBuilder()
    sec_stair_ranges = generate_stairs(
        stair_builder, secs, cache, sec_fades,
        sec_fill_cache, palette, palette_by_name)
    sec_stair_ranges = {i: sec_stair_ranges[i] for i in range(len(secs))}

    # write header
    lines = []
    lines.append("/* Auto-generated by tools/generate_custom_map_geom.py.")
    lines.append("   Pure-vector Sokol geometry traced offline from the 76 official")
    lines.append("   RE9 Care Center section line/fill atlases (no map textures are")
    lines.append("   loaded or rendered in custom_map_mode). Do not edit by hand. */")
    lines.append("#ifndef IR_CUSTOM_MAP_GEOM_H")
    lines.append("#define IR_CUSTOM_MAP_GEOM_H")
    lines.append("")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#include \"re9_map_sections.h\"")
    lines.append("#include \"theme.h\"")
    lines.append("")
    lines.append(f"#define IR_CUSTOM_GEOM_VERT_COUNT {len(builder.verts)}")
    lines.append(f"#define IR_CUSTOM_GEOM_TRI_COUNT {builder.tris}")
    lines.append(f"#define IR_CUSTOM_GEOM_STAIR_VERT_COUNT {len(stair_builder.verts)}")
    lines.append(f"#define IR_CUSTOM_GEOM_STAIR_TRI_COUNT {stair_builder.tris}")
    lines.append(f"#define IR_CUSTOM_STAIR_PALETTE_COUNT {len(palette)}")
    lines.append("")
    lines.append("typedef struct CustomMapGeomVert {")
    lines.append("  float x;")
    lines.append("  float y;")
    lines.append("  float a;")
    lines.append("} CustomMapGeomVert;")
    lines.append("")
    lines.append("typedef struct CustomMapGeomStairVert {")
    lines.append("  float x;")
    lines.append("  float y;")
    lines.append("  float a;")
    lines.append("  uint8_t low_idx;")
    lines.append("  uint8_t high_idx;")
    lines.append("  uint8_t mix;")
    lines.append("  uint8_t pad;")
    lines.append("} CustomMapGeomStairVert;")
    lines.append("")
    lines.append("typedef struct CustomMapGeomSection {")
    lines.append("  uint32_t fill_start;")
    lines.append("  uint32_t fill_count;")
    lines.append("  uint32_t outer_start;")
    lines.append("  uint32_t outer_count;")
    lines.append("  uint32_t inner_start;")
    lines.append("  uint32_t inner_count;")
    lines.append("  uint32_t stair_start;")
    lines.append("  uint32_t stair_count;")
    lines.append("} CustomMapGeomSection;")
    lines.append("")
    lines.append("static const uint32_t IR_CUSTOM_STAIR_PALETTE"
                 "[IR_CUSTOM_STAIR_PALETTE_COUNT] = {")
    for p in palette:
        lines.append(f"  {p['name']},")
    lines.append("};")
    lines.append("")
    lines.append("static const CustomMapGeomVert IR_CUSTOM_GEOM_VERTS"
                 "[IR_CUSTOM_GEOM_VERT_COUNT] = {")
    for (x, y, a) in builder.verts:
        lines.append(f"  {{ {fmt_f(x)}, {fmt_f(y)}, {fmt_f(a)} }},")
    lines.append("};")
    lines.append("")
    lines.append("static const uint16_t IR_CUSTOM_GEOM_INDICES"
                 "[IR_CUSTOM_GEOM_TRI_COUNT * 3u] = {")
    ind = builder.indices
    for i in range(0, len(ind), 12):
        lines.append("  " + ", ".join(str(v) for v in ind[i:i + 12]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("static const CustomMapGeomStairVert IR_CUSTOM_GEOM_STAIR_VERTS"
                 "[IR_CUSTOM_GEOM_STAIR_VERT_COUNT] = {")
    for (x, y, a, lo_i, hi_i, mix) in stair_builder.verts:
        lines.append(
            f"  {{ {fmt_f(x)}, {fmt_f(y)}, {fmt_f(a)}, "
            f"{lo_i}u, {hi_i}u, {mix}u, 0u }},")
    lines.append("};")
    lines.append("")
    lines.append("static const uint16_t IR_CUSTOM_GEOM_STAIR_INDICES"
                 "[IR_CUSTOM_GEOM_STAIR_TRI_COUNT * 3u] = {")
    sind = stair_builder.indices
    for i in range(0, len(sind), 12):
        lines.append("  " + ", ".join(str(v) for v in sind[i:i + 12]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("static const CustomMapGeomSection IR_CUSTOM_GEOM_SECTIONS"
                 "[IR_RE9_SECTION_COUNT] = {")
    for g in sec_geom:
        idx = g["idx"]
        fs, fc = g["fill"]
        os_, oc = g["outer"]
        ins, inc = g["inner"]
        ss, sc = sec_stair_ranges[idx]
        lines.append(
            f"  {{ {fs}u, {fc}u, {os_}u, {oc}u, {ins}u, {inc}u, "
            f"{ss}u, {sc}u }},")
    lines.append("};")
    lines.append("")
    lines.append("#endif")
    lines.append("")
    with open(OUTPUT_HEADER, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))

    print(f"Wrote {OUTPUT_HEADER}:")
    print(f"  geometry verts={len(builder.verts)} tris={builder.tris}")
    print(f"  stair verts={len(stair_builder.verts)} tris={stair_builder.tris}")
    tot_fill = sum(g["fill"][1] for g in sec_geom)
    tot_outer = sum(g["outer"][1] for g in sec_geom)
    tot_inner = sum(g["inner"][1] for g in sec_geom)
    print(f"  fill tris={tot_fill} outer tris={tot_outer} inner tris={tot_inner}")


if __name__ == "__main__":
    main()
