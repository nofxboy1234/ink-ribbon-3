#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"
#include "sokol_time.h"
#include "sokol_gl.h"
#include "fontstash.h"
#include "sokol_fontstash.h"
#include "sokol_imgui.h"

#include "app_state.h"
#include "debug_ui.h"
#include "theme.h"

static AppState g_state;
static FONScontext* g_fons = NULL;
static int g_ui_font = FONS_INVALID;

static void fixed_step(AppState* state) {
  /* Gameplay systems arrive in later milestones; this advances the 120 Hz clock. */
  state->sim_time += (double)IR_FIXED_DT;
  state->sim_tick += 1;
}

static void update_frame_stats(AppState* state, double frame_duration) {
  state->frame_ms = (float)(frame_duration * 1000.0);
  if (frame_duration > 0.0) {
    const float instant_fps = (float)(1.0 / frame_duration);
    if (state->fps <= 0.0f) {
      state->fps = instant_fps;
    } else {
      state->fps += (instant_fps - state->fps) * 0.08f;
    }
  }
}

static void draw_screen_line(
    float x0, float y0, float x1, float y1, float thickness, IrRgba color) {
  const float dx = x1 - x0;
  const float dy = y1 - y0;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len <= 0.0f) {
    return;
  }
  const float nx = (-dy / len) * thickness * 0.5f;
  const float ny = (dx / len) * thickness * 0.5f;

  sgl_begin_quads();
  sgl_c4f(
      (float)color.r / 255.0f,
      (float)color.g / 255.0f,
      (float)color.b / 255.0f,
      (float)color.a / 255.0f);
  sgl_v2f(x0 + nx, y0 + ny);
  sgl_v2f(x1 + nx, y1 + ny);
  sgl_v2f(x1 - nx, y1 - ny);
  sgl_v2f(x0 - nx, y0 - ny);
  sgl_end();
}

/*
  Milestone 1 renderer probe: proves the sokol_gl vector path and the
  sokol_fontstash glyph path on the black canvas. It is intentionally hidden in
  Play Mode so the gate's "pure black window" requirement holds; Milestone 3
  replaces it with the real Care Center map renderer.
*/
static void draw_debug_probe(const AppState* state) {
  if (state->mode != IR_MODE_DEBUG) {
    return;
  }
  const float width = sapp_widthf();
  const float height = sapp_heightf();
  if (width <= 0.0f || height <= 0.0f) {
    return;
  }
  const float dpi = sapp_dpi_scale();

  sgl_defaults();
  sgl_viewport(0, 0, (int)width, (int)height, true);
  sgl_matrix_mode_projection();
  sgl_load_identity();
  sgl_ortho(0.0f, width, height, 0.0f, -1.0f, 1.0f);
  sgl_matrix_mode_modelview();
  sgl_load_identity();

  const float x0 = 16.0f * dpi;
  const float x1 = x0 + 260.0f * dpi;
  const float line_y = height - 46.0f * dpi;
  draw_screen_line(x0, line_y, x1, line_y, 2.0f * dpi, DRACULA_COMMENT);

  if (g_fons && g_ui_font != FONS_INVALID) {
    fonsSetFont(g_fons, g_ui_font);
    fonsSetSize(g_fons, 15.0f * dpi);
    fonsSetColor(
        g_fons,
        sfons_rgba(
            IR_COLOR_LABEL.r,
            IR_COLOR_LABEL.g,
            IR_COLOR_LABEL.b,
            IR_COLOR_LABEL.a));
    fonsSetAlign(g_fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
    fonsDrawText(
        g_fons,
        x0,
        height - 24.0f * dpi,
        "SOKOL_GL + FONTSTASH // RENDERER READY",
        NULL);
  }
}

static void init(void) {
  sg_setup(&(sg_desc){
    .environment = sglue_environment(),
    .logger.func = slog_func,
  });
  sgl_setup(&(sgl_desc_t){
    .max_vertices = 262144,
    .max_commands = 32768,
    .sample_count = sapp_sample_count(),
    .logger.func = slog_func,
  });
  simgui_setup(&(simgui_desc_t){
    .sample_count = sapp_sample_count(),
    .logger.func = slog_func,
  });

  debug_ui_apply_dracula_theme();

  g_fons = sfons_create(&(sfons_desc_t){
    .width = 1024,
    .height = 1024,
  });
  if (g_fons) {
    static const char* const candidates[] = {
      "assets/fonts/ui.ttf",
      "../assets/fonts/ui.ttf",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
      g_ui_font = fonsAddFont(g_fons, "ui", candidates[i]);
      if (g_ui_font != FONS_INVALID) {
        break;
      }
    }
  }

  stm_setup();

  g_state.mode = IR_MODE_PLAY;
  g_state.map_modified = false;
  g_state.show_quit_modal = false;
  g_state.dpi_scale = sapp_dpi_scale();
}

static void frame(void) {
  AppState* state = &g_state;
  double frame_duration = sapp_frame_duration();
  if (!(frame_duration > 0.0)) {
    frame_duration = 0.0;
  }
  update_frame_stats(state, frame_duration);
  state->dpi_scale = sapp_dpi_scale();

  float frame_dt = (float)frame_duration;
  if (frame_dt > IR_MAX_FRAME_DT) {
    frame_dt = IR_MAX_FRAME_DT;
  }

  if (state->mode == IR_MODE_PLAY) {
    state->sim_accumulator += frame_dt;
    int steps = 0;
    while (state->sim_accumulator >= IR_FIXED_DT && steps < IR_MAX_SIM_STEPS) {
      fixed_step(state);
      state->sim_accumulator -= IR_FIXED_DT;
      steps += 1;
    }
    if (state->sim_accumulator >= IR_FIXED_DT) {
      state->sim_accumulator = 0.0f; /* drop backlog after a long stall */
    }
  } else {
    state->sim_accumulator = 0.0f;
  }

  draw_debug_probe(state);
  if (g_fons) {
    sfons_flush(g_fons);
  }

  simgui_new_frame(&(simgui_frame_desc_t){
    .width = sapp_width(),
    .height = sapp_height(),
    .delta_time = frame_duration,
    .dpi_scale = state->dpi_scale,
  });
  debug_ui_build(state);
  simgui_flush();

  sg_begin_pass(&(sg_pass){
    .action = {
      .colors[0] = {
        .load_action = SG_LOADACTION_CLEAR,
        .clear_value = { 0.0f, 0.0f, 0.0f, 1.0f },
      },
    },
    .swapchain = sglue_swapchain(),
  });
  sgl_draw();
  simgui_draw();
  sg_end_pass();
  sg_commit();
}

static void cleanup(void) {
  if (g_fons) {
    sfons_destroy(g_fons);
    g_fons = NULL;
  }
  g_ui_font = FONS_INVALID;
  simgui_shutdown();
  sgl_shutdown();
  sg_shutdown();
}

static void event(const sapp_event* ev) {
  if (ev->type == SAPP_EVENTTYPE_QUIT_REQUESTED) {
    if (g_state.map_modified) {
      sapp_cancel_quit();
      g_state.show_quit_modal = true;
    }
    return;
  }

  if (ev->type == SAPP_EVENTTYPE_KEY_DOWN && !ev->key_repeat &&
      (ev->key_code == SAPP_KEYCODE_F1 || ev->key_code == SAPP_KEYCODE_GRAVE_ACCENT)) {
    g_state.mode = (g_state.mode == IR_MODE_DEBUG) ? IR_MODE_PLAY : IR_MODE_DEBUG;
  }

  simgui_handle_event(ev);
}

sapp_desc sokol_main(int argc, char* argv[]) {
  (void)argc;
  (void)argv;
  return (sapp_desc){
    .init_cb = init,
    .frame_cb = frame,
    .cleanup_cb = cleanup,
    .event_cb = event,
    .width = 1600,
    .height = 900,
    .sample_count = 4,
    .swap_interval = 1,
    .high_dpi = true,
    .window_title = "Ink Ribbon \xE2\x80\x94 Care Center",
    .logger.func = slog_func,
  };
}
