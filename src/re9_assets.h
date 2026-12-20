#ifndef IR_RE9_ASSETS_H
#define IR_RE9_ASSETS_H

#include <stdbool.h>
#include <stdint.h>

#include "sokol_gfx.h"
#include "sokol_gl.h"

/* World-space extent of the unified Care Center floor textures (0.5x canvas px). */
#define IR_RE9_MAP_WORLD_W 1568.0f
#define IR_RE9_MAP_WORLD_H 1035.0f

bool re9_assets_init(bool custom_mode);
void re9_assets_shutdown(void);

bool re9_assets_has_floor(uint32_t floor_id);
sg_view re9_assets_floor_view(uint32_t floor_id);

bool re9_assets_has_player_arrow(void);
sg_view re9_assets_player_arrow_view(void);

bool re9_assets_has_player_glow(void);
sg_view re9_assets_player_glow_view(void);

bool re9_assets_has_map_cursor(void);
sg_view re9_assets_map_cursor_view(void);

bool re9_assets_has_door_bar(void);
sg_view re9_assets_door_bar_view(void);

bool re9_assets_has_door_bar_long(void);
sg_view re9_assets_door_bar_long_view(void);

bool re9_assets_has_ladder(void);
sg_view re9_assets_ladder_view(void);

bool re9_assets_has_weapons_atlas(void);
sg_view re9_assets_weapons_atlas_view(void);

bool re9_assets_has_hud_divider(void);
sg_view re9_assets_hud_divider_view(void);

bool re9_assets_has_hud_knife(void);
sg_view re9_assets_hud_knife_view(void);

bool re9_assets_has_hud_atlas(void);
sg_view re9_assets_hud_atlas_view(void);

/* Official per-room Care Center atlases (0=1F_0, 1=1F_1, 2=2F, 3=3F) for
   progressive map reveal (wall outlines, detailed interiors, blank silhouette masks). */
bool re9_assets_has_section_atlases(void);
sg_view re9_assets_section_line_view(uint32_t atlas_id);
sg_view re9_assets_section_fill_view(uint32_t atlas_id);
sg_view re9_assets_section_mask_view(uint32_t atlas_id);

sg_sampler re9_assets_sampler(void);
sgl_pipeline re9_assets_alpha_pipeline(void);

#endif
