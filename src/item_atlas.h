#ifndef IR_ITEM_ATLAS_H
#define IR_ITEM_ATLAS_H

#include <stdbool.h>
#include <stdint.h>

#include "cimgui.h"
#include "sokol_gfx.h"
#include "sokol_gl.h"

struct IrItemDef;

/* Load the item icon atlas once at startup and create GPU resources.
   Original mode loads assets/re9/sprites/ui0110_items.png (or items_atlas.png
   fallback); custom mode loads assets/icons/custom_items_atlas.png only. */
bool item_atlas_init(bool custom_mode);
void item_atlas_shutdown(void);

/* Resolve icon UVs for def_id: custom atlas UVs in custom mode, or def's
   original atlas UVs in original mode. Returns false when no icon is available
   (e.g. custom mode item without a custom icon). */
bool item_atlas_get_uv(uint16_t def_id, const struct IrItemDef* def,
                       float* u0, float* v0, float* u1, float* v1);

bool item_atlas_ready(void);
sg_view item_atlas_view(void);
sg_sampler item_atlas_sampler(void);
sgl_pipeline item_atlas_sgl_pipeline(void);
ImTextureRef item_atlas_imtexture_ref(void);

#endif
