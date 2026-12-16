#ifndef IR_RENDER_MAP_H
#define IR_RENDER_MAP_H

#include <stdint.h>

#include "app_state.h"
#include "camera.h"
#include "fontstash.h"
#include "map_types.h"

/* Warm the fontstash glyph cache so frame() performs no heap allocation. */
void render_map_prewarm_font(FONScontext* fons, int font_id);

/* Pick the nearest editable door on active_floor within 12 logical px. */
int render_map_pick_door(const AppState* state, float logical_x, float logical_y);

/* Pick an uncollected map item on active_floor under the cursor. */
int32_t render_map_pick_item(const AppState* state, float logical_x,
                             float logical_y);

/* Draw the active floor's map, doors, items, room labels, and player inside the frame. */
void render_map_draw(const AppState* state, FONScontext* fons, int font_id);

/* Draw the unclipped RE9 map cursor reticle and animated item hover ribbon on top of HUD. */
void render_map_draw_overlay(const AppState* state, FONScontext* fons, int font_id);

#endif
