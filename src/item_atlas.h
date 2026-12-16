#ifndef IR_ITEM_ATLAS_H
#define IR_ITEM_ATLAS_H

#include <stdbool.h>

#include "cimgui.h"
#include "sokol_gfx.h"
#include "sokol_gl.h"

/* Load assets/icons/items_atlas.png once at startup and create GPU resources. */
bool item_atlas_init(void);
void item_atlas_shutdown(void);

bool item_atlas_ready(void);
sg_view item_atlas_view(void);
sg_sampler item_atlas_sampler(void);
sgl_pipeline item_atlas_sgl_pipeline(void);
ImTextureRef item_atlas_imtexture_ref(void);

#endif
