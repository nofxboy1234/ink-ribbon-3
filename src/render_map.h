#ifndef IR_RENDER_MAP_H
#define IR_RENDER_MAP_H

#include <stdint.h>

#include "camera.h"
#include "fontstash.h"
#include "map_types.h"

/* Warm the fontstash glyph cache so frame() performs no heap allocation. */
void render_map_prewarm_font(FONScontext* fons, int font_id);

/* Draw the active floor's vector map and centered room labels. */
void render_map_draw(const IrMap* map, uint32_t floor_id, const IrCamera* camera,
                     FONScontext* fons, int font_id);

#endif
