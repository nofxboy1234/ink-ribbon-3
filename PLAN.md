# Implementation Plan: Ink Ribbon — Resident Evil Requiem Care Center Map Engine (Sokol + C)

## Goal Description

Build **Ink Ribbon**, a lightweight, high-performance 2D interactive map engine and dev editor in **C11 + newest Sokol (`floooh/sokol`) + Sokol ImGui (`dcimgui`)** that accurately recreates all four floors (**B, 1F, 2F, 3F**) of the **Rhodes Hill Chronic Care Center** from *Resident Evil Requiem* (Insanity difficulty configuration, per [MapGenie](https://mapgenie.io/resident-evil-requiem/maps/world)) using **pure Sokol vector geometry** (zero map images loaded or rendered at runtime).

This document is written as an **authoritative engineering specification** for **DeepSeek v4.1 Flash** to implement strictly, milestone by milestone, with zero shortcuts. Every milestone ends with automated verification checks and a review gate before advancing.

---

## User Review Required

> [!IMPORTANT]
> **Verified MapGenie Reference Screenshots (`reference/`)**
> The four `2560 × 1408` Insanity-difficulty screenshots (items hidden) are already present in `reference/` (gitignored):
> - `reference/floor_B.png`
> - `reference/floor_1F.png`
> - `reference/floor_2F.png`
> - `reference/floor_3F.png`
>
> **Critical Reference Image Rules for DeepSeek**:
> 1. **Different Zoom/Pan Per PNG**: Each screenshot has a different zoom factor and viewport pan (e.g., `floor_3F.png` is zoomed closer than `floor_1F.png`), plus Chrome's top bar (~125px), bottom-right MapGenie buttons, and the `"CARE CENTER"` title text on `2F`. Do **NOT** assume shared pixel coordinates across PNGs. Calibrate each floor's PNG-to-world `(scale, offset_x, offset_y)` independently using shared multi-floor **stairwell, elevator, and ladder anchors** so all vertical transitions align accurately floor-to-floor.
> 2. **Exclude All Interior Clutter & Icons**: Ignore interior furniture, desks, beds, typewriters, yellow lightning/power icons on `B`, MapGenie UI buttons, and browser chrome. Keep ONLY single-line room/corridor outlines, editable doors, striped shutter barriers, stairs (straight & curved), floor-connecting elevators/ladders, and room/area labels.
> 3. **Zero Images at Runtime**: These screenshots are used **exclusively offline** by Python digitization and visual-diff audit tools. **No image files are ever loaded, bundled, or rendered by the Sokol C application.**

> [!WARNING]
> **Strict Rules for DeepSeek v4.1 Flash (No Shortcuts Policy)**
> 1. **Newest Sokol API Only**: Pin `floooh/sokol` and `floooh/dcimgui` at latest upstream commits. Do **not** use deprecated APIs (`simgui_render()`, `sg_begin_default_pass()`, `bind.fs.images[]`, or `GetTexDataAsRGBA32()`). Use `simgui_flush()` + `simgui_draw()`, `sg_begin_pass()`, `sglue_swapchain()`, `sfons_flush()`, and `dcimgui` `ig*` functions.
> 2. **Zero Map Images at Runtime**: All map walls, doors, shutters, stairs, elevators/ladders, labels, player arrow, waypoints, and paths MUST be rendered as Sokol vector geometry (`sokol_gl` + `sokol_fontstash`).
> 3. **Exact Proportions, Curves & Insanity Layout**: Do NOT invent placeholder boxes or polygonal approximations of curved rooms/stairs (`1F` Central Hall twin curved grand stairs, `1F` Courtyard twin curved stairs, `B` Collection Pool semicircular wall, `2F` Bar & Lounge / Gallery bays). All 4 floors must pass the automated visual overlay audit against `reference/floor_*.png`.
> 4. **Zero Console Spam & Strict Warnings**: Compile all project C files with `-std=c11 -Wall -Wextra -Werror -Wpedantic`. Use 2-space indentation. No stray `printf` / debug logging left in hot paths.
> 5. **Zero Per-Frame Heap Allocations**: No `malloc`/`calloc`/`realloc`/`free` inside `frame()` or fixed-step update loops.
> 6. **Do Not Advance Past a Milestone Without Passing Its Verification Gate**: Every milestone has explicit unit tests and visual/behavioral checks.

---

## Architecture Overview

```mermaid
flowchart TB
  subgraph Offline["Offline Authoring & Verification Pipeline (Python, Never Shipped at Runtime)"]
    Ref["reference/floor_{B,1F,2F,3F}.png\n(2560x1408 MapGenie Insanity screenshots)"]
    Spec["tools/map_source.json\n(Per-floor calibrated single-line walls,\ncurves, rooms, labels, doors, shutters,\nstraight & curved stairs, elevators, ladders)"]
    Comp["tools/compile_map.py\n(Validates floor-to-floor anchor alignment,\ntriangulates NavMesh, links door & vertical\nportals, writes binary .irmap + CRC32)"]
    Audit["tools/verify_overlay.py\n(Renders .irmap vectors over each reference PNG\nusing per-floor calibration -> build/audit/*.png)"]
    Ref --> Spec --> Comp --> Bin["data/care_center.irmap\n(Compact Binary Map File)"]
    Bin --> Audit
    Ref --> Audit
  end

  subgraph Engine["Ink Ribbon Runtime Engine (Pure C11 + Sokol)"]
    IO["map_io.c\n(Binary Load + Atomic Save + CRC32)"]
    Sim["player.c & collision.c\n(Fixed-timestep 120Hz WASD + circle-vs-segment\nwall/railing/shutter/red-door collision +\nstair/elevator/ladder floor transitions)"]
    Nav["nav.c\n(Multi-floor A* + Funnel SSFA +\nCollision-safe Fillet Smoothing + Pure Pursuit)"]
    Plan["plan_mode.c\n(Paused route planner: click/drag/delete\nnumbered Dracula waypoints + route preview)"]
    Render["render_map.c & render_hud.c\n(sokol_gl thick vector lines/arcs/shutters +\nsokol_fontstash labels, badges, Play floor selector)"]
    Debug["debug_ui.c\n(sokol_imgui + dcimgui: Dracula theme,\nDoor Editor, Properties, Save/Dirty, Quit Modal, FPS)"]
  end

  Bin <--> IO
  IO --> Sim
  IO --> Nav
  IO --> Render
  IO --> Debug
  Plan --> Nav
  Nav --> Sim
```

---

## Canonical Visual & Color Specification

Every module MUST include `src/theme.h` and reference these exact constants. **Never hardcode duplicate RGB/hex literals in rendering or UI code.**

### Map, Door & Shutter Colors (Shared Exact Shades)

| Constant | Hex | RGBA (`0..255`) | Used For |
|---|---|---|---|
| `IR_COLOR_BG` | `#000000` | `(0, 0, 0, 255)` | Pure black map canvas background |
| `IR_COLOR_WHITE` | `#F8F8F2` | `(248, 248, 242, 255)` | **Map wall outlines AND White doors** (exact same shade!) + Stair treads/railings + Ladder rungs |
| `IR_COLOR_RED` | `#FF5555` | `(255, 85, 85, 255)` | **Red doors** (impassable; exact same shade in map + editor swatches) |
| `IR_COLOR_BLUE` | `#4DA6FF` | `(77, 166, 255, 255)` | **Blue doors** (passable; exact same shade in map + editor swatches) |
| `IR_COLOR_SHUTTER_STRIPE` | `#C94A5A` | `(201, 74, 90, 255)` | Diagonal warning stripes on **impassable striped shutter barriers** (1F/2F Central Hall) |
| `IR_COLOR_SHUTTER_BG` | `#1C1216` | `(28, 18, 22, 255)` | Dark fill behind shutter barrier stripes |
| `IR_COLOR_LABEL` | `#CCCCCC` | `(204, 204, 204, 230)` | Room / area labels on black |

### Dracula Theme Palette (Debug Mode ImGui, Player Arrow, Waypoints, FPS)

| Constant | Hex | RGBA (`0..255`) | Used For |
|---|---|---|---|
| `DRACULA_BG` | `#282A36` | `(40, 42, 54, 245)` | ImGui WindowBg / PopupBg |
| `DRACULA_CURRENT` | `#44475A` | `(68, 71, 90, 255)` | ImGui FrameBg / Button / Header / Selection |
| `DRACULA_FG` | `#F8F8F2` | `(248, 248, 242, 255)` | ImGui primary text |
| `DRACULA_COMMENT` | `#6272A4` | `(98, 114, 164, 255)` | ImGui Borders / Disabled text / Secondary lines |
| `DRACULA_CYAN` | `#8BE9FD` | `(139, 233, 253, 255)` | Planned route spline, waypoint cycle color 1, hover accents |
| `DRACULA_GREEN` | `#50FA7B` | `(80, 250, 123, 255)` | **Debug Mode FPS counter (top-right)**, Save toast, waypoint cycle color 2 |
| `DRACULA_ORANGE` | `#FFB86C` | `(255, 184, 108, 255)` | `[Modified]` unsaved badge, floor-transition indicator, waypoint cycle color 3 |
| `DRACULA_PINK` | `#FF79C6` | `(255, 121, 198, 255)` | Selected door highlight ring, ImGui active accents, waypoint cycle color 4 |
| `DRACULA_PURPLE` | `#BD93F9` | `(189, 147, 249, 255)` | ImGui title/active buttons, waypoint cycle color 5 |
| `DRACULA_RED` | `#FF5555` | `(255, 85, 85, 255)` | Unreachable route warning, Discard button |
| `DRACULA_YELLOW` | `#F1FA8C` | `(241, 250, 140, 255)` | **Player arrow** |

---

## Mode, Camera & Input Contract

### Camera Rules (All Modes)
- **Pan**: **Left-click drag** on the map canvas pans smoothly in **Play Mode**, **Debug Mode**, and **Plan Mode** (with a `5px` drag threshold in Debug Mode and Plan Mode so clicks still select doors / place waypoints cleanly, and dragging a waypoint handle in Plan Mode moves the waypoint rather than panning).
- **Zoom**: **Mouse wheel (middle scroll wheel)** zooms smoothly centered on the cursor.
- **Zoom Range (`50%` – `200%`, Default `100%`)**:
  - Compute a comfortable per-viewport `base_zoom` (`100%`) where the map rooms and labels are comfortably legible and centered.
  - Default on launch (and on pressing `R` / `Home`) is **`1.0f` (`100%`)**.
  - Clamp `zoom_factor` strictly to **`[0.50f, 2.00f]`** (`50%` min zoom-out to `200%` max zoom-in).

### Mode Rules

| Mode | Entry / Toggle | Simulation State | Allowed Interactions |
|---|---|---|---|
| **Play Mode** (default on startup) | App starts here; `P` exits Plan Mode; `F1` exits Debug Mode | **Running** (120Hz fixed step) | **WASD / Arrow keys** for manual player movement (ONLY movement control in Play Mode). **`Space`**: start/pause autonomous navigation along queued waypoints (any WASD/Arrow press cancels auto-nav). **Left-click drag**: pan map; **Mouse wheel**: zoom `50%–200%` (default `100%`); **`R`**: reset view to `100%` centered. **`1`/`2`/`3`/`4`** or clickable Sokol HUD buttons: switch displayed floor (`B`, `1F`, `2F`, `3F`). |
| **Plan Mode** (Play Mode sub-mode) | Press **`P`** in Play Mode | **Paused** | **Left-click** (`<= 5px` move) walkable floor: append numbered waypoint (`1..N`). **Left-drag** starting on an existing waypoint handle: move it live. **Left-drag** (`> 5px` move) starting off a waypoint: pan map. **Mouse wheel**: zoom `50%–200%`. **Right-click** waypoint (or `Backspace`): delete & renumber. **`C`**: clear all waypoints. **`1`/`2`/`3`/`4`** or HUD buttons: switch floors to place multi-floor waypoints. **`Space`**: exit Plan Mode, unpause, and start smooth navigation! **`P`/`Esc`**: exit Plan Mode (keep waypoints). |
| **Debug Mode** (Dev Tooling) | Press **`F1`** or **`` ` ``** | **Paused** (optional "Live Sim" checkbox in toolbar) | Dracula-themed ImGui UI: top-right **FPS in Dracula Green**, **Floor Selector (`B/1F/2F/3F`)**, **Map Editor** (**Left-click** `<= 5px` picks/deselects editable doors; **Left-drag** `> 5px` pans map; **Mouse wheel** zooms `50%–200%`; **Door Properties Panel** sets White/Red/Blue; striped shutter barriers are non-selectable), **Modified indicator**, **Save (`Ctrl+S`)** / **Revert**, zoom indicator (`50%–200%`), debug layer toggles. |
| **Unsaved Close Guard** (Global) | Window Close (`X` / `Alt+F4`) when `map.modified == true` | **Paused** | Intercepts `SAPP_EVENTTYPE_QUIT_REQUESTED` via `sapp_cancel_quit()`. Opens Dracula ImGui modal: **Save & Quit**, **Discard & Quit**, **Cancel**. |

---

## Binary File Format Specification (`data/care_center.irmap`)

All integers are **little-endian**, explicitly sized (`uint8_t`, `uint16_t`, `uint32_t`, `int32_t`, `float` IEEE-754). No raw pointers or platform-dependent `size_t` / padding structs are written without explicit serialization or `_Static_assert(sizeof(...))`.

### File Layout

1. **Header (`72 bytes`)**:
   - `char magic[4]` = `"IRMP"`
   - `uint32_t version` = `2`
   - `uint32_t crc32` (CRC-32 over all bytes after `crc32` field)
   - `uint32_t flags` = `0`
   - `uint32_t floor_count` = `4` (`0=B`, `1=1F`, `2=2F`, `3=3F`)
   - `uint32_t wall_count`
   - `uint32_t door_count`
   - `uint32_t shutter_count` (impassable striped shutter barriers!)
   - `uint32_t stair_count` (straight & curved stairs, both cross-floor and internal flights)
   - `uint32_t portal_count` (floor-connecting elevators & ladders!)
   - `uint32_t label_count`
   - `uint32_t nav_vert_count`
   - `uint32_t nav_tri_count`
   - `uint32_t string_table_bytes`
   - `float player_spawn_x`, `player_spawn_y`
   - `uint32_t player_spawn_floor` (`1` = `1F` Central Hall)
   - `uint32_t reserved` = `0`

2. **Fixed Record Arrays (sequential, tightly packed)**:
   - **`IrFloor[floor_count]`** (`32 bytes` each):
     - `uint8_t id` (`0=B, 1=1F, 2=2F, 3=3F`), `char short_name[4]` (`"B"`, `"1F"`, `"2F"`, `"3F"`), `uint8_t pad[3]`
     - `float bounds_min_x, bounds_min_y, bounds_max_x, bounds_max_y`
     - `uint32_t first_nav_tri`, `uint32_t nav_tri_count`
   - **`IrWall[wall_count]`** (`24 bytes` each):
     - `uint8_t floor_id`, `uint8_t wall_kind` (`0=OUTLINE_WALL`, `1=STAIR_RAILING`), `uint16_t flags`
     - `float x0, y0, x1, y1` (single clean line segment — NO double lines; curved walls like `B` Collection Pool and `2F` bays are tessellated into smooth dense polylines `>= 16` segments)
     - `uint32_t reserved`
   - **`IrDoor[door_count]`** (`36 bytes` each):
     - `uint16_t id`, `uint8_t floor_id`, `uint8_t color` (`0=WHITE`, `1=RED`, `2=BLUE`)
     - `uint32_t name_offset` (offset into null-terminated string table)
     - `float x0, y0, x1, y1` (exact doorway endpoints on wall)
     - `float nx, ny` (unit normal perpendicular to doorway)
     - `uint16_t room_a_label_id`, `uint16_t room_b_label_id`
   - **`IrShutter[shutter_count]`** (`24 bytes` each — **permanent impassable striped barriers**):
     - `uint16_t id`, `uint8_t floor_id`, `uint8_t reserved_u8`
     - `float x0, y0, x1, y1` (barrier endpoints along wall opening, e.g. `1F`/`2F` Central Hall shutters)
     - `float thickness` (visual bar depth in world units for clipped diagonal stripe rendering)
   - **`IrStair[stair_count]`** (`104 bytes` each — **straight OR curved stairs, NO arrows**):
     - `uint16_t id`, `uint8_t floor_id`, `uint8_t target_floor_id` (equals `floor_id` if an internal single-floor step flight, else paired destination floor!)
     - `uint8_t shape` (`0=STAIR_STRAIGHT`, `1=STAIR_CURVED_ARC`)
     - `uint8_t flags` (`bit0 = IS_FLOOR_TRANSITION`)
     - `uint8_t tread_count`, `uint8_t reserved_u8`
     - `uint16_t paired_stair_id`, `uint16_t reserved_u16`
     - `float quad_x[4], quad_y[4]` (for `STAIR_STRAIGHT`: ordered corners `[0..1]` = entry edge, `[2..3]` = exit/transition edge; side edges `[0->3]` and `[1->2]` are railings. For `STAIR_CURVED_ARC`: entry/exit chord endpoints for trigger checks.)
     - `float arc_cx, arc_cy, arc_inner_r, arc_outer_r, arc_angle_start, arc_angle_end` (used when `shape == STAIR_CURVED_ARC`, e.g. `1F` Central Hall & `1F` Courtyard curved stairs; `tread_count` radial lines drawn from `arc_inner_r` to `arc_outer_r` between `arc_angle_start` and `arc_angle_end`, with curved inner/outer railings!)
     - `float exit_x, exit_y` (aligned landing position on `target_floor_id`)
     - `float exit_dir_x, exit_dir_y` (unit vector facing out of landing onto `target_floor_id`)
     - `float travel_cost` (physical traversal length for A*)
   - **`IrPortal[portal_count]`** (`48 bytes` each — **floor-connecting Elevators & Ladders**):
     - `uint16_t id`, `uint8_t floor_id`, `uint8_t target_floor_id`
     - `uint8_t portal_kind` (`0=PORTAL_ELEVATOR`, `1=PORTAL_LADDER`)
     - `uint8_t reserved_u8`, `uint16_t paired_portal_id`
     - `float x, y, radius` (trigger zone center & radius on `floor_id` — anchored vertically to `paired_portal_id`'s `(x, y)` on `target_floor_id`!)
     - `float exit_x, exit_y` (spawn/arrival position on `target_floor_id`, offset slightly outside trigger or using transition hysteresis so no bounce-back occurs)
     - `float exit_dir_x, exit_dir_y`
     - `float travel_cost`
     - `float icon_angle` (orientation for drawing subtle architectural ladder rungs on map)
     - `uint32_t name_offset` (offset into string table, e.g., `"Elevator (1F <-> B)"`, `"Attic Ladder (2F <-> 3F)"`)
   - **`IrLabel[label_count]`** (`20 bytes` each):
     - `uint8_t floor_id`, `uint8_t size_class` (`0=SMALL`, `1=NORMAL`, `2=MAJOR`), `uint16_t flags`
     - `uint32_t text_offset` (offset into string table)
     - `float x, y` (centered anchor in world units)
     - `float max_width` (hint for optional wrapping/scaling)
   - **`IrNavVert[nav_vert_count]`** (`8 bytes` each):
     - `float x, y`
   - **`IrNavTri[nav_tri_count]`** (`28 bytes` each):
     - `uint32_t v[3]` (indices into `IrNavVert`, counter-clockwise winding)
     - `int32_t neighbor[3]` (`-1` if solid wall/railing/shutter, else adjacent `IrNavTri` index — can point to a triangle on `target_floor_id` for stair/elevator/ladder portals!)
     - `uint8_t edge_kind[3]` (`0=OPEN`, `1=DOOR`, `2=STAIR_PORTAL`, `3=VERTICAL_PORTAL`)
     - `uint8_t floor_id`
     - `int16_t edge_ref[3]` (`door_id` if `EDGE_DOOR`, `stair_id` if `EDGE_STAIR_PORTAL`, `portal_id` if `EDGE_VERTICAL_PORTAL`, `-1` otherwise)
     - `uint16_t reserved`
   - **`char string_table[string_table_bytes]`** (null-terminated UTF-8 strings)

> [!TIP]
> **Why Atomic Binary Save Is Trivial & Safe**:
> Editing door colors in Debug Mode modifies `map.doors[i].color` in memory and sets `map.modified = true`. Saving serializes the exact `IrMap` struct to `data/care_center.irmap.tmp`, recomputes CRC32, flushes (`fflush` + `fsync`), closes, and calls `rename()` onto `data/care_center.irmap`. A crash mid-save can never corrupt the map file!

---

## Proposed Repository Structure

```text
/home/dylan/repos/ink-ribbon-3/
├── CMakeLists.txt
├── PLAN.md
├── .gitignore                      # Ignores build/, reference/, *.tmp
├── third_party/
│   ├── sokol/                      # Pinned newest floooh/sokol (sokol_app/gfx/glue/log/time + util/sokol_gl/imgui/fontstash)
│   ├── dcimgui/                    # Pinned newest floooh/dcimgui (Dear ImGui C bindings + C++ core)
│   └── fontstash/                  # fontstash.h + stb_truetype.h
├── assets/
│   └── fonts/
│       └── ui.ttf                  # Bundled crisp open-source sans/mono TTF for labels + HUD
├── data/
│   └── care_center.irmap           # Compiled binary map loaded & saved by the C engine
├── reference/                      # (Gitignored) Verified 2560x1408 MapGenie Insanity screenshots
│   ├── floor_B.png
│   ├── floor_1F.png
│   ├── floor_2F.png
│   └── floor_3F.png
├── tools/
│   ├── map_source.json             # Digitized vector source + per-floor calibration transforms for B, 1F, 2F, 3F
│   ├── compile_map.py              # Validates anchor alignment & geometry, builds NavMesh + portals, emits care_center.irmap
│   ├── verify_overlay.py           # Renders .irmap vectors over reference/floor_*.png -> build/audit/*.png
│   └── inspect_irmap.py            # CLI inspector & integrity validator for care_center.irmap
├── src/
│   ├── main.c                      # Sokol app entry, frame lifecycle, input dispatch, quit guard
│   ├── sokol_impl.c                # Single translation unit for SOKOL_IMPL + SOKOL_IMGUI_IMPL + SOKOL_FONTSTASH_IMPL
│   ├── theme.h                     # Canonical map/door/shutter colors & full Dracula palette
│   ├── app_state.h                 # Central zero-alloc application state struct
│   ├── math2d.h                    # Pure inline 2D vector, segment, arc, circle, polygon math helpers
│   ├── map_types.h                 # Binary format & runtime IrMap structs + _Static_asserts
│   ├── map_io.h / map_io.c         # CRC32, binary load, bounds checks, atomic binary save
│   ├── camera.h / camera.c         # Left-drag pan, wheel cursor-zoom clamped 50%..200% (default 100%), screen<->world
│   ├── collision.h / collision.c   # Circle-vs-segment wall/railing/shutter/red-door collision + stair/elevator/ladder triggers
│   ├── nav.h / nav.c               # Multi-floor A*, SSFA funnel, collision-safe fillet smoothing, Pure Pursuit
│   ├── player.h / player.c         # Fixed-timestep WASD movement + smooth turning-circle auto-navigation
│   ├── plan_mode.h / plan_mode.c   # Waypoint add/drag/delete/clear + multi-floor route caching
│   ├── render_map.h / render_map.c # Pure Sokol vector drawing: walls, doors, striped shutters, straight/curved stairs, portals, labels, arrow, paths
│   ├── render_hud.h / render_hud.c # Pure Sokol Play/Plan Mode floor selector (B/1F/2F/3F) + mode badge
│   └── debug_ui.h / debug_ui.c     # Dracula-themed ImGui: FPS (top-right green), Door Editor, Properties, Quit Modal
└── tests/
    ├── test_map_io.c               # Binary round-trip, CRC corruption rejection, door-color save test
    ├── test_collision.c            # Wall/railing/shutter/red-door blocking, white/blue pass, stair/elevator/ladder transitions
    └── test_nav.c                  # Multi-floor A* across B<->1F<->2F<->3F, shutter & red-door blocking, turning circle clearance
```

---

## Detailed Phased Implementation Plan (For DeepSeek v4.1 Flash)

DeepSeek MUST complete each milestone in order, run all verification commands for that milestone, and stop for review before starting the next milestone.

---

### Milestone 1: Build System, Newest Sokol + dcimgui Bootstrap, Theme & Window Quit Guard

#### Objective
Establish a rock-solid, warning-free CMake + Ninja build using the newest `floooh/sokol` and `floooh/dcimgui`, prove pure Sokol vector + fontstash rendering on black alongside Dracula-themed `sokol_imgui`, verify top-right Dracula Green FPS in Debug Mode, and verify `SAPP_EVENTTYPE_QUIT_REQUESTED` cancellation.

#### Exact Implementation Requirements
1. **Dependencies (`third_party/`)**:
   - Vendor/fetch newest `floooh/sokol` (`sokol_app.h`, `sokol_gfx.h`, `sokol_glue.h`, `sokol_log.h`, `sokol_time.h`, `util/sokol_gl.h`, `util/sokol_imgui.h`, `util/sokol_fontstash.h`).
   - Vendor/fetch newest `floooh/dcimgui` (`src/cimgui.h`, `cimgui.cpp`, `imgui*.cpp`, `imgui*.h`, `imconfig.h`, `imstb_*.h`).
   - Vendor `fontstash.h` + `stb_truetype.h` into `third_party/fontstash/`.
   - Copy a crisp open-source TTF font (e.g., `DejaVuSans.ttf` or `JetBrainsMono-Medium.ttf` from `/usr/share/fonts`) into `assets/fonts/ui.ttf`.
2. **`CMakeLists.txt`**:
   - Compile `dcimgui` C++ sources into static library `dcimgui` (`C++17`, no `-Werror` on third-party code).
   - Compile `src/sokol_impl.c` as static library `sokol_impl` (defines `SOKOL_IMPL`, `SOKOL_GLCORE`, `SOKOL_IMGUI_IMPL`, `SOKOL_FONTSTASH_IMPL`, `FONTSTASH_IMPLEMENTATION`, `STB_TRUETYPE_IMPLEMENTATION`).
   - Compile all application `src/*.c` files with strict C11 flags: `-std=c11 -Wall -Wextra -Werror -Wpedantic`.
   - Link `GL`, `X11`, `Xi`, `Xcursor`, `dl`, `pthread`, `m`, and C++ stdlib via `dcimgui`.
   - Add `ctest` unit tests with `-DIR_ENABLE_ASAN=ON` option (`-fsanitize=address,undefined`).
3. **CRITICAL Newest Sokol Lifecycle (`src/main.c`)**:
   Follow this **exact** frame order (do NOT call deprecated `simgui_render()`):
   ```c
   static void frame(void) {
     // 1. Update timing & fixed-timestep simulation (1/120s accumulator, clamp dt <= 0.05s)
     // 2. Build Sokol GL + Fontstash commands (map, doors, shutters, stairs, portals, labels, arrow, waypoints, Play HUD)
     // 3. Flush fontstash atlas BEFORE render pass:
     sfons_flush(state.fons);
     // 4. Build ImGui frame (Debug Mode or Quit Modal) and call simgui_flush() OUTSIDE render pass:
     simgui_new_frame(&(simgui_frame_desc_t){
       .width = sapp_width(),
       .height = sapp_height(),
       .delta_time = (float)sapp_frame_duration(),
       .dpi_scale = sapp_dpi_scale(),
     });
     debug_ui_build(&state);
     simgui_flush();

     // 5. Render pass (pure black clear, 4x MSAA swapchain)
     sg_begin_pass(&(sg_pass){
       .action = {
         .colors[0] = {
           .load_action = SG_LOADACTION_CLEAR,
           .clear_value = { 0.0f, 0.0f, 0.0f, 1.0f },
         },
       },
       .swapchain = sglue_swapchain(),
     });
     sgl_draw();
     simgui_draw();
     sg_end_pass();
     sg_commit();
   }
   ```
   - Configure `sapp_desc`: `.sample_count = 4`, `.high_dpi = true`, `.swap_interval = 1`, `.window_title = "Ink Ribbon — Care Center"`.
   - Configure `sgl_desc_t`: `.sample_count = sapp_sample_count()`, `.max_vertices = 262144`, `.max_commands = 32768`, `.logger.func = slog_func`.
   - Configure `simgui_desc_t`: `.sample_count = sapp_sample_count()`, `.logger.func = slog_func`.
4. **Dracula Theme (`src/theme.h` & `src/debug_ui.c`)**:
   - Implement `debug_ui_apply_dracula_theme(void)` setting all `ImGuiCol_*` entries on `igGetStyle()` to exact Dracula palette values (`WindowRounding = 6.0f`, `FrameRounding = 4.0f`, crisp 1px `#6272A4` borders).
   - Top-right FPS overlay (shown **only** in Debug Mode): borderless, non-interactive, pinned to `(DisplaySize.x - 12, 12)` with pivot `(1.0f, 0.0f)`, rendered via `igTextColored(DRACULA_GREEN_VEC4, "FPS: %.0f (%.2f ms)", fps, ms)`.
5. **Quit Interception**:
   - In `event(const sapp_event* ev)`:
     ```c
     if (ev->type == SAPP_EVENTTYPE_QUIT_REQUESTED) {
       if (state.map.modified) {
         sapp_cancel_quit();
         state.show_quit_modal = true;
       }
     }
     ```

#### Milestone 1 Verification Gate
- `cmake -B build -G Ninja -DIR_ENABLE_ASAN=ON && cmake --build build` succeeds with **0 warnings, 0 errors**.
- Launching `./build/ink_ribbon` opens a pure black window in **Play Mode** (no ImGui visible).
- Pressing `F1` toggles **Debug Mode** showing Dracula-styled ImGui and top-right Dracula Green FPS counter.
- Pressing `F1` again returns cleanly to Play Mode.

---

### Milestone 2: Binary Map Format (`.irmap`), Per-Floor Anchor Calibration & Exact 4-Floor Care Center Geometry

#### Objective
Implement the binary map loader/saver (`map_io.c`) with unit tests, and accurately digitize **all 4 floors (`B`, `1F`, `2F`, `3F`)** of the Resident Evil Requiem Care Center (Insanity difficulty) from `reference/floor_*.png` into `tools/map_source.json` -> `data/care_center.irmap`, with shared vertical floor-to-floor calibration anchors and automated visual overlay verification.

#### Exact Implementation Requirements
1. **Binary I/O (`src/map_types.h`, `src/map_io.h`, `src/map_io.c`)**:
   - Implement exact little-endian serialization & deserialization matching the `IRMP` v2 specification above (including `IrShutter`, `IrStair` straight + curved arc fields, and `IrPortal` elevators + ladders).
   - Implement IEEE 802.3 CRC-32 (`0xEDB88320`) verified on every load.
   - Validate all array counts, index bounds (`tri.v[k] < nav_vert_count`, `tri.neighbor[k] < nav_tri_count`, `door/shutter/stair/portal.floor_id < floor_count`, null-terminated string offsets within `string_table_bytes`) — reject malformed files cleanly.
   - Implement atomic save `ir_map_save(const IrMap* map, const char* path)`: write to `<path>.tmp`, verify byte count, `fflush`/`fsync`, `fclose`, `rename()`.
2. **Per-Floor Reference Calibration & Shared Vertical Anchor Alignment**:
   - Because each `reference/floor_*.png` was captured at a different zoom/pan, store a `calibration` transform `(px_origin_x, px_origin_y, px_per_world_unit)` per floor in `tools/map_source.json` (used ONLY offline by `compile_map.py` and `verify_overlay.py`).
   - Derive the per-floor calibration transforms by locking shared vertical anchors across floors:
     - **`1F ↔ 2F`**: Central Hall twin grand stairs, West Wing NW stairwell (Cold Storage / Filing Room ↔ Bar & Lounge NW), West Wing SW stairwell (Custodian's Office ↔ Office SW), East Wing stairwell (east of Waiting Room ↔ east of Lead Researcher's Office), and South-Central/Rehab Wing stairs.
     - **`B ↔ 1F`**: Shared **`Elevator`** shaft anchor (`1F` Elevator south of East Wing Lobby ↔ `B` Elevator near Furnace/Collection Pool & East Elevator).
     - **`2F ↔ 3F`**: Shared **`3F` Lounge NW stairwell**, **`3F` Director's Office Elevator**, and **`2F` Chairman's Office ↔ `3F` Attic Storage ladder** (plus East/Attic stair link).
   - `tools/compile_map.py` MUST verify that every paired cross-floor stair, elevator, and ladder aligns vertically in world coordinates within strict tolerance (`<= 12.0` world units for stair flight run offsets, `<= 2.0` world units for vertical elevator/ladder shafts!) and fail the build if any pair is misaligned or unlinked!
3. **Care Center Digitization (`tools/map_source.json`)**:
   - Digitized directly from `reference/floor_B.png`, `reference/floor_1F.png`, `reference/floor_2F.png`, `reference/floor_3F.png`:
     - **`B` (Basement)** rooms/labels: `Workshop`, `Holding Cells`, `Inspection`, `Furnace`, `Security Room`, `Boiler Room`, `Bunkroom`, `Elevator` (west & east), `Collection Pool` (with smooth semicircular curved outer wall!), `Processing`.
     - **`1F`** rooms/labels: `Cold Storage`, `Filing Room`, `Dining Room`, `Courtyard` (with twin curved amphitheater stairs!), `Restroom`, `Pantry`, `Kitchen`, `Parlor`, `Central Hall` (with twin curved grand stairs!), `East Wing Lobby`, `Treatment Room`, `Examination Room`, `Blood Lab`, `Isolation Ward`, `Security Manager's Office`, `Waiting Room`, `Closet`, `Custodian's Office`, `Medication Room`, `Guard Office`, `Elevator`, `Garage`, `Rehabilitation Ward`.
     - **`2F`** rooms/labels: `Bar & Lounge` (curved outer bay!), `Kitchenette`, `Office`, `Records Room`, `Gallery` (curved bay!), `Chairman's Office`, `Central Hall`, `Room 201`, `Room 202`, `Room 203`, `Nurses' Station`, `Conference Room`, `Lead Researcher's Office`.
     - **`3F`** rooms/labels: `Lounge`, `Director's Office`, `Meeting Room`, `Elevator`, `Attic Storage`, `Attic`, `Medical Supply Room`.
   - **Single Outlines Only**: Collapse MapGenie's double walls into single clean wall segments (`OUTLINE_WALL`), splitting cleanly at every door and shutter opening.
   - **No Interior Details / No Items**: Omit desks, beds, furniture, typewriters, yellow lightning/power icons on `B`, and all item markers.
   - **Editable Doors (`IrDoor`)**: Every normal doorway digitized at exact wall break, default `color = DOOR_WHITE (0)`, meaningful room-pair label.
   - **Striped Shutter Barriers (`IrShutter`)**: Every red/black striped shutter gate (e.g., `1F` Central Hall south shutter, `2F` Central Hall south & east shutters) digitized as an `IrShutter` permanent impassable barrier — NOT an editable door!
   - **Stairs (`IrStair`)**: Straight flights (`STAIR_STRAIGHT`) and curved flights (`STAIR_CURVED_ARC` for `1F` Central Hall and `1F` Courtyard), with tread counts matching MapGenie and solid side railings (`STAIR_RAILING`).
   - **Elevators & Floor-Connecting Ladders (`IrPortal`)**: Anchored vertically between connected floors.
4. **Offline Compiler (`tools/compile_map.py`)**:
   - Validates geometry, wall-door splits, shutter placement, stair/elevator/ladder vertical alignment, and non-self-intersecting walkable polygons.
   - Generates a **Constrained Triangulated NavMesh** per floor:
     - Links internal edges as `EDGE_OPEN`.
     - Links triangles bordering each editable door across the doorway as `EDGE_DOOR` referencing `door_id`.
     - Keeps all walls, stair railings, and **striped shutter barriers (`IrShutter`)** strictly solid (`neighbor = -1`, permanently impassable!).
     - Links cross-floor stairs as `EDGE_STAIR_PORTAL` and cross-floor elevators/ladders as `EDGE_VERTICAL_PORTAL`.
     - Verifies multi-floor reachability across `B`, `1F`, `2F`, and `3F` when all editable doors are White!
   - Writes `data/care_center.irmap`.
5. **Automated Visual Proportion Audit (`tools/verify_overlay.py`)**:
   - Reads `data/care_center.irmap` and projects every floor's vectors back onto `reference/floor_{B,1F,2F,3F}.png` using the per-floor calibration transform (walls in cyan, doors in magenta, shutters in red, stairs in yellow, portals in green, labels in white), saving `build/audit/overlay_{B,1F,2F,3F}.png` plus a floor-by-floor summary & vertical-anchor alignment report!

#### Milestone 2 Verification Gate
- `ctest --test-dir build --output-on-failure` passes `test_map_io` (save/load round-trip, CRC corruption rejection, door color mutation round-trip).
- `python3 tools/compile_map.py` completes with 0 geometry, anchor-alignment, or connectivity errors.
- `python3 tools/verify_overlay.py` generates `build/audit/overlay_{B,1F,2F,3F}.png` showing **tight 1:1 alignment** of all rooms, curves, corridors, doors, striped shutters, stairs, elevators/ladders, and labels against the MapGenie Insanity screenshots (visually audited before proceeding!).

---

### Milestone 3: Pure Sokol Vector Map Renderer, Camera (`50%–200%`), Room Labels & Floor Selector HUD

#### Objective
Render the entire Care Center map cleanly on pure black with Sokol (`sokol_gl` + `sokol_fontstash`), including crisp thick vector walls/curves, white/red/blue doors, striped shutter barriers, MapGenie-style straight & curved stairs (no arrows), elevators/ladders, room labels, left-drag pan + `50%–200%` cursor-centered zoom (default `100%`), and the `B / 1F / 2F / 3F` floor selector HUD.

#### Exact Implementation Requirements
1. **Crisp Thick Vector Primitives (`src/render_map.c`)**:
   - **FORBIDDEN**: Do NOT use `GL_LINES` / `sgl_begin_lines()` for walls, doors, shutters, or stairs (`glLineWidth` is capped at `1.0px` on OpenGL Core).
   - **REQUIRED**: Render every segment as an expanded quad (2 triangles) via `sgl_begin_triangles()` with 4x MSAA so outlines, treads, and arcs are razor-sharp at every zoom level.
2. **Exact Visual Language**:
   - **Map Walls & Curved Walls**: Single crisp outlines in `IR_COLOR_WHITE` (`~2.2px` screen-clamped `[1.5px, 3.5px]`).
   - **Editable Doors**: Drawn in `IR_COLOR_WHITE` (default), `IR_COLOR_RED`, or `IR_COLOR_BLUE` using the exact shared constants in `theme.h` (slightly thicker `~1.6x` wall width with tiny `~2px` black hinge clearance gaps at endpoints so white doors read unmistakably against white walls while using the exact same white shade!).
     - In Debug Mode: hovered door shows `DRACULA_CYAN` highlight; selected door shows `DRACULA_PINK` selection brackets/halo.
   - **Striped Shutter Barriers (`IrShutter`)**:
     - Drawn to match MapGenie's red/black diagonal-striped shutter gates: dark `IR_COLOR_SHUTTER_BG` filled bar with crisp parallel diagonal `IR_COLOR_SHUTTER_STRIPE` stripes clipped cleanly inside the bar rectangle, framed by thin `IR_COLOR_WHITE` edge ticks! Never highlighted or selectable in the door editor.
   - **Stairs (Matching MapGenie Style — NO Arrows)**:
     - **`STAIR_STRAIGHT`**: Two solid side railing lines + `tread_count` evenly spaced parallel tread lines in `IR_COLOR_WHITE` spanning perpendicular between railings.
     - **`STAIR_CURVED_ARC`**: Smooth curved inner and outer railing arcs (tessellated polylines) + `tread_count` evenly spaced **radial** tread lines from `arc_inner_r` to `arc_outer_r` in `IR_COLOR_WHITE` (accurately recreating `1F` Central Hall and `1F` Courtyard curved stairs!).
     - **NO directional arrows overlaid on stairs.**
   - **Elevators & Floor-Connecting Ladders (`IrPortal`)**:
     - Elevators: clean subtle architectural framing matching MapGenie's outline (plus its `"Elevator"` room label).
     - Ladders: crisp minimal architectural ladder symbol (two parallel side rails + 3–4 rungs in `IR_COLOR_WHITE` oriented by `icon_angle`, matching MapGenie's clean ladder glyph).
   - **Room/Area Labels (`sokol_fontstash`)**:
     - Centered at `(label.x, label.y)` in `IR_COLOR_LABEL`, scaled cleanly with camera zoom (clamped to readable min/max screen pixel sizes; supports multi-line `\n` labels for narrow rooms like `Security Manager's\nOffice` or `Custodian's\nOffice`).
3. **2D Camera (`src/camera.h`, `src/camera.c`)**:
   - **Left-click drag** pans smoothly in Play Mode, Debug Mode (when drag `> 5px` & `!WantCaptureMouse`), and Plan Mode (when drag `> 5px` starting off a waypoint handle).
   - **Mouse wheel** zooms smoothly centered on the cursor position.
   - **Zoom Range**:
     - `base_zoom` is computed so `100%` (`zoom_factor = 1.0f`) displays a comfortable, clearly legible view of the Care Center map.
     - Launch default is `zoom_factor = 1.0f` (`100%`).
     - Strictly clamp `zoom_factor` to **`[0.50f, 2.00f]`** (`50%` min zoom-out, `200%` max zoom-in).
     - Pressing **`R`** or **`Home`** smoothly resets zoom to `100%` (`1.0f`) and centers the active floor.
   - Accurate `camera_world_to_screen()` and `camera_screen_to_world()` handling `sapp_dpi_scale()`.
4. **Play / Plan Mode Floor Selector HUD (`src/render_hud.h`, `src/render_hud.c`)**:
   - Pure Sokol (`sokol_gl` + `sokol_fontstash`) bottom-left selector bar with **`B`**, **`1F`**, **`2F`**, **`3F`** buttons.
   - Highlights active floor, marks the player's current floor with a Dracula Yellow dot, consumes clicks cleanly, and syncs with hotkeys `1`/`2`/`3`/`4`.
   - Displays a minimal non-intrusive Plan Mode banner when Plan Mode is active (`PLAN MODE [PAUSED] — Click: Add | Drag: Move | Right-Click: Delete | Space: Go | C: Clear | P: Exit`).

#### Milestone 3 Verification Gate
- Launch app: starts in Play Mode at `100%` comfortable zoom on `1F`.
- Left-click drag pans smoothly; mouse wheel zooms smoothly centered on cursor and clamps cleanly at `50%` min and `200%` max (`R` resets to `100%`).
- All 4 floors (`B`, `1F`, `2F`, `3F`) switch instantaneously via HUD click or `1–4`.
- Pure black canvas, crisp single-line white outlines, smooth curved walls & curved radial stairs (no stair arrows!), red/black striped shutter barriers, legible room labels, white doors cleanly visible.

---

### Milestone 4: Debug Mode Map Editor, Door Properties Panel, Modified State & Unsaved Changes Close Prompt

#### Objective
Complete the full Dracula-themed ImGui dev tooling in Debug Mode: interactive door picking, Door Properties panel (White/Red/Blue using exact canonical shades), Modified indicator, atomic binary Save (`Ctrl+S`), Revert, Floor Selector sync, zoom readout, and the Unsaved Changes close prompt.

#### Exact Implementation Requirements
1. **Door Picking vs Panning (`src/debug_ui.c` + `src/main.c`)**:
   - In Debug Mode, when `!igGetIO()->WantCaptureMouse`:
     - Hovering computes screen-space point-to-segment distance against editable `IrDoor` entries on `active_floor` (pick radius `12.0f * dpi_scale` px). Striped `IrShutter` barriers are **never** pickable.
     - Left-mouse press + release with total pointer travel `<= 5.0f` px selects the hovered door (or clears selection on empty space).
     - Left-mouse press + drag with travel `> 5.0f` px pans the map smoothly without accidentally changing door selection!
2. **Dracula ImGui Layout (Debug Mode)**:
   - **Top-Right FPS Overlay**: Dracula Green (`#50FA7B`), borderless, always visible in Debug Mode.
   - **Map Editor Window**:
     - Floor selector buttons `B | 1F | 2F | 3F` (synchronized with `state.active_floor`) + current Zoom readout (`50%`–`200%`) + `Reset 100%` button.
     - File status pill: **`SAVED`** (Dracula Green) or **`* MODIFIED`** (Dracula Orange `#FFB86C`).
     - **`Save (Ctrl+S)`** button (calls `ir_map_save()`, shows 2.5s Dracula Green `"Saved"` toast) and **`Revert`** button.
     - **Door List** (filterable list of editable doors on `active_floor`, synced with map clicks).
     - **Door Properties Panel**:
       - Displays Door ID, Floor, Name, Coordinates, Passability (`Passable` vs `Blocked (Impassable)`), and **White / Red / Blue** selector buttons with exact shared color swatches (`IR_COLOR_WHITE`, `IR_COLOR_RED`, `IR_COLOR_BLUE`).
       - Changing a door's color immediately updates `map.doors[id].color`, recomputes `map.modified` against the last-saved snapshot (so White -> Red -> White cleanly clears `modified`), updates window title via `sapp_set_window_title()`, and re-validates any active Plan Mode route!
     - **Debug Overlays Section** (checkboxes, all off by default):
       - Show Collision Walls, Railings & Shutters
       - Show NavMesh Triangles & Door/Stair/Elevator/Ladder Portals
       - Show Pathfinding Raw Polyline vs Smoothed Spline
       - Show Player Collision Circle & Lookahead Point
3. **Unsaved Changes Modal (`show_quit_modal`)**:
   - Intercepts `SAPP_EVENTTYPE_QUIT_REQUESTED` via `sapp_cancel_quit()` whenever `state.map.modified == true` (from ANY mode!).
   - Centered Dracula ImGui modal: **Save & Quit**, **Discard & Quit**, **Cancel**.

#### Milestone 4 Verification Gate
- Toggle Debug Mode (`F1`): Dracula theme matches palette; FPS counter is Dracula Green at top-right.
- Left-click selects editable doors; left-drag pans smoothly; mouse wheel zooms `50%–200%`; striped shutters cannot be selected/edited.
- Changing door colors updates map immediately using exact shared shades, toggles `[Modified]` accurately, persists across restart via binary `data/care_center.irmap`, and triggers the Unsaved Changes modal when closing with edits.

---

### Milestone 5: Player Movement (WASD), Collision (Walls, Railings, Shutters, Red Doors) & Multi-Floor Transitions

#### Objective
Implement the **Dracula Yellow (`#F1FA8C`) player arrow**, crisp WASD/Arrow manual movement in Play Mode, rock-solid sliding collision against walls, stair railings, **striped shutter barriers**, and **Red doors** (passing freely through White and Blue doors), and seamless multi-floor transitions via **stairs, elevators, and ladders** with automatic floor-following.

#### Exact Implementation Requirements
1. **Player State (`src/player.h`, `src/player.c`)**:
   - `float x, y;` (world coordinates), `uint8_t floor_id;`, `float heading;`, `float vx, vy;`, `float radius;` (tuned to ~35–40% of standard doorway width), `float transition_cooldown;` (hysteresis preventing immediate bounce-back after changing floors).
2. **Collision Resolution (`src/collision.h`, `src/collision.c`)**:
   - Fixed timestep `DT = 1.0f / 120.0f` with swept sub-stepping (if displacement `> 0.25f * radius`, sub-step so tunneling is mathematically impossible).
   - Iterative circle-vs-segment resolution (4 solver iterations per sub-step) against:
     1. All `IrWall` segments on `player.floor_id` (`OUTLINE_WALL` + straight & curved `STAIR_RAILING` segments).
     2. All `IrShutter` segments on `player.floor_id` (**always solid / impassable!**).
     3. All `IrDoor` segments on `player.floor_id` where `door.color == DOOR_RED`.
     - Doors with `DOOR_WHITE` or `DOOR_BLUE` are **skipped** (completely passable).
   - Tangential velocity preservation for buttery-smooth sliding along straight and curved walls/railings.
3. **Stair, Elevator & Ladder Floor Transitions**:
   - **Cross-Floor Stairs (`IrStair` with `IS_FLOOR_TRANSITION`)**:
     - Supports both `STAIR_STRAIGHT` (normalized flight progress `t >= 0.85f` along flight toward exit edge) and `STAIR_CURVED_ARC` (angular progress along arc `t >= 0.85f` within `[arc_inner_r, arc_outer_r]`).
     - Moves player to `target_floor_id` at `(exit_x, exit_y)` facing `(exit_dir_x, exit_dir_y)`.
   - **Elevators & Floor-Connecting Ladders (`IrPortal`)**:
     - When `transition_cooldown <= 0` and player enters the anchored portal zone (`dist(player, portal) <= portal.radius`), smoothly transitions player to `target_floor_id` at `(portal.exit_x, portal.exit_y)` with hysteresis so the player must step out before re-triggering.
   - **Auto-Follow Floor**: Every floor transition automatically updates `state.active_floor = player.floor_id` (while still allowing manual `B/1F/2F/3F` inspection anytime).
4. **Dracula Yellow Arrow Rendering (`src/render_map.c`)**:
   - Crisp filled vector arrow/chevron in `DRACULA_YELLOW` (`#F1FA8C`) with thin `#000000` outer stroke, pointing along `player.heading`, drawn on `player.floor_id`.

#### Milestone 5 Verification Gate
- `ctest` passes `test_collision`:
  - Player cannot penetrate walls, curved walls, stair railings, **striped shutter barriers**, or `DOOR_RED`.
  - Player passes freely through `DOOR_WHITE` and `DOOR_BLUE`.
  - Every cross-floor stair (straight & curved), elevator, and ladder transitions cleanly to its paired floor without bounce-back.
- Manual test in Play Mode: WASD/Arrows smoothly move the Dracula Yellow arrow around all 4 floors (`B ↔ 1F ↔ 2F ↔ 3F`) with auto-following floor views, blocked by shutters and Red doors.

---

### Milestone 6: Plan Mode, Multi-Floor Pathfinding (A* + Funnel) & Smooth Turning-Circle Navigation

#### Objective
Implement **Plan Mode** (pausing gameplay to click, drag, delete, and clear numbered Dracula waypoints across any floor), multi-floor NavMesh A* + SSFA Funnel pathfinding respecting Red doors and striped shutters, collision-safe corner-fillet route smoothing, and human-like turning-circle navigation triggered by **`Space`**.

#### Exact Implementation Requirements
1. **Multi-Floor A* + Simple Stupid Funnel Algorithm (`src/nav.h`, `src/nav.c`)**:
   - **Point-in-NavMesh Lookup**: Barycentric triangle lookup on `floor_id` with nearest-walkable fallback clamped inside walkable space by `player.radius`.
   - **Multi-Floor A***:
     - Searches across the precompiled `IrNavTri` graph spanning all 4 floors (`B`, `1F`, `2F`, `3F`).
     - Edge passability check (O(1)):
       - `EDGE_OPEN`: always passable.
       - `EDGE_DOOR`: passable **iff** `map.doors[edge_ref].color != DOOR_RED`.
       - `EDGE_STAIR_PORTAL` / `EDGE_VERTICAL_PORTAL`: passable with `travel_cost`.
       - Walls, railings, and striped shutter barriers have `neighbor == -1` (permanently impassable).
     - Zero heap allocations: pre-allocated static buffers sized to `MAX_NAV_TRIS` (e.g., 8192 triangles) with binary min-heap and generation-counter visited array.
     - Returns `NAV_RESULT_UNREACHABLE` if blocked by Red doors/shutters (Plan Mode shows Dracula Red warning & dashed red segment).
   - **Per-Floor Funnel String-Pulling (SSFA)**:
     - Splits triangle corridor at every `EDGE_STAIR_PORTAL` / `EDGE_VERTICAL_PORTAL` and runs SSFA with clearance inset (`player.radius * 1.15f`).
2. **Smooth Turning-Circle Curve Generation (`src/nav.c`)**:
   - Replaces interior polyline corners with tangent circular fillet arcs of desired turning radius `R_turn` (`~2.2 * player.radius`), clamped against adjacent segment lengths so arcs never overlap.
   - **Collision Safety Verification**: Checks every sampled arc point against all walls, curved walls, stair railings, striped shutters, and Red doors (`dist >= player.radius * 1.02f`), binary-search shrinking `R_turn` for any tight corner until 100% collision-free!
3. **Human-Like Kinematic Pure-Pursuit Follower (`src/player.c`)**:
   - Triggered by **`Space`** when valid waypoints exist; any WASD/Arrow input immediately cancels auto-nav and restores manual control.
   - Pure-Pursuit steering with lookahead `L = clamp(speed * 0.35f, 1.5f * radius, 3.5f * radius)`, bounded angular velocity `omega_max` (realistic human turning circle), and curvature-based speed modulation `v_target = v_max / (1.0f + k_curv * |kappa|)`.
   - Runs `collision_resolve()` every physics tick as a safety net.
   - Traverses stairs, elevators, and ladders smoothly onto destination floors with auto-following `active_floor`, flowing smoothly through intermediate waypoints and decelerating to a clean stop at the final waypoint.
4. **Plan Mode UX (`src/plan_mode.h`, `src/plan_mode.c`)**:
   - Press **`P`** in Play Mode to toggle Plan Mode (pauses simulation).
   - **Left-click** (`<= 5px`) walkable area on `active_floor`: append numbered waypoint (`1..N`, max 32).
   - **Left-drag** starting on an existing waypoint handle: move it live with instant route update.
   - **Left-drag** (`> 5px`) starting off a waypoint handle: pan camera smoothly; **Mouse wheel**: zoom `50%–200%`.
   - **Right-click** waypoint (or `Backspace`): delete & renumber remaining waypoints.
   - **`C`**: clear all waypoints.
   - **`Space`**: exit Plan Mode, unpause, and start smooth navigation!
   - **Visual Styling**:
     - Smooth route spline in `DRACULA_CYAN`; floor-transition badges (`▲ 2F`, `▼ B`, `⇅ 3F`) in `DRACULA_ORANGE` at stair/elevator/ladder transitions.
     - Numbered waypoint circles cycling Dracula palette (`CYAN -> GREEN -> ORANGE -> PINK -> PURPLE`) with dark `#000000` border and bold centered numbers via `sokol_fontstash`.
     - Per-floor waypoint count badges on the `B/1F/2F/3F` HUD buttons (e.g., `2F (2)`).

#### Milestone 6 Verification Gate
- `ctest` passes `test_nav` (with ASan/UBSan enabled):
  - Multi-floor pathfinding succeeds across all 4 floors (`B <-> 1F <-> 2F <-> 3F`) via stairs, elevators, and ladders.
  - Striped shutter barriers are NEVER crossed; Red doors force rerouting or cleanly return `NAV_RESULT_UNREACHABLE`.
  - Every point on the smoothed turning-circle curve has `>= player.radius` clearance from all obstacles.
  - Zero leaks / zero ASan/UBSan errors across 1,000 randomized multi-floor queries.
- Manual End-to-End Verification:
  - Play Mode (`100%` zoom, WASD movement, left-drag pan, wheel zoom `50%–200%`) -> `P` for Plan Mode -> place multi-floor waypoints across `B`, `1F`, `2F`, `3F` -> drag/delete waypoints -> press `Space` -> watch Dracula Yellow arrow smoothly navigate corners with human turning circle across stairs/elevators/ladders, passing through White/Blue doors while respecting Red doors and striped shutters!

---

## Verification Plan Summary

### Automated Verification Commands (Run After Every Milestone)
```bash
# 1. Strict Debug + ASan/UBSan Build & Unit Tests (0 warnings allowed)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DIR_ENABLE_ASAN=ON
cmake --build build
ctest --test-dir build --output-on-failure

# 2. Binary Map Compilation, Anchor Alignment & Visual Proportion Audit (Milestones 2+)
python3 tools/compile_map.py
python3 tools/inspect_irmap.py data/care_center.irmap
python3 tools/verify_overlay.py

# 3. Release Performance Build Check
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

### Code Review Checklist (Used Between Every Milestone)
When auditing DeepSeek v4.1 Flash's work after each milestone, I will verify:
1. **Strict Compiler Hygiene**: Zero warnings under `-Wall -Wextra -Werror -Wpedantic`, zero ASan/UBSan errors, 2-space indentation, zero stray debug prints.
2. **Newest Sokol Compliance**: Proper `simgui_flush()` + `simgui_draw()`, `sfons_flush()`, `sg_begin_pass()`, 4x MSAA, zero deprecated calls, zero map images loaded at runtime.
3. **Visual Fidelity**: `build/audit/overlay_{B,1F,2F,3F}.png` confirms exact Care Center Insanity scale/proportions, smooth curved walls & curved radial stairs (no arrows), single white outlines, exact shared color constants (`IR_COLOR_WHITE`, `IR_COLOR_RED`, `IR_COLOR_BLUE`), red/black striped shutter barriers, anchored elevators/ladders, and full Dracula palette in Debug Mode.
4. **Controls & Camera**: Left-click drag pan (without conflicting with clicks), mouse-wheel cursor zoom strictly clamped `50%`–`200%` with comfortable `100%` default, WASD-only manual Play movement, paused Plan Mode with editable numbered Dracula waypoints, `Space` smooth turning-circle navigation.
5. **Zero Shortcuts**: Real binary CRC32 + atomic save, real fixed-timestep circle-vs-segment collision, real multi-floor NavMesh A* + SSFA funnel + collision-verified turning-circle smoothing, real `sapp_cancel_quit()` unsaved-changes modal.
