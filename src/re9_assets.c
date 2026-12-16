#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_gl.h"
#include "stb_image.h"

#include "re9_assets.h"

typedef struct Re9Tex {
  bool ready;
  sg_image image;
  sg_view view;
} Re9Tex;

typedef struct Re9AssetsState {
  bool initialized;
  sg_sampler sampler;
  sgl_pipeline alpha_pip;
  Re9Tex floors[4];
  Re9Tex player_arrow;
  Re9Tex player_glow;
  Re9Tex map_cursor;
  Re9Tex door_bar;
  Re9Tex door_bar_long;
  Re9Tex ladder;
} Re9AssetsState;

static Re9AssetsState g_re9;

static bool load_tex_candidates(Re9Tex* dst, const char* const* paths,
                                size_t count, const char* label) {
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

static void destroy_tex(Re9Tex* tex) {
  if (!tex->ready) {
    return;
  }
  sg_destroy_view(tex->view);
  sg_destroy_image(tex->image);
  tex->ready = false;
}

bool re9_assets_init(void) {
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

  static const char* const floor_paths[4][2] = {
    { "assets/re9/floors/floor_B.png", "../assets/re9/floors/floor_B.png" },
    { "assets/re9/floors/floor_1F.png", "../assets/re9/floors/floor_1F.png" },
    { "assets/re9/floors/floor_2F.png", "../assets/re9/floors/floor_2F.png" },
    { "assets/re9/floors/floor_3F.png", "../assets/re9/floors/floor_3F.png" },
  };
  static const char* const floor_labels[4] = {
    "re9-floor-B", "re9-floor-1F", "re9-floor-2F", "re9-floor-3F",
  };
  for (int i = 0; i < 4; ++i) {
    (void)load_tex_candidates(&g_re9.floors[i], floor_paths[i], 2u,
                              floor_labels[i]);
  }

  static const char* const arrow_paths[2] = {
    "assets/re9/sprites/player_arrow.png",
    "../assets/re9/sprites/player_arrow.png",
  };
  (void)load_tex_candidates(&g_re9.player_arrow, arrow_paths, 2u,
                            "re9-player-arrow");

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

  static const char* const ladder_paths[2] = {
    "assets/re9/sprites/ladder_icon.png",
    "../assets/re9/sprites/ladder_icon.png",
  };
  (void)load_tex_candidates(&g_re9.ladder, ladder_paths, 2u,
                            "re9-ladder-icon");

  g_re9.initialized = true;
  return g_re9.floors[1].ready;
}

void re9_assets_shutdown(void) {
  if (!g_re9.initialized) {
    return;
  }
  for (int i = 0; i < 4; ++i) {
    destroy_tex(&g_re9.floors[i]);
  }
  destroy_tex(&g_re9.player_arrow);
  destroy_tex(&g_re9.player_glow);
  destroy_tex(&g_re9.map_cursor);
  destroy_tex(&g_re9.door_bar);
  destroy_tex(&g_re9.door_bar_long);
  destroy_tex(&g_re9.ladder);
  sgl_destroy_pipeline(g_re9.alpha_pip);
  sg_destroy_sampler(g_re9.sampler);
  g_re9.initialized = false;
}

bool re9_assets_has_floor(uint32_t floor_id) {
  return g_re9.initialized && floor_id < 4u && g_re9.floors[floor_id].ready;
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

sg_sampler re9_assets_sampler(void) {
  return g_re9.sampler;
}

sgl_pipeline re9_assets_alpha_pipeline(void) {
  return g_re9.alpha_pip;
}
