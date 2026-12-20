#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "cimgui.h"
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
#include "camera.h"
#include "collision.h"
#include "debug_ui.h"
#include "inventory.h"
#include "inventory_ui.h"
#include "item_atlas.h"
#include "items.h"
#include "items_data.h"
#include "map_io.h"
#include "math2d.h"
#include "plan_mode.h"
#include "re9_assets.h"
#include "render_hud.h"
#include "render_map.h"
#include "theme.h"

#ifndef IR_CUSTOM_MAP_DEFAULT
#define IR_CUSTOM_MAP_DEFAULT 0
#endif

typedef struct InputState {
  bool pan_pressed;
  bool panning;
  bool hud_capture;
  bool move_up;
  bool move_down;
  bool move_left;
  bool move_right;
  bool run_held;
  bool zoom_in;
  bool zoom_out;
  float press_x;
  float press_y;
  float last_x;
  float last_y;
  bool plan_press;
  bool plan_drag_wp;
  int plan_drag_idx;
  float mouse_move_timer;
  bool force_cursor_sync;
  bool aim_held;
} InputState;

static AppState g_state;
static InputState g_input;
static FONScontext* g_fons = NULL;
static int g_ui_font = FONS_INVALID;
static int g_ammo_font = FONS_INVALID;
static uint16_t g_weapon_hud_last_def = 0xFFFFu;
static uint16_t g_weapon_hud_last_loaded = 0u;
static uint32_t g_weapon_hud_last_reserve = 0u;

static void copy_cstr(char* dst, size_t cap, const char* src) {
  if (dst == NULL || cap == 0) {
    return;
  }
  size_t i = 0;
  if (src != NULL) {
    while (src[i] != '\0' && i + 1 < cap) {
      dst[i] = src[i];
      ++i;
    }
  }
  dst[i] = '\0';
}

void app_state_update_window_title(AppState* state) {
  if (state == NULL) {
    return;
  }
  const bool custom = state->custom_map_mode;
  if (state->map_loaded && state->map.modified) {
    if (custom) {
      sapp_set_window_title(
          "Ink Ribbon \xE2\x80\x94 Care Center (Custom) [Modified]");
    } else {
      sapp_set_window_title("Ink Ribbon \xE2\x80\x94 Care Center [Modified]");
    }
  } else {
    if (custom) {
      sapp_set_window_title("Ink Ribbon \xE2\x80\x94 Care Center (Custom)");
    } else {
      sapp_set_window_title("Ink Ribbon \xE2\x80\x94 Care Center");
    }
  }
}

void app_state_update_modified(AppState* state) {
  if (state == NULL) {
    return;
  }
  bool modified = false;
  if (state->map_loaded) {
    const uint32_t count = state->map.door_count < IR_MAX_DOORS
                               ? state->map.door_count
                               : IR_MAX_DOORS;
    for (uint32_t i = 0; i < count; ++i) {
      if (state->map.doors[i].color != state->saved_door_colors[i]) {
        modified = true;
        break;
      }
    }
  }
  state->map.modified = modified;
  state->map_modified = modified;
  app_state_update_window_title(state);
}

bool app_state_save_map(AppState* state) {
  if (state == NULL || !state->map_loaded || state->map_path[0] == '\0') {
    return false;
  }
  if (!ir_map_save(&state->map, state->map_path)) {
    return false;
  }
  const uint32_t count = state->map.door_count < IR_MAX_DOORS
                             ? state->map.door_count
                             : IR_MAX_DOORS;
  for (uint32_t i = 0; i < count; ++i) {
    state->saved_door_colors[i] = state->map.doors[i].color;
  }
  state->map.modified = false;
  state->map_modified = false;
  state->saved_toast_timer = 2.5f;
  app_state_update_window_title(state);
  return true;
}

void app_state_revert_map(AppState* state) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  const uint32_t count = state->map.door_count < IR_MAX_DOORS
                             ? state->map.door_count
                             : IR_MAX_DOORS;
  for (uint32_t i = 0; i < count; ++i) {
    state->map.doors[i].color = state->saved_door_colors[i];
  }
  app_state_update_modified(state);
  plan_mode_rebuild_route(state);
}

void app_state_set_door_color(AppState* state, uint32_t door_index, uint8_t color) {
  if (state == NULL || !state->map_loaded || door_index >= state->map.door_count) {
    return;
  }
  if (color > DOOR_BLUE) {
    return;
  }
  if (state->map.doors[door_index].color != color) {
    state->map.doors[door_index].color = color;
  }
  app_state_update_modified(state);
  plan_mode_rebuild_route(state);
}

void app_state_unlock_all_doors(AppState* state) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  for (uint32_t i = 0; i < state->map.door_count; ++i) {
    state->map.doors[i].color = DOOR_WHITE;
  }
  app_state_update_modified(state);
  plan_mode_rebuild_route(state);
}

static void select_floor_with_anim(AppState* state, uint32_t floor,
                                   int32_t anim_dir) {
  if (state == NULL || !state->map_loaded || floor >= state->map.floor_count) {
    return;
  }
  if (state->active_floor != floor) {
    if (anim_dir == 0) {
      anim_dir = floor > state->active_floor ? 1 : -1;
    }
    state->floor_arrow_anim_dir = anim_dir;
    state->floor_arrow_anim_t = 0.24f;
    state->active_floor = floor;
    camera_set_floor(&state->camera, &state->map.floors[floor], false);
    state->selected_door_id = -1;
    state->hovered_door_id = -1;
  }
}

void app_state_select_floor(AppState* state, uint32_t floor) {
  select_floor_with_anim(state, floor, 0);
}

static void select_floor_step(AppState* state, int32_t delta) {
  if (state == NULL || !state->map_loaded || state->map.floor_count == 0u) {
    return;
  }
  const uint32_t n = state->map.floor_count;
  const uint32_t next =
      delta > 0 ? (state->active_floor + 1u) % n
                : (state->active_floor + n - 1u) % n;
  select_floor_with_anim(state, next, delta > 0 ? 1 : -1);
}

static void aim_reset_state(IrAimState* aim) {
  if (aim == NULL) {
    return;
  }
  aim->active = false;
  aim->shot_anim_active = false;
  aim->shot_anim_t = 0.0f;
  aim->reaim_cooldown = 0.0f;
  aim->shoot_lock_timer = 0.0f;
  aim->flash_timer = 0.0f;
  aim->flash_max = 0.14f;
  aim->flash_heading = 0.0f;
  aim->spread = 1.0f;
  aim->focus_blend = 0.0f;
  aim->alpha = 0.0f;
  aim->sway_time = 0.0f;
  aim->sway_x = 0.0f;
  aim->sway_y = 0.0f;
  aim->mouse_speed = 0.0f;
  aim->prev_mouse_x = 0.0f;
  aim->prev_mouse_y = 0.0f;
  aim->prev_mouse_valid = false;
  aim->reticle_x = 0.0f;
  aim->reticle_y = 0.0f;
  aim->shot_origin_wx = 0.0f;
  aim->shot_origin_wy = 0.0f;
  aim->shot_dir_x = 1.0f;
  aim->shot_dir_y = 0.0f;
  aim->recoil_offset = 0.0f;
  aim->recoil_rot_offset = 0.0f;
  aim->reloading = false;
  aim->reload_timer = 0.0f;
  aim->reload_duration = 0.0f;
  aim->auto_reload_delay = 0.0f;
}

static void weapon_hud_wake(IrWeaponHudState* hud) {
  if (hud == NULL) {
    return;
  }
  if (!hud->showing) {
    hud->showing = true;
    hud->show_elapsed = 0.0f;
    hud->primary_alpha = 0.0f;
    hud->sub_alpha = 0.0f;
  } else if (hud->hold_timer <= 0.0f) {
    hud->show_elapsed = hud->primary_alpha * 0.14f;
  }
  hud->hold_timer = 3.1f;
}

static void aim_cancel_reload(AppState* state) {
  if (state == NULL) {
    return;
  }
  state->aim.reloading = false;
  state->aim.reload_timer = 0.0f;
  state->aim.reload_duration = 0.0f;
  state->aim.auto_reload_delay = 0.0f;
}

static bool aim_try_reload(AppState* state) {
  if (state == NULL || !state->map_loaded || state->mode != IR_MODE_PLAY ||
      state->inventory_open || state->show_quit_modal) {
    return false;
  }
  IrAimState* aim = &state->aim;
  weapon_hud_wake(&state->weapon_hud);
  if (aim->reloading || aim->shot_anim_active) {
    return false;
  }
  if (!inventory_can_reload_equipped(&state->inventory)) {
    return false;
  }
  const IrInvSlot* wep = inventory_get_equipped_weapon(&state->inventory);
  if (wep == NULL) {
    return false;
  }
  aim->reloading = true;
  aim->reload_duration = inventory_get_weapon_reload_time(wep->def_id);
  aim->reload_timer = aim->reload_duration;
  aim->auto_reload_delay = 0.0f;
  aim->active = false;
  state->player.running = false;
  return true;
}

static void aim_begin(AppState* state, float mouse_x, float mouse_y) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  if (state->aim.reloading) {
    return;
  }
  if (inventory_get_equipped_weapon(&state->inventory) == NULL) {
    return;
  }
  if (state->active_floor != state->player.floor_id &&
      state->player.floor_id < state->map.floor_count) {
    state->active_floor = state->player.floor_id;
    camera_set_floor(&state->camera, &state->map.floors[state->active_floor],
                     false);
  }
  state->aim.active = true;
  state->aim.spread = 1.0f;
  state->aim.focus_blend = 0.0f;
  state->aim.mouse_speed = 0.0f;
  state->aim.prev_mouse_x = mouse_x;
  state->aim.prev_mouse_y = mouse_y;
  state->aim.prev_mouse_valid = true;
  state->aim.sway_x = 0.0f;
  state->aim.sway_y = 0.0f;
  state->aim.reticle_x = mouse_x;
  state->aim.reticle_y = mouse_y;
  state->aim.recoil_offset = 0.0f;
}

static void aim_try_fire(AppState* state) {
  if (state == NULL || !state->map_loaded) {
    return;
  }
  IrAimState* aim = &state->aim;
  if (!aim->active || aim->shot_anim_active || aim->shoot_lock_timer > 0.0f ||
      aim->reloading) {
    return;
  }
  if (!inventory_fire_equipped_weapon(&state->inventory)) {
    /* Dry-fire on 0 bullets with reserve available immediately triggers
       automatic reload (matches reference/bullets-and-reloading.mp4). */
    if (inventory_can_reload_equipped(&state->inventory)) {
      (void)aim_try_reload(state);
    } else {
      weapon_hud_wake(&state->weapon_hud);
    }
    return;
  }
  const IrInvSlot* wep = inventory_get_equipped_weapon(&state->inventory);
  if (wep != NULL && wep->loaded_ammo == 0u &&
      inventory_can_reload_equipped(&state->inventory)) {
    aim->auto_reload_delay = 0.85f;
  } else {
    aim->auto_reload_delay = 0.0f;
  }
  float px = 0.0f;
  float py = 0.0f;
  camera_world_to_screen(&state->camera, state->player.x, state->player.y,
                         &px, &py);
  float dx = aim->reticle_x - px;
  float dy = aim->reticle_y - py;
  const float len = hypotf(dx, dy);
  if (len > 2.0f) {
    dx /= len;
    dy /= len;
  } else {
    dx = cosf(state->player.heading);
    dy = sinf(state->player.heading);
  }
  camera_screen_to_world(&state->camera, aim->reticle_x, aim->reticle_y,
                         &aim->shot_origin_wx, &aim->shot_origin_wy);
  aim->shot_dir_x = dx;
  aim->shot_dir_y = dy;
  aim->recoil_offset = 0.0f;
  aim->recoil_rot_offset = 0.0f;
  aim->active = false;
  aim->shot_anim_active = true;
  aim->shot_anim_t = 0.0f;
  aim->shoot_lock_timer = 1.0f;
  aim->flash_max = 0.14f;
  aim->flash_timer = aim->flash_max;
  aim->flash_heading = state->player.heading;
  aim->focus_blend = 0.0f;
  aim->alpha = 1.0f;
  state->player.vx = 0.0f;
  state->player.vy = 0.0f;
  state->player.running = false;
}

static void aim_update(AppState* state, float dt) {
  if (state == NULL || !(dt > 0.0f)) {
    return;
  }
  IrAimState* aim = &state->aim;
  const float vh_scale =
      state->camera.viewport_h > 0.0f ? state->camera.viewport_h / 1080.0f : 1.0f;

  if (aim->flash_timer > 0.0f) {
    aim->flash_timer -= dt;
    if (aim->flash_timer < 0.0f) {
      aim->flash_timer = 0.0f;
    }
  }

  const bool aim_allowed =
      state->map_loaded && state->mode == IR_MODE_PLAY &&
      !state->show_quit_modal && !state->inventory_open &&
      inventory_get_equipped_weapon(&state->inventory) != NULL;

  if (!aim_allowed) {
    g_input.aim_held = false;
    aim->active = false;
    aim_cancel_reload(state);
    if (!aim->shot_anim_active) {
      aim->alpha = ir_maxf(0.0f, aim->alpha - dt * 14.0f);
    }
  }

  if (aim->reloading) {
    aim->active = false;
    aim->alpha = ir_maxf(0.0f, aim->alpha - dt * 14.0f);
    aim->recoil_rot_offset = 0.0f;
    aim->reload_timer -= dt;
    if (aim->reload_timer <= 0.0f) {
      aim->reloading = false;
      aim->reload_timer = 0.0f;
      aim->reload_duration = 0.0f;
      aim->auto_reload_delay = 0.0f;
      (void)inventory_reload_equipped_weapon(&state->inventory);
      aim->reaim_cooldown = 0.08f;
    }
    return;
  }

  if (aim->shot_anim_active) {
    /* Shot recoil + fade-out plays identically whether RMB stays held or not:
       0.00-0.04s: snap wide open
       0.00-0.09s: kick quickly away from Grace along aim direction
       0.09-0.28s: settle slightly back towards Grace
       0.28-1.00s: hold open while Grace recovers (~1.0s movement lock)
       1.00-1.22s: smoothly fade away */
    aim->shot_anim_t += dt;
    const float t = aim->shot_anim_t;
    aim->spread = ir_minf(1.0f, aim->spread + dt * 28.0f);
    aim->focus_blend = 0.0f;

    const float peak_kick = 36.0f * vh_scale;
    const float settled_kick = 23.0f * vh_scale;
    if (t < 0.09f) {
      const float u = t / 0.09f;
      const float ease = 1.0f - (1.0f - u) * (1.0f - u);
      aim->recoil_offset = peak_kick * ease;
    } else if (t < 0.28f) {
      const float u = (t - 0.09f) / (0.28f - 0.09f);
      const float smooth = u * u * (3.0f - 2.0f * u);
      aim->recoil_offset = peak_kick + (settled_kick - peak_kick) * smooth;
    } else {
      aim->recoil_offset = settled_kick;
    }

    if (t < 1.00f) {
      aim->alpha = 1.0f;
    } else if (t < 1.22f) {
      aim->alpha = 1.0f - (t - 1.00f) / 0.22f;
    } else {
      aim->shot_anim_active = false;
      aim->alpha = 0.0f;
      aim->recoil_offset = 0.0f;
      aim->recoil_rot_offset = 0.0f;
      aim->reaim_cooldown = 0.16f;
    }

    /* Recoil rotation on Grace: very quick clockwise kick (+39 deg in 0.08s),
       followed by damped anti-clockwise -> clockwise -> anti-clockwise sway
       settling back to 0 over ~0.98s. */
    const float peak_rot = 0.68f;
    if (t < 0.08f) {
      const float u = t / 0.08f;
      const float inv = 1.0f - u;
      aim->recoil_rot_offset = peak_rot * (1.0f - inv * inv * inv);
    } else if (t < 0.98f) {
      const float u = (t - 0.08f) / 0.90f;
      const float env = expf(-2.5f * u) * (1.0f - u * u);
      aim->recoil_rot_offset = peak_rot * env * cosf(u * 4.0f * IR_PI);
    } else {
      aim->recoil_rot_offset = 0.0f;
    }

    float ox = 0.0f;
    float oy = 0.0f;
    camera_world_to_screen(&state->camera, aim->shot_origin_wx,
                           aim->shot_origin_wy, &ox, &oy);
    aim->reticle_x = ox + aim->shot_dir_x * aim->recoil_offset;
    aim->reticle_y = oy + aim->shot_dir_y * aim->recoil_offset;
    return;
  }

  aim->recoil_rot_offset = 0.0f;
  if (aim->auto_reload_delay > 0.0f) {
    if (!inventory_can_reload_equipped(&state->inventory)) {
      aim->auto_reload_delay = 0.0f;
    } else {
      aim->auto_reload_delay -= dt;
      if (aim->auto_reload_delay <= 0.0f) {
        aim->auto_reload_delay = 0.0f;
        if (aim_try_reload(state)) {
          return;
        }
      }
    }
  }
  if (aim->reaim_cooldown > 0.0f) {
    aim->reaim_cooldown -= dt;
    if (aim->reaim_cooldown < 0.0f) {
      aim->reaim_cooldown = 0.0f;
    }
  }

  if (!aim->active && g_input.aim_held && aim_allowed &&
      aim->reaim_cooldown <= 0.0f) {
    aim_begin(state, state->mouse_x, state->mouse_y);
  }

  if (aim->active) {
    if (!g_input.aim_held) {
      aim->active = false;
    } else {
      /* Mouse movement speed (normalized to 1080p px/s). */
      float inst_speed = 0.0f;
      if (aim->prev_mouse_valid) {
        const float mdx = state->mouse_x - aim->prev_mouse_x;
        const float mdy = state->mouse_y - aim->prev_mouse_y;
        const float dist = hypotf(mdx, mdy);
        const float norm_scale = vh_scale > 0.1f ? vh_scale : 1.0f;
        inst_speed = (dist / norm_scale) / dt;
      }
      aim->prev_mouse_x = state->mouse_x;
      aim->prev_mouse_y = state->mouse_y;
      aim->prev_mouse_valid = true;

      const float smooth = 1.0f - expf(-14.0f * dt);
      aim->mouse_speed += (inst_speed - aim->mouse_speed) * smooth;

      const float move_speed = hypotf(state->player.vx, state->player.vy);
      const bool walking = move_speed > 1.0f;
      /* Slow mouse motion (<135 px/s at 1080p) keeps reticle focused; faster
         sweeps open it proportionally over time. */
      const float slow_thresh = 135.0f;
      const float excess_mouse =
          aim->mouse_speed > slow_thresh ? (aim->mouse_speed - slow_thresh) : 0.0f;

      if (walking) {
        /* Walking steadily opens reticle to full spread (~1.25s from focused). */
        aim->spread += 0.80f * dt;
      }
      if (excess_mouse > 0.0f) {
        aim->spread += excess_mouse * 0.0022f * dt;
      }
      if (!walking && excess_mouse <= 0.0f) {
        /* Steady aim tightens from loose -> focused over ~1.35s (aiming.mp4). */
        aim->spread -= 0.74f * dt;
      }
      aim->spread = ir_clampf(aim->spread, 0.0f, 1.0f);

      if (aim->spread <= 0.12f) {
        aim->focus_blend = ir_minf(1.0f, aim->focus_blend + dt * 16.0f);
      } else if (aim->spread >= 0.15f) {
        aim->focus_blend = ir_maxf(0.0f, aim->focus_blend - dt * 22.0f);
      }

      /* Subtle organic figure-8 sway. */
      aim->sway_time += dt;
      const float st = aim->sway_time;
      float sway_amp = (2.2f + 2.4f * aim->spread + (walking ? 1.8f : 0.0f)) * vh_scale;
      aim->sway_x =
          (sinf(st * 1.45f) * 0.65f + sinf(st * 2.95f + 1.1f) * 0.35f) * sway_amp;
      aim->sway_y =
          (cosf(st * 1.15f + 0.6f) * 0.60f + sinf(st * 2.35f + 2.3f) * 0.40f) *
          sway_amp;

      aim->reticle_x = state->mouse_x + aim->sway_x;
      aim->reticle_y = state->mouse_y + aim->sway_y;
      aim->alpha = ir_minf(1.0f, aim->alpha + dt * 14.0f);
      return;
    }
  }

  aim->alpha = ir_maxf(0.0f, aim->alpha - dt * 14.0f);
}

static void weapon_hud_reset(IrWeaponHudState* hud) {
  if (hud == NULL) {
    return;
  }
  hud->primary_alpha = 0.0f;
  hud->sub_alpha = 0.0f;
  hud->hold_timer = 0.0f;
  hud->show_elapsed = 0.0f;
  hud->showing = false;
}

static void weapon_hud_snapshot(const AppState* state, uint16_t* out_def,
                                uint16_t* out_loaded, uint32_t* out_reserve) {
  const IrInvSlot* wep =
      state != NULL ? inventory_get_equipped_weapon(&state->inventory) : NULL;
  *out_def = wep != NULL ? wep->def_id : (uint16_t)0xFFFFu;
  *out_loaded = wep != NULL ? wep->loaded_ammo : (uint16_t)0u;
  *out_reserve =
      (wep != NULL && state != NULL)
          ? inventory_count_reserve_ammo(&state->inventory, wep->def_id)
          : 0u;
}

static void weapon_hud_update(AppState* state, float dt) {
  if (state == NULL) {
    return;
  }
  IrWeaponHudState* hud = &state->weapon_hud;
  const bool hidden =
      state->inventory_open || state->show_quit_modal || state->debug_open ||
      !render_hud_is_visible(state);
  if (hidden) {
    weapon_hud_reset(hud);
    return;
  }
  if (!(dt > 0.0f)) {
    dt = 0.0f;
  }

  uint16_t wep_def = 0u;
  uint16_t loaded = 0u;
  uint32_t reserve = 0u;
  weapon_hud_snapshot(state, &wep_def, &loaded, &reserve);
  const bool changed = wep_def != g_weapon_hud_last_def ||
                       loaded != g_weapon_hud_last_loaded ||
                       reserve != g_weapon_hud_last_reserve;
  g_weapon_hud_last_def = wep_def;
  g_weapon_hud_last_loaded = loaded;
  g_weapon_hud_last_reserve = reserve;

  const bool active = g_input.aim_held || state->aim.active ||
                      state->aim.shot_anim_active ||
                      state->aim.flash_timer > 0.0f ||
                      state->aim.reloading;
  if (active || changed) {
    weapon_hud_wake(hud);
  }

  if (!hud->showing) {
    return;
  }

  hud->show_elapsed += dt;
  if (hud->hold_timer > 0.0f) {
    hud->primary_alpha = ir_maxf(
        hud->primary_alpha,
        ir_clampf(hud->show_elapsed / 0.14f, 0.0f, 1.0f));
    hud->sub_alpha = ir_maxf(
        hud->sub_alpha,
        ir_clampf((hud->show_elapsed - 0.07f) / 0.20f, 0.0f, 1.0f));
    if (!active && !changed) {
      hud->hold_timer -= dt;
      if (hud->hold_timer < 0.0f) {
        hud->hold_timer = 0.0f;
      }
    }
  } else {
    const float fade = dt / 0.20f;
    hud->primary_alpha = ir_maxf(0.0f, hud->primary_alpha - fade);
    hud->sub_alpha = ir_maxf(0.0f, hud->sub_alpha - fade);
    if (hud->primary_alpha <= 0.0f && hud->sub_alpha <= 0.0f) {
      hud->primary_alpha = 0.0f;
      hud->sub_alpha = 0.0f;
      hud->show_elapsed = 0.0f;
      hud->showing = false;
    }
  }
}

static void quick_switch_reset(IrQuickSwitchState* qs) {
  if (qs == NULL) {
    return;
  }
  for (int32_t d = 0; d < IR_QS_DIR_COUNT; ++d) {
    for (int32_t s = 0; s < IR_QS_SUB_COUNT; ++s) {
      qs->slots[d][s] = -1;
    }
  }
  qs->active_dir = IR_QS_DIR_RIGHT;
  qs->active_sub = 0;
  qs->flashlight_on = true;
  qs->visible = false;
  qs->alpha = 0.0f;
  qs->hold_timer = 0.0f;
}

static void quick_switch_press(AppState* state, int32_t dir) {
  if (state == NULL || state->mode != IR_MODE_PLAY ||
      state->inventory_open || state->show_quit_modal || state->debug_open) {
    return;
  }
  IrQuickSwitchState* qs = &state->quick_switch;
  const IrInvSlot* prev_wep = inventory_get_equipped_weapon(&state->inventory);
  const uint16_t prev_def = prev_wep != NULL ? prev_wep->def_id : 0xFFFFu;

  const bool was_open = qs->visible && qs->alpha > 0.05f;
  (void)inventory_quick_switch_step(&state->inventory, qs->slots, was_open,
                                    &qs->active_dir, &qs->active_sub, dir,
                                    &qs->flashlight_on);
  qs->visible = true;
  qs->hold_timer = 2.0f;

  const IrInvSlot* cur_wep = inventory_get_equipped_weapon(&state->inventory);
  const uint16_t cur_def = cur_wep != NULL ? cur_wep->def_id : 0xFFFFu;
  if (cur_def != prev_def) {
    aim_cancel_reload(state);
  }
  weapon_hud_wake(&state->weapon_hud);
}

static void quick_switch_update(AppState* state, float dt) {
  if (state == NULL) {
    return;
  }
  IrQuickSwitchState* qs = &state->quick_switch;
  inventory_sync_quick_slots(&state->inventory, qs->slots);

  const bool hidden =
      state->inventory_open || state->show_quit_modal || state->debug_open ||
      !render_hud_is_visible(state) || state->mode != IR_MODE_PLAY ||
      g_input.aim_held || state->aim.active;
  if (hidden) {
    qs->visible = false;
    qs->alpha = 0.0f;
    qs->hold_timer = 0.0f;
    return;
  }
  if (!qs->visible) {
    return;
  }
  if (!(dt > 0.0f)) {
    dt = 0.0f;
  }
  if (qs->hold_timer > 0.0f) {
    qs->alpha = ir_minf(1.0f, qs->alpha + dt / 0.10f);
    qs->hold_timer -= dt;
    if (qs->hold_timer < 0.0f) {
      qs->hold_timer = 0.0f;
    }
  } else {
    qs->alpha = ir_maxf(0.0f, qs->alpha - dt / 0.18f);
    if (qs->alpha <= 0.0f) {
      qs->alpha = 0.0f;
      qs->visible = false;
    }
  }
}

static void prewarm_weapon_hud_font(FONScontext* fons, int font_id) {
  if (fons == NULL || font_id == FONS_INVALID) {
    return;
  }
  static const char kGlyphs[] = "0123456789/ \xE2\x88\x9E";
  static const float kPrewarmSizes[] = {
    12.1f, 13.2f, 15.0f, 18.0f, 18.7f, 19.8f, 22.0f, 24.0f, 26.0f, 34.0f, 36.0f
  };
  fonsSetFont(fons, font_id);
  fonsSetAlign(fons, FONS_ALIGN_LEFT | FONS_ALIGN_BASELINE);
  for (size_t i = 0;
       i < sizeof(kPrewarmSizes) / sizeof(kPrewarmSizes[0]); ++i) {
    fonsSetSize(fons, kPrewarmSizes[i]);
    float bounds[4];
    fonsTextBounds(fons, 0.0f, 0.0f, kGlyphs, NULL, bounds);
  }
}

static void fixed_step(AppState* state) {
  state->sim_time += (double)IR_FIXED_DT;
  state->sim_tick += 1;
  if (!state->map_loaded) {
    return;
  }
  if (state->aim.shoot_lock_timer > 0.0f) {
    state->aim.shoot_lock_timer -= IR_FIXED_DT;
    if (state->aim.shoot_lock_timer < 0.0f) {
      state->aim.shoot_lock_timer = 0.0f;
    }
  }
  const bool move_locked = state->aim.shoot_lock_timer > 0.0f;
  const bool aiming_now = state->aim.active && !move_locked;

  float ix = (g_input.move_right ? 1.0f : 0.0f) -
             (g_input.move_left ? 1.0f : 0.0f);
  float iy = (g_input.move_down ? 1.0f : 0.0f) -
             (g_input.move_up ? 1.0f : 0.0f);
  if (move_locked) {
    ix = 0.0f;
    iy = 0.0f;
    state->player.vx = 0.0f;
    state->player.vy = 0.0f;
    state->player.running = false;
  }
  if (ix != 0.0f || iy != 0.0f) {
    if (g_input.run_held && !aiming_now && !g_input.aim_held &&
        !state->aim.reloading) {
      player_latch_run(&state->player);
    }
    state->camera.follow_player = true;
    if (state->active_floor != state->player.floor_id &&
        state->player.floor_id < state->map.floor_count) {
      state->active_floor = state->player.floor_id;
      camera_set_floor(&state->camera, &state->map.floors[state->active_floor],
                       false);
    }
  }
  if (state->player.auto_nav && !state->player.auto_paused) {
    state->camera.follow_player = true;
  }
  if (state->player.auto_nav && (ix != 0.0f || iy != 0.0f || aiming_now)) {
    player_auto_cancel(&state->player);
  }
  bool floor_changed = false;
  if (state->player.auto_nav) {
    bool auto_finished = false;
    player_update_auto(&state->player, &state->map, &state->route,
                       IR_FIXED_DT, &floor_changed, &auto_finished);
    if (state->player.auto_last_waypoint >= 0) {
      plan_mode_mark_completed(state, state->player.auto_last_waypoint);
      state->player.auto_last_waypoint = -1;
    }
    if (auto_finished) {
      plan_mode_clear_waypoints(state);
    }
  } else {
    float aim_wx = 0.0f;
    float aim_wy = 0.0f;
    if (aiming_now) {
      camera_screen_to_world(&state->camera, state->aim.reticle_x,
                             state->aim.reticle_y, &aim_wx, &aim_wy);
    }
    player_update_ex(&state->player, &state->map, ix, iy, IR_FIXED_DT,
                     aiming_now, aim_wx, aim_wy, &floor_changed);
  }
  if (floor_changed && state->player.floor_id < state->map.floor_count) {
    state->active_floor = state->player.floor_id;
    camera_set_floor(&state->camera, &state->map.floors[state->active_floor],
                     false);
    state->camera.follow_player = true;
    camera_ensure_point_visible(&state->camera, state->player.x,
                                state->player.y, state->player.radius);
    state->selected_door_id = -1;
    state->hovered_door_id = -1;
  }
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

static void reset_input_state(void) {
  g_input.pan_pressed = false;
  g_input.panning = false;
  g_input.hud_capture = false;
  g_input.move_up = false;
  g_input.move_down = false;
  g_input.move_left = false;
  g_input.move_right = false;
  g_input.run_held = false;
  g_input.zoom_in = false;
  g_input.zoom_out = false;
  g_input.press_x = 0.0f;
  g_input.press_y = 0.0f;
  g_input.last_x = 0.0f;
  g_input.last_y = 0.0f;
  g_input.plan_press = false;
  g_input.plan_drag_wp = false;
  g_input.plan_drag_idx = -1;
  g_input.mouse_move_timer = 0.0f;
  g_input.aim_held = false;
}

static void clear_move_keys(void) {
  g_input.move_up = false;
  g_input.move_down = false;
  g_input.move_left = false;
  g_input.move_right = false;
  g_input.run_held = false;
  g_input.zoom_in = false;
  g_input.zoom_out = false;
}

static bool set_move_key(sapp_keycode key, bool down) {
  switch (key) {
    case SAPP_KEYCODE_W:
      g_input.move_up = down;
      return true;
    case SAPP_KEYCODE_S:
      g_input.move_down = down;
      return true;
    case SAPP_KEYCODE_A:
      g_input.move_left = down;
      return true;
    case SAPP_KEYCODE_D:
      g_input.move_right = down;
      return true;
    default:
      return false;
  }
}

static bool set_zoom_key(sapp_keycode key, bool down) {
  switch (key) {
    case SAPP_KEYCODE_EQUAL:
    case SAPP_KEYCODE_KP_ADD:
      g_input.zoom_in = down;
      return true;
    case SAPP_KEYCODE_MINUS:
    case SAPP_KEYCODE_KP_SUBTRACT:
      g_input.zoom_out = down;
      return true;
    default:
      return false;
  }
}

static bool load_map_file(AppState* state) {
  static const char* const original_candidates[] = {
    "data/care_center.irmap",
    "../data/care_center.irmap",
  };
  static const char* const custom_candidates[] = {
    "data/care_center_custom.irmap",
    "../data/care_center_custom.irmap",
  };
  const char* const* candidates = state->custom_map_mode
                                      ? custom_candidates
                                      : original_candidates;
  const size_t candidate_count =
      state->custom_map_mode
          ? sizeof(custom_candidates) / sizeof(custom_candidates[0])
          : sizeof(original_candidates) / sizeof(original_candidates[0]);
  for (size_t i = 0; i < candidate_count; ++i) {
    if (ir_map_load(&state->map, candidates[i])) {
      copy_cstr(state->map_path, sizeof(state->map_path), candidates[i]);
      return true;
    }
  }
  return false;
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
    .disable_set_mouse_cursor = true,
    .logger.func = slog_func,
  });

  debug_ui_apply_dracula_theme();
  (void)item_atlas_init(g_state.custom_map_mode);
  (void)re9_assets_init(g_state.custom_map_mode);

  g_fons = sfons_create(&(sfons_desc_t){
    .width = 2048,
    .height = 2048,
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
    render_map_prewarm_font(g_fons, g_ui_font);
    static const char* const ammo_candidates[] = {
      "assets/re9/fonts/UniversNextPro-Cond.otf",
      "../assets/re9/fonts/UniversNextPro-Cond.otf",
    };
    for (size_t i = 0; i < sizeof(ammo_candidates) / sizeof(ammo_candidates[0]);
         ++i) {
      g_ammo_font = fonsAddFont(g_fons, "ammo", ammo_candidates[i]);
      if (g_ammo_font != FONS_INVALID) {
        break;
      }
    }
    if (g_ammo_font == FONS_INVALID) {
      g_ammo_font = g_ui_font;
    }
    prewarm_weapon_hud_font(g_fons, g_ammo_font);
  }

  stm_setup();

  g_state.mode = IR_MODE_PLAY;
  g_state.debug_open = false;
  g_state.map_modified = false;
  g_state.show_quit_modal = false;
  g_state.imgui_wants_mouse = false;
  g_state.imgui_wants_keyboard = false;
  g_state.map_path[0] = '\0';
  g_state.selected_door_id = -1;
  g_state.hovered_door_id = -1;
  g_state.door_filter[0] = '\0';
  g_state.saved_toast_timer = 0.0f;
  g_state.overlay_collision = false;
  g_state.overlay_navmesh = false;
  g_state.overlay_path = false;
  g_state.overlay_player = false;
  g_state.mouse_x = 0.0f;
  g_state.mouse_y = 0.0f;
  g_state.editor_x0 = 0.0f;
  g_state.editor_y0 = 0.0f;
  g_state.editor_x1 = 0.0f;
  g_state.editor_y1 = 0.0f;
  g_state.inv_x0 = 0.0f;
  g_state.inv_y0 = 0.0f;
  g_state.inv_x1 = 0.0f;
  g_state.inv_y1 = 0.0f;
  g_state.inventory_open = false;
  g_state.hovered_item_id = -1;
  g_state.hover_label_item_id = -1;
  g_state.hover_label_alpha = 0.0f;
  g_state.nearby_item_id = -1;
  g_state.floor_arrow_anim_dir = 0;
  g_state.floor_arrow_anim_t = 0.0f;
  items_world_init(&g_state.item_world);
  inventory_init(&g_state.inventory);
  aim_reset_state(&g_state.aim);
  /* Start Grace with the Requiem already in her inventory and equipped
     (removing the matching 2F Central Hall floor pickup to avoid duplication). */
  for (uint32_t i = 0; i < g_state.item_world.count; ++i) {
    if (g_state.item_world.items[i].def_id == IR_ITEM_REQUIEM) {
      g_state.item_world.items[i].collected = true;
      break;
    }
  }
  if (inventory_add_item(&g_state.inventory, IR_ITEM_REQUIEM, 1u)) {
    (void)inventory_equip_slot(&g_state.inventory, 0);
    g_state.inventory.status_msg[0] = '\0';
    g_state.inventory.status_timer = 0.0f;
  }
  g_state.dpi_scale = sapp_dpi_scale();
  if (!(g_state.dpi_scale > 0.0f)) {
    g_state.dpi_scale = 1.0f;
  }
  weapon_hud_reset(&g_state.weapon_hud);
  quick_switch_reset(&g_state.quick_switch);
  inventory_sync_quick_slots(&g_state.inventory, g_state.quick_switch.slots);
  weapon_hud_snapshot(&g_state, &g_weapon_hud_last_def,
                      &g_weapon_hud_last_loaded, &g_weapon_hud_last_reserve);
  plan_mode_reset(&g_state.plan);
  nav_route_reset(&g_state.route);

  g_state.map_loaded = load_map_file(&g_state);
  if (g_state.map_loaded) {
    collision_prepare_map(&g_state.map);
    const uint32_t dcount = g_state.map.door_count < IR_MAX_DOORS
                                ? g_state.map.door_count
                                : IR_MAX_DOORS;
    for (uint32_t i = 0; i < dcount; ++i) {
      g_state.saved_door_colors[i] = g_state.map.doors[i].color;
    }
    g_state.map_modified = g_state.map.modified;
    if (g_state.map.player_spawn_floor < g_state.map.floor_count) {
      g_state.active_floor = g_state.map.player_spawn_floor;
    } else {
      g_state.active_floor = 0;
    }
  } else {
    g_state.active_floor = 0;
  }

  player_init(&g_state.player, g_state.map_loaded ? &g_state.map : NULL);
  /* Start Grace at her exact 2F Central Hall position & NW facing from
     reference/aiming.mp4 (frame 1). */
  if (g_state.map_loaded && g_state.map.floor_count > 1u) {
    g_state.player.floor_id = 1u;
    g_state.player.x = 879.9f;
    g_state.player.y = 547.5f;
    g_state.player.heading = -2.316f;
    g_state.player.last_exit_x = g_state.player.x;
    g_state.player.last_exit_y = g_state.player.y;
  }
  if (g_state.map_loaded &&
      g_state.player.floor_id < g_state.map.floor_count) {
    g_state.active_floor = g_state.player.floor_id;
  }
  map_reveal_init(&g_state.map_reveal);
  (void)map_reveal_update_player(&g_state.map_reveal, g_state.player.floor_id,
                                 g_state.player.x, g_state.player.y,
                                 0.0f, true);
  camera_init(&g_state.camera);
  camera_set_viewport(&g_state.camera, sapp_widthf(), sapp_heightf(),
                      g_state.dpi_scale);
  if (g_state.map_loaded) {
    camera_set_floor(&g_state.camera,
                     &g_state.map.floors[g_state.active_floor], true);
    camera_center_on(&g_state.camera, g_state.player.x, g_state.player.y);
  }
  app_state_update_window_title(&g_state);
  reset_input_state();
}

static void frame(void) {
  AppState* state = &g_state;
  double frame_duration = sapp_frame_duration();
  if (!(frame_duration > 0.0)) {
    frame_duration = 0.0;
  }
  update_frame_stats(state, frame_duration);
  state->dpi_scale = sapp_dpi_scale();
  if (!(state->dpi_scale > 0.0f)) {
    state->dpi_scale = 1.0f;
  }

  float frame_dt = (float)frame_duration;
  if (frame_dt > IR_MAX_FRAME_DT) {
    frame_dt = IR_MAX_FRAME_DT;
  }

  if (state->debug_open && igGetIO()->WantTextInput) {
    clear_move_keys();
  }
  if (state->mode == IR_MODE_PLAN || state->show_quit_modal ||
      state->inventory_open) {
    clear_move_keys();
  }
  if (state->mode != IR_MODE_PLAN && !state->show_quit_modal &&
      !state->inventory_open) {
    state->sim_accumulator += frame_dt;
    int steps = 0;
    while (state->sim_accumulator >= IR_FIXED_DT && steps < IR_MAX_SIM_STEPS) {
      fixed_step(state);
      state->sim_accumulator -= IR_FIXED_DT;
      steps += 1;
    }
    if (state->sim_accumulator >= IR_FIXED_DT) {
      state->sim_accumulator = 0.0f;
    }
  } else {
    state->sim_accumulator = 0.0f;
  }

  inventory_tick(&state->inventory, frame_dt);
  aim_update(state, frame_dt);
  weapon_hud_update(state, frame_dt);
  quick_switch_update(state, frame_dt);

  if (state->saved_toast_timer > 0.0f) {
    state->saved_toast_timer -= frame_dt;
    if (state->saved_toast_timer < 0.0f) {
      state->saved_toast_timer = 0.0f;
    }
  }
  if (state->floor_arrow_anim_t > 0.0f) {
    state->floor_arrow_anim_t -= frame_dt;
    if (state->floor_arrow_anim_t <= 0.0f) {
      state->floor_arrow_anim_t = 0.0f;
      state->floor_arrow_anim_dir = 0;
    }
  }

  camera_set_viewport(&state->camera, sapp_widthf(), sapp_heightf(),
                      state->dpi_scale);
  if (state->map_loaded && !state->show_quit_modal && !state->inventory_open) {
    const float zoom_dir = (g_input.zoom_in ? 1.0f : 0.0f) -
                           (g_input.zoom_out ? 1.0f : 0.0f);
    if (zoom_dir != 0.0f) {
      camera_zoom_continuous(&state->camera, zoom_dir, frame_dt);
    }
    const bool allow_follow =
        state->active_floor == state->player.floor_id &&
        state->mode != IR_MODE_PLAN && !g_input.panning;
    camera_update(&state->camera, frame_dt, allow_follow,
                  state->player.x, state->player.y);
  }
  if (state->map_loaded) {
    (void)map_reveal_update_player(&state->map_reveal, state->player.floor_id,
                                   state->player.x, state->player.y,
                                   frame_dt, false);
    items_reveal_near(&state->item_world, state->player.floor_id,
                      state->player.x, state->player.y, IR_ITEM_REVEAL_RADIUS,
                      frame_dt);
    state->nearby_item_id = items_find_nearest_uncollected(
        &state->item_world, state->player.floor_id, state->player.x,
        state->player.y, IR_ITEM_PICKUP_RADIUS);
  } else {
    state->nearby_item_id = -1;
  }
  float fx0 = 0.0f;
  float fy0 = 0.0f;
  float fx1 = 0.0f;
  float fy1 = 0.0f;
  camera_map_frame_rect(&state->camera, &fx0, &fy0, &fx1, &fy1);
  const bool in_map_frame =
      state->mouse_x >= fx0 && state->mouse_x <= fx1 &&
      state->mouse_y >= fy0 && state->mouse_y <= fy1;

  if (g_input.mouse_move_timer > 0.0f) {
    g_input.mouse_move_timer -= frame_dt;
    if (g_input.mouse_move_timer < 0.0f) {
      g_input.mouse_move_timer = 0.0f;
    }
  }
  /* Hide the normal circle cursor after 2 seconds of no cursor movement,
     whether Grace is moving or standing still. Never hide the aiming reticle. */
  const bool cursor_suppressed = g_input.mouse_move_timer <= 0.0f;

  if (state->map_loaded && state->debug_open && in_map_frame &&
      !state->show_quit_modal && !state->inventory_open &&
      !state->imgui_wants_mouse) {
    state->hovered_door_id =
        render_map_pick_door(state, state->mouse_x, state->mouse_y);
  } else {
    state->hovered_door_id = -1;
  }
  const bool aim_reticle_shown =
      g_input.aim_held || state->aim.active || state->aim.shot_anim_active ||
      state->aim.alpha > 0.005f;
  if (state->map_loaded && in_map_frame && !cursor_suppressed &&
      !aim_reticle_shown && !state->show_quit_modal &&
      !state->inventory_open && !state->imgui_wants_mouse) {
    state->hovered_item_id =
        render_map_pick_item(state, state->mouse_x, state->mouse_y);
  } else {
    state->hovered_item_id = -1;
  }
  /* Smooth ~0.14s RE9 hover label fade-in / fade-out animation. */
  const float hover_rate = 1.0f / 0.14f;
  if (state->hovered_item_id >= 0) {
    if (state->hover_label_item_id != state->hovered_item_id) {
      state->hover_label_item_id = state->hovered_item_id;
      if (state->hover_label_alpha < 0.05f) {
        state->hover_label_alpha = 0.0f;
      }
    }
    state->hover_label_alpha =
        ir_minf(1.0f, state->hover_label_alpha + frame_dt * hover_rate);
  } else {
    state->hover_label_alpha =
        ir_maxf(0.0f, state->hover_label_alpha - frame_dt * hover_rate);
    if (state->hover_label_alpha <= 0.001f) {
      state->hover_label_alpha = 0.0f;
      state->hover_label_item_id = -1;
    }
  }
  const bool over_hud =
      !state->debug_open &&
      render_hud_hit_test(&state->camera, state->mouse_x, state->mouse_y) !=
          IR_HUD_HIT_NONE;
  const bool over_editor_box =
      state->debug_open && state->editor_x1 > state->editor_x0 &&
      state->mouse_x >= state->editor_x0 && state->mouse_x <= state->editor_x1 &&
      state->mouse_y >= state->editor_y0 && state->mouse_y <= state->editor_y1;
  const bool in_map_pointer_zone =
      state->map_loaded && state->mouse_seen && in_map_frame &&
      !state->show_quit_modal && !state->inventory_open && !over_hud &&
      !over_editor_box && !state->imgui_wants_mouse;
  state->map_cursor_active =
      in_map_pointer_zone && !cursor_suppressed && !aim_reticle_shown;
  const bool want_os_mouse = !(in_map_pointer_zone || aim_reticle_shown);
  if (g_input.force_cursor_sync) {
    /* Force X11/Wayland to re-apply the hidden cursor after Alt+Tab focus return. */
    sapp_show_mouse(!want_os_mouse);
    g_input.force_cursor_sync = false;
  }
  sapp_show_mouse(want_os_mouse);
  const float logical_w = state->camera.viewport_w;
  const float logical_h = state->camera.viewport_h;

  sgl_defaults();
  sgl_viewport(0, 0, sapp_width(), sapp_height(), true);
  sgl_matrix_mode_projection();
  sgl_load_identity();
  sgl_ortho(0.0f, logical_w, logical_h, 0.0f, -1.0f, 1.0f);
  sgl_matrix_mode_modelview();
  sgl_load_identity();

  if (state->map_loaded) {
    render_hud_draw_background(state);
    render_map_draw(state, g_fons, g_ui_font);
    render_hud_draw(state, g_fons, g_ui_font);
    render_hud_draw_weapon_ammo(state, g_fons, g_ammo_font);
    render_hud_draw_quick_switch(state, g_fons, g_ammo_font);
    render_map_draw_overlay(state, g_fons, g_ui_font);
  }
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
  inventory_ui_build(state);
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
  if (g_state.map_loaded) {
    ir_map_free(&g_state.map);
    g_state.map_loaded = false;
  }
  re9_assets_shutdown();
  item_atlas_shutdown();
  if (g_fons) {
    sfons_destroy(g_fons);
    g_fons = NULL;
  }
  g_ui_font = FONS_INVALID;
  g_ammo_font = FONS_INVALID;
  simgui_shutdown();
  sgl_shutdown();
  sg_shutdown();
}

static void event(const sapp_event* ev) {
  if (ev->type == SAPP_EVENTTYPE_QUIT_REQUESTED) {
    if ((g_state.map_loaded && g_state.map.modified) || g_state.map_modified) {
      sapp_cancel_quit();
      g_state.show_quit_modal = true;
      reset_input_state();
    }
    return;
  }

  if (ev->type == SAPP_EVENTTYPE_UNFOCUSED ||
      ev->type == SAPP_EVENTTYPE_SUSPENDED) {
    reset_input_state();
  }
  if (ev->type == SAPP_EVENTTYPE_FOCUSED ||
      ev->type == SAPP_EVENTTYPE_RESUMED) {
    g_input.force_cursor_sync = true;
    const float fdpi = g_state.dpi_scale > 0.0f ? g_state.dpi_scale : 1.0f;
    if (ev->mouse_x > 0.0f || ev->mouse_y > 0.0f) {
      g_state.mouse_x = ev->mouse_x / fdpi;
      g_state.mouse_y = ev->mouse_y / fdpi;
      g_state.mouse_seen = true;
    }
  }
  if (ev->type == SAPP_EVENTTYPE_KEY_UP) {
    (void)set_move_key(ev->key_code, false);
    (void)set_zoom_key(ev->key_code, false);
    if (ev->key_code == SAPP_KEYCODE_LEFT_SHIFT ||
        ev->key_code == SAPP_KEYCODE_RIGHT_SHIFT) {
      g_input.run_held = false;
    }
  }

  const float dpi = g_state.dpi_scale > 0.0f ? g_state.dpi_scale : 1.0f;
  const float mouse_x = ev->mouse_x / dpi;
  const float mouse_y = ev->mouse_y / dpi;
  const bool mouse_event =
      ev->type == SAPP_EVENTTYPE_MOUSE_DOWN ||
      ev->type == SAPP_EVENTTYPE_MOUSE_UP ||
      ev->type == SAPP_EVENTTYPE_MOUSE_MOVE ||
      ev->type == SAPP_EVENTTYPE_MOUSE_SCROLL ||
      ev->type == SAPP_EVENTTYPE_MOUSE_ENTER;
  if (mouse_event) {
    const float mdx = mouse_x - g_state.mouse_x;
    const float mdy = mouse_y - g_state.mouse_y;
    if ((ev->type == SAPP_EVENTTYPE_MOUSE_MOVE &&
         (mdx * mdx + mdy * mdy) >= 0.25f) ||
        ev->type == SAPP_EVENTTYPE_MOUSE_DOWN ||
        ev->type == SAPP_EVENTTYPE_MOUSE_SCROLL) {
      g_input.mouse_move_timer = 2.0f;
    }
    if (ev->type == SAPP_EVENTTYPE_MOUSE_ENTER) {
      g_input.force_cursor_sync = true;
    }
    g_state.mouse_x = mouse_x;
    g_state.mouse_y = mouse_y;
    g_state.mouse_seen = true;
  }
  if (ev->type == SAPP_EVENTTYPE_MOUSE_LEAVE) {
    g_state.mouse_seen = false;
  }

  const bool modal_open = g_state.show_quit_modal;
  const bool want_text_input = igGetIO()->WantTextInput;
  const bool over_editor =
      g_state.debug_open &&
      g_state.editor_x1 > g_state.editor_x0 &&
      mouse_x >= g_state.editor_x0 && mouse_x <= g_state.editor_x1 &&
      mouse_y >= g_state.editor_y0 && mouse_y <= g_state.editor_y1;
  const bool over_inventory =
      g_state.inventory_open &&
      g_state.inv_x1 > g_state.inv_x0 &&
      mouse_x >= g_state.inv_x0 && mouse_x <= g_state.inv_x1 &&
      mouse_y >= g_state.inv_y0 && mouse_y <= g_state.inv_y1;
  if (ev->type == SAPP_EVENTTYPE_MOUSE_MOVE &&
      g_state.debug_open && !over_editor && !over_inventory) {
    /* Clear the previous frame's ImGui hover flag when leaving the editor so
       an immediate click on the map is not dropped by the one-frame lag. */
    g_state.imgui_wants_mouse = false;
  }
  const bool imgui_blocks_mouse =
      modal_open || g_state.inventory_open ||
      (g_state.debug_open &&
       (over_editor || g_state.imgui_wants_mouse));
  const bool imgui_blocks_keys =
      modal_open || want_text_input;
  const bool play_controls_allowed =
      g_state.mode == IR_MODE_PLAY && !modal_open && !want_text_input &&
      !g_state.inventory_open && !imgui_blocks_keys;
  if (g_state.mode == IR_MODE_PLAN || modal_open || want_text_input ||
      g_state.inventory_open) {
    clear_move_keys();
  }
  if (ev->type == SAPP_EVENTTYPE_KEY_DOWN && !ev->key_repeat &&
      !modal_open && !want_text_input && !g_state.inventory_open) {
    (void)set_zoom_key(ev->key_code, true);
  }
  if (ev->type == SAPP_EVENTTYPE_KEY_DOWN && !ev->key_repeat &&
      play_controls_allowed) {
    if (ev->key_code == SAPP_KEYCODE_LEFT_SHIFT ||
        ev->key_code == SAPP_KEYCODE_RIGHT_SHIFT) {
      g_input.run_held = true;
      if (!g_input.aim_held && !g_state.aim.active &&
          g_state.aim.shoot_lock_timer <= 0.0f) {
        player_latch_run(&g_state.player);
      }
    }
    if (set_move_key(ev->key_code, true)) {
      if (g_state.player.auto_nav) {
        player_auto_cancel(&g_state.player);
      }
    }
  }

  if (ev->type == SAPP_EVENTTYPE_KEY_DOWN && !ev->key_repeat) {
    const bool ctrl = (ev->modifiers & SAPP_MODIFIER_CTRL) != 0;
    if (ev->key_code == SAPP_KEYCODE_F1) {
      g_state.debug_open = !g_state.debug_open;
      g_state.plan.dragging = false;
      g_state.plan.drag_index = -1;
      reset_input_state();
    } else if (ev->key_code == SAPP_KEYCODE_GRAVE_ACCENT &&
               !want_text_input && !modal_open) {
      g_state.debug_open = !g_state.debug_open;
      g_state.plan.dragging = false;
      g_state.plan.drag_index = -1;
      reset_input_state();
    } else if (ev->key_code == SAPP_KEYCODE_F11 &&
               !want_text_input && !modal_open) {
      sapp_toggle_fullscreen();
      reset_input_state();
    } else if (ctrl && ev->key_code == SAPP_KEYCODE_S &&
               g_state.debug_open && !modal_open && !want_text_input) {
      (void)app_state_save_map(&g_state);
    } else if (!imgui_blocks_keys) {
      switch (ev->key_code) {
        case SAPP_KEYCODE_I:
        case SAPP_KEYCODE_TAB:
          g_state.inventory_open = !g_state.inventory_open;
          if (!g_state.inventory_open) {
            g_state.inventory.combine_source_slot = -1;
            g_state.inventory.move_source_slot = -1;
          }
          reset_input_state();
          break;
        case SAPP_KEYCODE_E:
        case SAPP_KEYCODE_F:
        case SAPP_KEYCODE_X:
          if (!g_state.inventory_open && g_state.mode == IR_MODE_PLAY) {
            int32_t pick = g_state.nearby_item_id;
            if (pick < 0 && g_state.hovered_item_id >= 0 &&
                (uint32_t)g_state.hovered_item_id < g_state.item_world.count) {
              const IrMapItem* hit = &g_state.item_world.items[g_state.hovered_item_id];
              if (items_is_visible(&g_state.item_world, hit) &&
                  hit->floor_id == g_state.player.floor_id &&
                  hypotf(hit->x - g_state.player.x, hit->y - g_state.player.y) <=
                      IR_ITEM_PICKUP_RADIUS) {
                pick = g_state.hovered_item_id;
              }
            }
            if (pick >= 0 && (uint32_t)pick < g_state.item_world.count) {
              const uint16_t pick_def = g_state.item_world.items[pick].def_id;
              if (inventory_pickup_map_item(&g_state.inventory,
                                            &g_state.item_world, pick)) {
                (void)map_reveal_apply_map_item(&g_state.map_reveal, pick_def);
              }
            }
          }
          break;
        case SAPP_KEYCODE_P:
          if (g_state.inventory_open) {
            break;
          }
          if (g_state.mode == IR_MODE_PLAY) {
            player_auto_cancel(&g_state.player);
            g_state.mode = IR_MODE_PLAN;
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
            reset_input_state();
          } else if (g_state.mode == IR_MODE_PLAN) {
            g_state.mode = IR_MODE_PLAY;
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
            reset_input_state();
          }
          break;
        case SAPP_KEYCODE_ESCAPE:
          if (g_state.inventory_open) {
            g_state.inventory_open = false;
            g_state.inventory.combine_source_slot = -1;
            g_state.inventory.move_source_slot = -1;
            reset_input_state();
          } else if (g_state.mode == IR_MODE_PLAN) {
            g_state.mode = IR_MODE_PLAY;
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
            reset_input_state();
          }
          break;
        case SAPP_KEYCODE_SPACE:
          if (g_state.mode == IR_MODE_PLAN) {
            if (plan_mode_try_start_navigation(&g_state)) {
              g_state.plan.dragging = false;
              g_state.plan.drag_index = -1;
              reset_input_state();
            }
          } else if (g_state.mode == IR_MODE_PLAY) {
            if (g_state.player.auto_nav) {
              player_auto_toggle_pause(&g_state.player);
            } else {
              plan_mode_rebuild_route(&g_state);
              if (plan_mode_can_start(&g_state)) {
                player_auto_start(&g_state.player, &g_state.route);
              }
            }
          }
          break;
        case SAPP_KEYCODE_BACKSPACE:
          if (g_state.mode == IR_MODE_PLAN &&
              g_state.plan.waypoint_count > 0) {
            plan_mode_delete_waypoint(&g_state,
                                      g_state.plan.waypoint_count - 1);
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
          }
          break;
        case SAPP_KEYCODE_C:
          if (g_state.mode == IR_MODE_PLAN) {
            plan_mode_clear_waypoints(&g_state);
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
            reset_input_state();
          }
          break;
        case SAPP_KEYCODE_R:
          if (g_state.mode == IR_MODE_PLAY && !g_state.inventory_open &&
              !modal_open) {
            (void)aim_try_reload(&g_state);
          }
          break;
        case SAPP_KEYCODE_HOME:
          if (g_state.map_loaded &&
              g_state.active_floor != g_state.player.floor_id &&
              g_state.player.floor_id < g_state.map.floor_count) {
            app_state_select_floor(&g_state, g_state.player.floor_id);
          }
          camera_reset_smooth(&g_state.camera, true,
                              g_state.player.x, g_state.player.y);
          break;
        case SAPP_KEYCODE_UP:
          quick_switch_press(&g_state, IR_QS_DIR_UP);
          break;
        case SAPP_KEYCODE_RIGHT:
          quick_switch_press(&g_state, IR_QS_DIR_RIGHT);
          break;
        case SAPP_KEYCODE_DOWN:
          quick_switch_press(&g_state, IR_QS_DIR_DOWN);
          break;
        case SAPP_KEYCODE_LEFT:
          quick_switch_press(&g_state, IR_QS_DIR_LEFT);
          break;
        case SAPP_KEYCODE_PAGE_UP:
        case SAPP_KEYCODE_RIGHT_BRACKET:
          if (!g_state.inventory_open) {
            select_floor_step(&g_state, 1);
          }
          break;
        case SAPP_KEYCODE_PAGE_DOWN:
        case SAPP_KEYCODE_LEFT_BRACKET:
          if (!g_state.inventory_open) {
            select_floor_step(&g_state, -1);
          }
          break;
        case SAPP_KEYCODE_1:
          app_state_select_floor(&g_state, 0);
          break;
        case SAPP_KEYCODE_2:
          app_state_select_floor(&g_state, 1);
          break;
        case SAPP_KEYCODE_3:
          app_state_select_floor(&g_state, 2);
          break;
        default:
          break;
      }
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_DOWN &&
             ev->mouse_button == SAPP_MOUSEBUTTON_LEFT) {
    if (!imgui_blocks_mouse) {
      bool consumed = false;
      if (g_state.mode == IR_MODE_PLAY && !g_state.inventory_open &&
          !modal_open && (g_input.aim_held || g_state.aim.active)) {
        aim_try_fire(&g_state);
        consumed = true;
      }
      if (!consumed && !g_state.debug_open) {
        const int hit = render_hud_hit_test(&g_state.camera, mouse_x, mouse_y);
        if (hit != IR_HUD_HIT_NONE) {
          g_input.hud_capture = true;
          g_input.pan_pressed = false;
          g_input.panning = false;
          if (hit >= 0) {
            app_state_select_floor(&g_state, (uint32_t)hit);
          } else if (hit == IR_HUD_HIT_FLOOR_UP) {
            select_floor_step(&g_state, 1);
          } else if (hit == IR_HUD_HIT_FLOOR_DOWN) {
            select_floor_step(&g_state, -1);
          } else if (hit == IR_HUD_HIT_ZOOM_IN) {
            float fx0 = 0.0f;
            float fy0 = 0.0f;
            float fx1 = 0.0f;
            float fy1 = 0.0f;
            camera_map_frame_rect(&g_state.camera, &fx0, &fy0, &fx1, &fy1);
            camera_zoom_at_screen(&g_state.camera, (fx0 + fx1) * 0.5f,
                                  (fy0 + fy1) * 0.5f, 1.5f);
          } else if (hit == IR_HUD_HIT_ZOOM_OUT) {
            float fx0 = 0.0f;
            float fy0 = 0.0f;
            float fx1 = 0.0f;
            float fy1 = 0.0f;
            camera_map_frame_rect(&g_state.camera, &fx0, &fy0, &fx1, &fy1);
            camera_zoom_at_screen(&g_state.camera, (fx0 + fx1) * 0.5f,
                                  (fy0 + fy1) * 0.5f, -1.5f);
          } else if (hit == IR_HUD_HIT_INV) {
            g_state.inventory_open = !g_state.inventory_open;
          } else if (hit == IR_HUD_HIT_PLAN) {
            if (!g_state.inventory_open) {
              if (g_state.mode == IR_MODE_PLAY) {
                player_auto_cancel(&g_state.player);
                g_state.mode = IR_MODE_PLAN;
              } else {
                g_state.mode = IR_MODE_PLAY;
              }
              g_state.plan.dragging = false;
              g_state.plan.drag_index = -1;
              reset_input_state();
            }
          } else if (hit == IR_HUD_HIT_DEBUG) {
            g_state.debug_open = !g_state.debug_open;
            g_state.plan.dragging = false;
            g_state.plan.drag_index = -1;
            reset_input_state();
          }
          consumed = true;
        }
      }
      if (!consumed && g_state.mode == IR_MODE_PLAN) {
        const int wp =
            (int)plan_mode_pick_waypoint_screen(&g_state, mouse_x, mouse_y);
        if (wp >= 0) {
          g_input.plan_drag_wp = true;
          g_input.plan_drag_idx = wp;
          g_input.plan_press = false;
          g_input.pan_pressed = false;
          g_input.panning = false;
          g_input.hud_capture = false;
          g_state.plan.dragging = true;
          g_state.plan.drag_index = wp;
          g_state.plan.hover_index = wp;
          consumed = true;
        } else {
          g_input.plan_press = true;
          g_input.pan_pressed = true;
          g_input.panning = false;
          g_input.press_x = mouse_x;
          g_input.press_y = mouse_y;
          g_input.last_x = mouse_x;
          g_input.last_y = mouse_y;
          consumed = true;
        }
      }
      if (!consumed) {
        g_input.hud_capture = false;
        g_input.pan_pressed = true;
        g_input.panning = false;
        g_input.press_x = mouse_x;
        g_input.press_y = mouse_y;
        g_input.last_x = mouse_x;
        g_input.last_y = mouse_y;
      }
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_DOWN &&
             ev->mouse_button == SAPP_MOUSEBUTTON_MIDDLE) {
    if (!imgui_blocks_mouse && !g_state.inventory_open && !modal_open) {
      if (g_state.map_loaded &&
          g_state.active_floor != g_state.player.floor_id &&
          g_state.player.floor_id < g_state.map.floor_count) {
        app_state_select_floor(&g_state, g_state.player.floor_id);
      }
      camera_reset_smooth(&g_state.camera, true,
                          g_state.player.x, g_state.player.y);
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_DOWN &&
             ev->mouse_button == SAPP_MOUSEBUTTON_RIGHT) {
    if (!imgui_blocks_mouse && g_state.mode == IR_MODE_PLAY &&
        !g_state.inventory_open && !modal_open) {
      const bool over_hud_now =
          !g_state.debug_open &&
          render_hud_hit_test(&g_state.camera, mouse_x, mouse_y) !=
              IR_HUD_HIT_NONE;
      if (!over_hud_now) {
        g_input.aim_held = true;
        g_input.pan_pressed = false;
        g_input.panning = false;
        if (g_state.player.auto_nav) {
          player_auto_cancel(&g_state.player);
        }
        if (!g_state.aim.shot_anim_active &&
            g_state.aim.reaim_cooldown <= 0.0f) {
          aim_begin(&g_state, mouse_x, mouse_y);
        }
      }
    } else if (!imgui_blocks_mouse && g_state.mode == IR_MODE_PLAN) {
      const int wp =
          (int)plan_mode_pick_waypoint_screen(&g_state, mouse_x, mouse_y);
      if (wp >= 0) {
        plan_mode_delete_waypoint(&g_state, (int32_t)wp);
        g_state.plan.dragging = false;
        g_state.plan.drag_index = -1;
        g_input.plan_drag_wp = false;
        g_input.plan_press = false;
        g_input.pan_pressed = false;
        g_input.panning = false;
      }
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_UP &&
             ev->mouse_button == SAPP_MOUSEBUTTON_RIGHT) {
    g_input.aim_held = false;
    if (!g_state.aim.shot_anim_active) {
      g_state.aim.active = false;
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_UP &&
             ev->mouse_button == SAPP_MOUSEBUTTON_LEFT) {
    if (g_state.mode == IR_MODE_PLAN && g_input.plan_drag_wp) {
      float wx = 0.0f;
      float wy = 0.0f;
      camera_screen_to_world(&g_state.camera, mouse_x, mouse_y, &wx, &wy);
      (void)plan_mode_move_waypoint(&g_state, g_input.plan_drag_idx, wx, wy);
      g_state.plan.dragging = false;
      g_state.plan.drag_index = -1;
      g_input.plan_drag_wp = false;
      g_input.plan_drag_idx = -1;
      g_input.plan_press = false;
      g_input.pan_pressed = false;
      g_input.panning = false;
      g_input.hud_capture = false;
    } else {
    if (!modal_open && !g_state.inventory_open &&
        g_state.mode == IR_MODE_PLAY &&
        g_input.pan_pressed && !g_input.panning && !g_input.hud_capture) {
      const float tdx = mouse_x - g_input.press_x;
      const float tdy = mouse_y - g_input.press_y;
      if (tdx * tdx + tdy * tdy <= 25.0f) {
        bool picked_item = false;
        const int32_t item_hit =
            render_map_pick_item(&g_state, mouse_x, mouse_y);
        if (item_hit >= 0 && (uint32_t)item_hit < g_state.item_world.count) {
          const IrMapItem* it = &g_state.item_world.items[item_hit];
          if (items_is_visible(&g_state.item_world, it) &&
              it->floor_id == g_state.player.floor_id &&
              hypotf(it->x - g_state.player.x, it->y - g_state.player.y) <=
                  IR_ITEM_PICKUP_RADIUS) {
            const uint16_t pick_def = it->def_id;
            if (inventory_pickup_map_item(&g_state.inventory,
                                          &g_state.item_world, item_hit)) {
              (void)map_reveal_apply_map_item(&g_state.map_reveal, pick_def);
            }
            picked_item = true;
          }
        }
        if (!picked_item && g_state.debug_open) {
          g_state.selected_door_id =
              render_map_pick_door(&g_state, mouse_x, mouse_y);
        }
      }
    }
    if (g_state.mode == IR_MODE_PLAN && g_input.plan_press &&
        !g_input.panning && !g_input.hud_capture && !modal_open) {
      float wx = 0.0f;
      float wy = 0.0f;
      camera_screen_to_world(&g_state.camera, mouse_x, mouse_y, &wx, &wy);
      const int32_t added = plan_mode_add_waypoint_world(
          &g_state, (uint8_t)g_state.active_floor, wx, wy);
      if (added >= 0) {
        g_state.plan.hover_index = added;
      }
    }
    g_input.pan_pressed = false;
    g_input.panning = false;
    g_input.hud_capture = false;
    g_input.plan_press = false;
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_MOVE) {
    if (g_state.mode == IR_MODE_PLAN && g_input.plan_drag_wp) {
      float wx = 0.0f;
      float wy = 0.0f;
      camera_screen_to_world(&g_state.camera, mouse_x, mouse_y, &wx, &wy);
      (void)plan_mode_move_waypoint(&g_state, g_input.plan_drag_idx, wx, wy);
      g_state.plan.hover_index = g_input.plan_drag_idx;
    } else if (g_input.pan_pressed && !g_input.hud_capture) {
      if (!g_input.panning) {
        const float tdx = mouse_x - g_input.press_x;
        const float tdy = mouse_y - g_input.press_y;
        if (tdx * tdx + tdy * tdy > 25.0f) {
          g_input.panning = true;
          g_input.last_x = g_input.press_x;
          g_input.last_y = g_input.press_y;
        }
      }
      if (g_input.panning) {
        const float dx = mouse_x - g_input.last_x;
        const float dy = mouse_y - g_input.last_y;
        camera_pan_screen_delta(&g_state.camera, dx, dy);
        g_input.last_x = mouse_x;
        g_input.last_y = mouse_y;
      }
    }
    if (g_state.mode == IR_MODE_PLAN && !g_input.plan_drag_wp &&
        !g_input.panning) {
      g_state.plan.hover_index = plan_mode_pick_waypoint_screen(
          &g_state, mouse_x, mouse_y);
    }
  } else if (ev->type == SAPP_EVENTTYPE_MOUSE_SCROLL) {
    if (!imgui_blocks_mouse) {
      camera_zoom_at_screen(&g_state.camera, mouse_x, mouse_y, ev->scroll_y);
    }
  } else if (ev->type == SAPP_EVENTTYPE_RESIZED) {
    const float new_dpi = sapp_dpi_scale();
    if (new_dpi > 0.0f) {
      g_state.dpi_scale = new_dpi;
    }
    camera_set_viewport(&g_state.camera, (float)ev->framebuffer_width,
                        (float)ev->framebuffer_height, g_state.dpi_scale);
  }

  if (g_state.debug_open || g_state.show_quit_modal || g_state.inventory_open) {
    simgui_handle_event(ev);
  }
}

sapp_desc sokol_main(int argc, char* argv[]) {
  bool custom = IR_CUSTOM_MAP_DEFAULT != 0;
  for (int i = 1; i < argc; ++i) {
    if (argv[i] != NULL && strcmp(argv[i], "--custom") == 0) {
      custom = true;
    } else if (argv[i] != NULL && strcmp(argv[i], "--original") == 0) {
      custom = false;
    }
  }
  g_state.custom_map_mode = custom;
  return (sapp_desc){
    .init_cb = init,
    .frame_cb = frame,
    .cleanup_cb = cleanup,
    .event_cb = event,
    .width = 1600,
    .height = 900,
    .fullscreen = true,
    .sample_count = 4,
    .swap_interval = 1,
    .high_dpi = true,
    .window_title = custom
                        ? "Ink Ribbon \xE2\x80\x94 Care Center (Custom)"
                        : "Ink Ribbon \xE2\x80\x94 Care Center",
    .logger.func = slog_func,
  };
}
