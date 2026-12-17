#ifndef IR_RENDER_HUD_H
#define IR_RENDER_HUD_H

#include "app_state.h"
#include "fontstash.h"

#define IR_HUD_HIT_NONE       (-1)
#define IR_HUD_HIT_BAR        (-2)
#define IR_HUD_HIT_INV        (-3)
#define IR_HUD_HIT_FLOOR_UP   (-4)
#define IR_HUD_HIT_FLOOR_DOWN (-5)
#define IR_HUD_HIT_ZOOM_IN    (-6)
#define IR_HUD_HIT_ZOOM_OUT   (-7)
#define IR_HUD_HIT_PLAN       (-8)
#define IR_HUD_HIT_DEBUG      (-9)

/* Returns floor id 0..3 for a floor diamond, IR_HUD_HIT_* for a rail/tab control,
 * or IR_HUD_HIT_NONE inside the interactive map area. Coordinates are logical points. */
int render_hud_hit_test(const IrCamera* camera, float logical_x, float logical_y);

/* Draw the subtle full-screen RE9 dotted grid behind the entire UI (fading left/right). */
void render_hud_draw_background(const AppState* state);

void render_hud_draw(const AppState* state, FONScontext* fons, int font_id);

/* Draw the official RE9 bottom-right weapon silhouette, ammo counter,
   sub-weapon knife, durability bar, and diagonal divider. */
void render_hud_draw_weapon_ammo(const AppState* state, FONScontext* fons,
                                 int ammo_font_id);

/* Draw the official RE9 quick-weapon-switch cross overlay. */
void render_hud_draw_quick_switch(const AppState* state, FONScontext* fons,
                                  int ammo_font_id);

/* True when the full RE9 HUD is visible (hidden when ImGui debug editor is open). */
bool render_hud_is_visible(const AppState* state);

#endif
