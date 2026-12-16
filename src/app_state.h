#ifndef IR_APP_STATE_H
#define IR_APP_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "inventory.h"
#include "items.h"
#include "map_types.h"
#include "nav.h"
#include "player.h"
#include "plan_mode.h"

/* Fixed-step simulation contract: 120 Hz with a 50 ms frame-time clamp. */
#define IR_FIXED_DT (1.0f / 120.0f)
#define IR_MAX_FRAME_DT 0.05f
#define IR_MAX_SIM_STEPS 8

typedef enum IrMode {
  IR_MODE_PLAY = 0,
  IR_MODE_PLAN = 1
} IrMode;

/*
  Central application state. Zero heap allocations are made by the frame loop;
  all persistent data lives in this static struct or in module-owned statics.
*/
typedef struct AppState {
  IrMode mode;
  bool debug_open;

  bool map_loaded;
  bool map_modified;
  bool show_quit_modal;

  IrMap map;
  uint32_t active_floor;
  IrCamera camera;
  char map_path[256];

  IrPlayer player;
  IrRoute route;
  IrPlanState plan;
  IrItemWorld item_world;
  IrInventory inventory;
  bool inventory_open;
  int32_t hovered_item_id;
  int32_t nearby_item_id;
  int32_t hover_label_item_id;
  float hover_label_alpha;
  int32_t floor_arrow_anim_dir;
  float floor_arrow_anim_t;

  int selected_door_id;
  int hovered_door_id;
  uint8_t saved_door_colors[IR_MAX_DOORS];
  char door_filter[128];
  float saved_toast_timer;

  bool overlay_collision;
  bool overlay_navmesh;
  bool overlay_path;
  bool overlay_player;

  float mouse_x;
  float mouse_y;
  float editor_x0;
  float editor_y0;
  float editor_x1;
  float editor_y1;
  float inv_x0;
  float inv_y0;
  float inv_x1;
  float inv_y1;

  bool imgui_wants_mouse;
  bool imgui_wants_keyboard;
  bool map_cursor_active;
  bool mouse_seen;

  float fps;
  float frame_ms;

  float sim_accumulator;
  double sim_time;
  uint64_t sim_tick;

  float dpi_scale;
} AppState;

/* Shared application actions (implemented in main.c; used by Debug Mode UI). */
void app_state_update_modified(AppState* state);
void app_state_update_window_title(AppState* state);
bool app_state_save_map(AppState* state);
void app_state_revert_map(AppState* state);
void app_state_set_door_color(AppState* state, uint32_t door_index, uint8_t color);
void app_state_select_floor(AppState* state, uint32_t floor);

#endif
