#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "stb_image.h"

#include "re9_assets.h"
#include "re9_map_sections.h"

typedef struct Re9Tex {
  bool ready;
  sg_image image;
  sg_view view;
} Re9Tex;

typedef struct Re9AssetsState {
  bool initialized;
  sg_sampler sampler;
  sgl_pipeline alpha_pip;
  Re9Tex floors[3];
  Re9Tex player_arrow;
  Re9Tex player_glow;
  Re9Tex map_cursor;
  Re9Tex door_bar;
  Re9Tex door_bar_long;
  Re9Tex ladder;
  Re9Tex weapons_atlas;
  Re9Tex hud_divider;
  Re9Tex hud_knife;
  Re9Tex hud_atlas;
  Re9Tex section_line[IR_RE9_MAP_ATLAS_COUNT];
  Re9Tex section_fill[IR_RE9_MAP_ATLAS_COUNT];
  Re9Tex section_mask[IR_RE9_MAP_ATLAS_COUNT];
  bool sections_ready;
} Re9AssetsState;

static Re9AssetsState g_re9;

static bool load_tex_candidates_ex(Re9Tex* dst, const char* const* paths,
                                   size_t count, bool alpha_mask_white,
                                   const char* label) {
  int w = 0;
  int h = 0;
  int comp = 0;
  unsigned char* pixels = NULL;
  for (size_t i = 0; i < count; ++i) {
    pixels = stbi_load(paths[i], &w, &h, &comp, 4);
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

  if (alpha_mask_white) {
    const size_t pixel_count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < pixel_count; ++i) {
      unsigned char* px = pixels + i * 4u;
      px[0] = 255u;
      px[1] = 255u;
      px[2] = 255u;
    }
  }

  dst->image = sg_make_image(&(sg_image_desc){
    .width = w,
    .height = h,
    .pixel_format = SG_PIXELFORMAT_RGBA8,
    .data = {
      .ptr = pixels,
      .size = (size_t)w * (size_t)h * 4u,
    },
    .label = label,
  });
  stbi_image_free(pixels);

  if (sg_query_image_state(dst->image) != SG_RESOURCESTATE_VALID) {
    return false;
  }
  dst->view = sg_make_view(&(sg_view_desc){
    .texture.image = dst->image,
    .label = label,
  });
  dst->ready = true;
  return true;
}

static bool load_tex_candidates(Re9Tex* dst, const char* const* paths,
                                size_t count, const char* label) {
  return load_tex_candidates_ex(dst, paths, count, false, label);
}

static bool load_tex_pair_with_mask(Re9Tex* dst_color, Re9Tex* dst_mask,
                                    const char* const* paths, size_t count,
                                    const char* color_label,
                                    const char* mask_label) {
  int w = 0;
  int h = 0;
  int comp = 0;
  unsigned char* pixels = NULL;
  for (size_t i = 0; i < count; ++i) {
    pixels = stbi_load(paths[i], &w, &h, &comp, 4);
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

  const size_t byte_size = (size_t)w * (size_t)h * 4u;
  dst_color->image = sg_make_image(&(sg_image_desc){
    .width = w,
    .height = h,
    .pixel_format = SG_PIXELFORMAT_RGBA8,
    .data = {
      .ptr = pixels,
      .size = byte_size,
    },
    .label = color_label,
  });

  /* Overwrite RGB -> 255 in-place while keeping exact interior alpha mask
     so unvisited mapped rooms render with a smooth uniform blank fill. */
  const size_t pixel_count = (size_t)w * (size_t)h;
  for (size_t i = 0; i < pixel_count; ++i) {
    unsigned char* px = pixels + i * 4u;
    px[0] = 255u;
    px[1] = 255u;
    px[2] = 255u;
  }

  dst_mask->image = sg_make_image(&(sg_image_desc){
    .width = w,
    .height = h,
    .pixel_format = SG_PIXELFORMAT_RGBA8,
    .data = {
      .ptr = pixels,
      .size = byte_size,
    },
    .label = mask_label,
  });
  stbi_image_free(pixels);

  if (sg_query_image_state(dst_color->image) != SG_RESOURCESTATE_VALID ||
      sg_query_image_state(dst_mask->image) != SG_RESOURCESTATE_VALID) {
    if (sg_query_image_state(dst_color->image) == SG_RESOURCESTATE_VALID) {
      sg_destroy_image(dst_color->image);
    }
    if (sg_query_image_state(dst_mask->image) == SG_RESOURCESTATE_VALID) {
      sg_destroy_image(dst_mask->image);
    }
    return false;
  }
  dst_color->view = sg_make_view(&(sg_view_desc){
    .texture.image = dst_color->image,
    .label = color_label,
  });
  dst_mask->view = sg_make_view(&(sg_view_desc){
    .texture.image = dst_mask->image,
    .label = mask_label,
  });
  dst_color->ready = true;
  dst_mask->ready = true;
  return true;
}

static void destroy_tex(Re9Tex* tex) {
  if (!tex->ready) {
    return;
  }
  sg_destroy_view(tex->view);
  sg_destroy_image(tex->image);
  tex->ready = false;
}

bool re9_assets_init(bool custom_mode) {
  if (g_re9.initialized) {
    return true;
  }

  g_re9.sampler = sg_make_sampler(&(sg_sampler_desc){
    .min_filter = SG_FILTER_LINEAR,
    .mag_filter = SG_FILTER_LINEAR,
    .wrap_u = SG_WRAP_CLAMP_TO_EDGE,
    .wrap_v = SG_WRAP_CLAMP_TO_EDGE,
    .label = "re9-linear-sampler",
  });
  g_re9.alpha_pip = sgl_make_pipeline(&(sg_pipeline_desc){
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
    .label = "re9-alpha-sgl-pip",
  });

  if (!custom_mode) {
    static const char* const floor_paths[3][2] = {
      { "assets/re9/floors/floor_1F.png", "../assets/re9/floors/floor_1F.png" },
      { "assets/re9/floors/floor_2F.png", "../assets/re9/floors/floor_2F.png" },
      { "assets/re9/floors/floor_3F.png", "../assets/re9/floors/floor_3F.png" },
    };
    static const char* const floor_labels[3] = {
      "re9-floor-1F", "re9-floor-2F", "re9-floor-3F",
    };
    for (int i = 0; i < 3; ++i) {
      (void)load_tex_candidates(&g_re9.floors[i], floor_paths[i], 2u,
                                floor_labels[i]);
    }
  }

  static const char* const arrow_paths[2] = {
    "assets/re9/sprites/player_arrow.png",
    "../assets/re9/sprites/player_arrow.png",
  };
  static const char* const custom_arrow_paths[2] = {
    "assets/icons/custom_player_arrow.png",
    "../assets/icons/custom_player_arrow.png",
  };
  if (custom_mode) {
    (void)load_tex_candidates(&g_re9.player_arrow, custom_arrow_paths, 2u,
                              "custom-player-arrow");
  } else {
    (void)load_tex_candidates(&g_re9.player_arrow, arrow_paths, 2u,
                              "re9-player-arrow");
  }

  static const char* const glow_paths[2] = {
    "assets/re9/sprites/player_point_glow.png",
    "../assets/re9/sprites/player_point_glow.png",
  };
  (void)load_tex_candidates(&g_re9.player_glow, glow_paths, 2u,
                            "re9-player-point-glow");

  static const char* const cursor_paths[2] = {
    "assets/re9/sprites/map_cursor.png",
    "../assets/re9/sprites/map_cursor.png",
  };
  (void)load_tex_candidates(&g_re9.map_cursor, cursor_paths, 2u,
                            "re9-map-cursor");

  if (!custom_mode) {
    static const char* const door_bar_paths[2] = {
      "assets/re9/sprites/door_bar.png",
      "../assets/re9/sprites/door_bar.png",
    };
    (void)load_tex_candidates(&g_re9.door_bar, door_bar_paths, 2u,
                              "re9-door-bar");

    static const char* const door_bar_long_paths[2] = {
      "assets/re9/sprites/door_bar_long.png",
      "../assets/re9/sprites/door_bar_long.png",
    };
    (void)load_tex_candidates(&g_re9.door_bar_long, door_bar_long_paths, 2u,
                              "re9-door-bar-long");
  }

  static const char* const ladder_paths[2] = {
    "assets/re9/sprites/ladder_icon.png",
    "../assets/re9/sprites/ladder_icon.png",
  };
  (void)load_tex_candidates(&g_re9.ladder, ladder_paths, 2u,
                            "re9-ladder-icon");

  static const char* const weapons_paths[2] = {
    "assets/re9/sprites/ui0100_weapons.png",
    "../assets/re9/sprites/ui0100_weapons.png",
  };
  (void)load_tex_candidates(&g_re9.weapons_atlas, weapons_paths, 2u,
                            "re9-weapons-atlas");

  static const char* const divider_paths[2] = {
    "assets/re9/sprites/hud_weapon_divider.png",
    "../assets/re9/sprites/hud_weapon_divider.png",
  };
  (void)load_tex_candidates_ex(&g_re9.hud_divider, divider_paths, 2u, true,
                               "re9-hud-weapon-divider");

  static const char* const knife_paths[2] = {
    "assets/re9/sprites/hud_knife_kotetsu.png",
    "../assets/re9/sprites/hud_knife_kotetsu.png",
  };
  (void)load_tex_candidates(&g_re9.hud_knife, knife_paths, 2u,
                            "re9-hud-knife-kotetsu");

  static const char* const hud_atlas_paths[2] = {
    "assets/re9/sprites/ui2020_hud.png",
    "../assets/re9/sprites/ui2020_hud.png",
  };
  (void)load_tex_candidates(&g_re9.hud_atlas, hud_atlas_paths, 2u,
                            "re9-hud-ui2020-atlas");

  if (!custom_mode) {
    static const char* const kLinePaths[IR_RE9_MAP_ATLAS_COUNT][2] = {
      { "assets/re9/raw_textures/ui2500_m030_001_0_0_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_001_0_0_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_001_1_0_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_001_1_0_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_002_0_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_002_0_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_003_0_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_003_0_iam.png" },
    };
    static const char* const kFillPaths[IR_RE9_MAP_ATLAS_COUNT][2] = {
      { "assets/re9/raw_textures/ui2500_m030_001_0_1_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_001_0_1_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_001_1_1_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_001_1_1_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_002_1_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_002_1_iam.png" },
      { "assets/re9/raw_textures/ui2500_m030_003_1_iam.png",
        "../assets/re9/raw_textures/ui2500_m030_003_1_iam.png" },
    };
    static const char* const kLineLabels[IR_RE9_MAP_ATLAS_COUNT] = {
      "re9-sec-line-1F-0", "re9-sec-line-1F-1",
      "re9-sec-line-2F", "re9-sec-line-3F"
    };
    static const char* const kFillLabels[IR_RE9_MAP_ATLAS_COUNT] = {
      "re9-sec-fill-1F-0", "re9-sec-fill-1F-1",
      "re9-sec-fill-2F", "re9-sec-fill-3F"
    };
    static const char* const kMaskLabels[IR_RE9_MAP_ATLAS_COUNT] = {
      "re9-sec-mask-1F-0", "re9-sec-mask-1F-1",
      "re9-sec-mask-2F", "re9-sec-mask-3F"
    };
    bool all_sec_ok = true;
    for (uint32_t i = 0u; i < IR_RE9_MAP_ATLAS_COUNT; ++i) {
      if (!load_tex_candidates(&g_re9.section_line[i], kLinePaths[i], 2u,
                               kLineLabels[i])) {
        all_sec_ok = false;
      }
      if (!load_tex_pair_with_mask(&g_re9.section_fill[i], &g_re9.section_mask[i],
                                   kFillPaths[i], 2u,
                                   kFillLabels[i], kMaskLabels[i])) {
        all_sec_ok = false;
      }
    }
    g_re9.sections_ready = all_sec_ok;
  } else {
    g_re9.sections_ready = false;
  }

  g_re9.initialized = true;
  if (custom_mode) {
    return g_re9.player_arrow.ready;
  }
  return g_re9.floors[0].ready;
}

void re9_assets_shutdown(void) {
  if (!g_re9.initialized) {
    return;
  }
  for (int i = 0; i < 3; ++i) {
    destroy_tex(&g_re9.floors[i]);
  }
  destroy_tex(&g_re9.player_arrow);
  destroy_tex(&g_re9.player_glow);
  destroy_tex(&g_re9.map_cursor);
  destroy_tex(&g_re9.door_bar);
  destroy_tex(&g_re9.door_bar_long);
  destroy_tex(&g_re9.ladder);
  destroy_tex(&g_re9.weapons_atlas);
  destroy_tex(&g_re9.hud_divider);
  destroy_tex(&g_re9.hud_knife);
  destroy_tex(&g_re9.hud_atlas);
  for (uint32_t i = 0u; i < IR_RE9_MAP_ATLAS_COUNT; ++i) {
    destroy_tex(&g_re9.section_line[i]);
    destroy_tex(&g_re9.section_fill[i]);
    destroy_tex(&g_re9.section_mask[i]);
  }
  g_re9.sections_ready = false;
  sgl_destroy_pipeline(g_re9.alpha_pip);
  sg_destroy_sampler(g_re9.sampler);
  g_re9.initialized = false;
}

bool re9_assets_has_floor(uint32_t floor_id) {
  return g_re9.initialized && floor_id < 3u && g_re9.floors[floor_id].ready;
}

sg_view re9_assets_floor_view(uint32_t floor_id) {
  return g_re9.floors[floor_id].view;
}

bool re9_assets_has_player_arrow(void) {
  return g_re9.initialized && g_re9.player_arrow.ready;
}

sg_view re9_assets_player_arrow_view(void) {
  return g_re9.player_arrow.view;
}

bool re9_assets_has_player_glow(void) {
  return g_re9.initialized && g_re9.player_glow.ready;
}

sg_view re9_assets_player_glow_view(void) {
  return g_re9.player_glow.view;
}

bool re9_assets_has_map_cursor(void) {
  return g_re9.initialized && g_re9.map_cursor.ready;
}

sg_view re9_assets_map_cursor_view(void) {
  return g_re9.map_cursor.view;
}

bool re9_assets_has_door_bar(void) {
  return g_re9.initialized && g_re9.door_bar.ready;
}

sg_view re9_assets_door_bar_view(void) {
  return g_re9.door_bar.view;
}

bool re9_assets_has_door_bar_long(void) {
  return g_re9.initialized && g_re9.door_bar_long.ready;
}

sg_view re9_assets_door_bar_long_view(void) {
  return g_re9.door_bar_long.view;
}

bool re9_assets_has_ladder(void) {
  return g_re9.initialized && g_re9.ladder.ready;
}

sg_view re9_assets_ladder_view(void) {
  return g_re9.ladder.view;
}

bool re9_assets_has_weapons_atlas(void) {
  return g_re9.initialized && g_re9.weapons_atlas.ready;
}

sg_view re9_assets_weapons_atlas_view(void) {
  return g_re9.weapons_atlas.view;
}

bool re9_assets_has_hud_divider(void) {
  return g_re9.initialized && g_re9.hud_divider.ready;
}

sg_view re9_assets_hud_divider_view(void) {
  return g_re9.hud_divider.view;
}

bool re9_assets_has_hud_knife(void) {
  return g_re9.initialized && g_re9.hud_knife.ready;
}

sg_view re9_assets_hud_knife_view(void) {
  return g_re9.hud_knife.view;
}

bool re9_assets_has_hud_atlas(void) {
  return g_re9.initialized && g_re9.hud_atlas.ready;
}

sg_view re9_assets_hud_atlas_view(void) {
  return g_re9.hud_atlas.view;
}

bool re9_assets_has_section_atlases(void) {
  return g_re9.initialized && g_re9.sections_ready;
}

sg_view re9_assets_section_line_view(uint32_t atlas_id) {
  return g_re9.section_line[atlas_id].view;
}

sg_view re9_assets_section_fill_view(uint32_t atlas_id) {
  return g_re9.section_fill[atlas_id].view;
}

sg_view re9_assets_section_mask_view(uint32_t atlas_id) {
  return g_re9.section_mask[atlas_id].view;
}

sg_sampler re9_assets_sampler(void) {
  return g_re9.sampler;
}

sgl_pipeline re9_assets_alpha_pipeline(void) {
  return g_re9.alpha_pip;
}
