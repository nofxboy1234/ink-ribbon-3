#ifndef IR_APP_STATE_H
#define IR_APP_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "map_types.h"

/* Fixed-step simulation contract: 120 Hz with a 50 ms frame-time clamp. */
#define IR_FIXED_DT (1.0f / 120.0f)
#define IR_MAX_FRAME_DT 0.05f
#define IR_MAX_SIM_STEPS 8

typedef enum IrMode {
  IR_MODE_PLAY = 0,
  IR_MODE_DEBUG = 1
} IrMode;

/*
  Central application state. Zero heap allocations are made by the frame loop;
  all persistent data lives in this static struct or in module-owned statics.
*/
typedef struct AppState {
  IrMode mode;

  bool map_loaded;
  bool map_modified;
  bool show_quit_modal;

  IrMap map;
  uint32_t active_floor;
  IrCamera camera;

  bool imgui_wants_mouse;
  bool imgui_wants_keyboard;

  float fps;
  float frame_ms;

  float sim_accumulator;
  double sim_time;
  uint64_t sim_tick;

  float dpi_scale;
} AppState;

#endif
