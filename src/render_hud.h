#ifndef IR_RENDER_HUD_H
#define IR_RENDER_HUD_H

#include "app_state.h"
#include "fontstash.h"

#define IR_HUD_HIT_NONE (-1)
#define IR_HUD_HIT_BAR (-2)
#define IR_HUD_HIT_INV (-3)

/* Returns floor id 0..3 for a button, IR_HUD_HIT_BAR for the bar background,
 * or IR_HUD_HIT_NONE outside the HUD. Coordinates are logical screen points. */
int render_hud_hit_test(const IrCamera* camera, float logical_x, float logical_y);

void render_hud_draw(const AppState* state, FONScontext* fons, int font_id);

/* Hit-test and draw only the floor selector bar during Play Mode. */
bool render_hud_is_visible(const AppState* state);

#endif
