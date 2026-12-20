#ifndef IR_APP_STATE_H
#define IR_APP_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "inventory.h"
#include "items.h"
#include "map_reveal.h"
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

typedef struct IrAimState {
  bool active;            /* true while actively aiming (RMB held, not mid-shot) */
  bool shot_anim_active;  /* true during post-shot recoil + fade-out */
  float shot_anim_t;      /* elapsed seconds since shot fired */
  float reaim_cooldown;   /* brief beat after fade-out before re-raising if RMB held */
  float shoot_lock_timer; /* ~1.0s post-shot movement lock */
  float flash_timer;      /* muzzle flash remaining duration */
  float flash_max;        /* muzzle flash initial duration */
  float flash_heading;    /* Grace's facing angle at shot moment */
  float spread;           /* 0.0 = focused, 1.0 = fully loose/open */
  float focus_blend;      /* 0.0 = loose 4-dash, 1.0 = focused tight dashes + dot */
  float alpha;            /* 0.0 .. 1.0 reticle opacity */
  float sway_time;        /* continuous timer for subtle organic sway */
  float sway_x;           /* current sway offset X (logical px) */
  float sway_y;           /* current sway offset Y (logical px) */
  float mouse_speed;      /* smoothed mouse speed (1080p-normalized px/s) */
  float prev_mouse_x;     /* previous mouse X for speed estimation */
  float prev_mouse_y;     /* previous mouse Y for speed estimation */
  bool prev_mouse_valid;
  float reticle_x;        /* final screen X of reticle (logical px) */
  float reticle_y;        /* final screen Y of reticle (logical px) */
  float shot_origin_wx;   /* world X where reticle was when shot fired */
  float shot_origin_wy;   /* world Y where reticle was when shot fired */
  float shot_dir_x;       /* unit aim direction X when shot fired */
  float shot_dir_y;       /* unit aim direction Y when shot fired */
  float recoil_offset;    /* current screen px kick along shot_dir */
  float recoil_rot_offset;/* clockwise kick + damped sway/recovery rad on Grace */
  bool reloading;         /* true while manual or automatic reload is active */
  float reload_timer;     /* remaining reload time (sec) */
  float reload_duration;  /* total duration of current reload (sec) */
  float auto_reload_delay;/* countdown after emptying mag before auto-reload */
} IrAimState;

typedef struct IrWeaponHudState {
  float primary_alpha;    /* 0..1 primary weapon + ammo opacity */
  float sub_alpha;        /* 0..1 knife + durability + divider opacity */
  float hold_timer;       /* holds ~3.1s after aiming/firing/equipping stops */
  float show_elapsed;     /* elapsed time since becoming visible (stagger) */
  bool showing;
} IrWeaponHudState;

typedef struct IrQuickSwitchState {
  int32_t slots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT];
  int32_t active_dir;     /* IR_QS_DIR_UP .. IR_QS_DIR_LEFT */
  int32_t active_sub;     /* 0 = inner (closest to center), 1 = outer */
  bool flashlight_on;
  bool visible;
  float alpha;            /* 0..1 fade opacity */
  float hold_timer;       /* holds ~2.0s after last arrow press */
} IrQuickSwitchState;

/*
  Central application state. Zero heap allocations are made by the frame loop;
  all persistent data lives in this static struct or in module-owned statics.
*/
typedef struct AppState {
  IrMode mode;
  bool debug_open;
  bool custom_map_mode;

  bool map_loaded;
  bool map_modified;
  bool show_quit_modal;

  IrMap map;
  uint32_t active_floor;
  IrCamera camera;
  char map_path[256];

  IrPlayer player;
  IrAimState aim;
  IrWeaponHudState weapon_hud;
  IrQuickSwitchState quick_switch;
  IrRoute route;
  IrPlanState plan;
  IrItemWorld item_world;
  IrInventory inventory;
  IrMapRevealState map_reveal;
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
void app_state_unlock_all_doors(AppState* state);
void app_state_select_floor(AppState* state, uint32_t floor);

#endif
