#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cimgui.h"
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "sokol_imgui.h"
#include "stb_image.h"

#include "item_atlas.h"
#include "custom_item_uvs.h"

typedef struct ItemAtlasState {
  bool ready;
  bool custom_mode;
  sg_image image;
  sg_view view;
  sg_sampler sampler;
  sgl_pipeline pip;
  uint64_t imgui_tex_id;
} ItemAtlasState;

static ItemAtlasState g_atlas;

bool item_atlas_init(bool custom_mode) {
  static const char* const original_candidates[] = {
    "assets/re9/sprites/ui0110_items.png",
    "../assets/re9/sprites/ui0110_items.png",
    "assets/icons/items_atlas.png",
    "../assets/icons/items_atlas.png",
  };
  static const char* const custom_candidates[] = {
    "assets/icons/custom_items_atlas.png",
    "../assets/icons/custom_items_atlas.png",
  };
  const char* const* candidates =
      custom_mode ? custom_candidates : original_candidates;
  const size_t candidate_count =
      custom_mode ? sizeof(custom_candidates) / sizeof(custom_candidates[0])
                  : sizeof(original_candidates) / sizeof(original_candidates[0]);
  int w = 0;
  int h = 0;
  int comp = 0;
  unsigned char* pixels = NULL;
  for (size_t i = 0; i < candidate_count; ++i) {
    pixels = stbi_load(candidates[i], &w, &h, &comp, 4);
    if (pixels != NULL) {
      break;
    }
  }
  if (pixels == NULL || w <= 0 || h <= 0) {
    if (pixels != NULL) {
      stbi_image_free(pixels);
    }
    return false;
  }

  g_atlas.image = sg_make_image(&(sg_image_desc){
    .width = w,
    .height = h,
    .pixel_format = SG_PIXELFORMAT_RGBA8,
    .data = {
      .ptr = pixels,
      .size = (size_t)w * (size_t)h * 4u,
    },
    .label = "items-atlas-image",
  });
  stbi_image_free(pixels);

  if (sg_query_image_state(g_atlas.image) != SG_RESOURCESTATE_VALID) {
    return false;
  }

  g_atlas.view = sg_make_view(&(sg_view_desc){
    .texture.image = g_atlas.image,
    .label = "items-atlas-view",
  });
  g_atlas.sampler = sg_make_sampler(&(sg_sampler_desc){
    .min_filter = SG_FILTER_LINEAR,
    .mag_filter = SG_FILTER_LINEAR,
    .wrap_u = SG_WRAP_CLAMP_TO_EDGE,
    .wrap_v = SG_WRAP_CLAMP_TO_EDGE,
    .label = "items-atlas-sampler",
  });
  g_atlas.pip = sgl_make_pipeline(&(sg_pipeline_desc){
    .colors[0] = {
      .blend = {
        .enabled = true,
        .src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA,
        .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        .src_factor_alpha = SG_BLENDFACTOR_ONE,
        .dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
      },
    },
    .sample_count = sapp_sample_count(),
    .label = "items-atlas-sgl-pip",
  });
  g_atlas.imgui_tex_id =
      simgui_imtextureid_with_sampler(g_atlas.view, g_atlas.sampler);
  g_atlas.custom_mode = custom_mode;
  g_atlas.ready = true;
  return true;
}

bool item_atlas_get_uv(uint16_t def_id, const IrItemDef* def,
                       float* u0, float* v0, float* u1, float* v1) {
  if (u0 == NULL || v0 == NULL || u1 == NULL || v1 == NULL) {
    return false;
  }
  if (g_atlas.custom_mode) {
    if (def_id >= IR_ITEM_DEF_COUNT) {
      return false;
    }
    const IrCustomItemUv* uv = &IR_CUSTOM_ITEM_UVS[def_id];
    if (!uv->has_uv) {
      return false;
    }
    *u0 = uv->u0;
    *v0 = uv->v0;
    *u1 = uv->u1;
    *v1 = uv->v1;
    return true;
  }
  if (def == NULL) {
    return false;
  }
  *u0 = def->u0;
  *v0 = def->v0;
  *u1 = def->u1;
  *v1 = def->v1;
  return true;
}

void item_atlas_shutdown(void) {
  if (!g_atlas.ready) {
    return;
  }
  sgl_destroy_pipeline(g_atlas.pip);
  sg_destroy_sampler(g_atlas.sampler);
  sg_destroy_view(g_atlas.view);
  sg_destroy_image(g_atlas.image);
  g_atlas.ready = false;
  g_atlas.custom_mode = false;
  g_atlas.imgui_tex_id = 0u;
}

bool item_atlas_ready(void) {
  return g_atlas.ready;
}

sg_view item_atlas_view(void) {
  return g_atlas.view;
}

sg_sampler item_atlas_sampler(void) {
  return g_atlas.sampler;
}

sgl_pipeline item_atlas_sgl_pipeline(void) {
  return g_atlas.pip;
}

ImTextureRef item_atlas_imtexture_ref(void) {
  ImTextureRef ref;
  ref._TexData = NULL;
  ref._TexID = (ImTextureID)g_atlas.imgui_tex_id;
  return ref;
}
