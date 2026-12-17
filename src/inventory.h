#ifndef IR_INVENTORY_H
#define IR_INVENTORY_H

#include <stdbool.h>
#include <stdint.h>

#include "items.h"

#define IR_INV_COLS 4u
#define IR_INV_BASE_ROWS 4u
#define IR_INV_BASE_SLOTS (IR_INV_COLS * IR_INV_BASE_ROWS)
#define IR_INV_MAX_ROWS 6u
#define IR_INV_MAX_SLOTS (IR_INV_COLS * IR_INV_MAX_ROWS)

/* Quick-weapon-switch D-pad arm indices (matching RE9 cross layout). */
enum {
  IR_QS_DIR_UP = 0,
  IR_QS_DIR_RIGHT = 1,
  IR_QS_DIR_DOWN = 2,
  IR_QS_DIR_LEFT = 3,
  IR_QS_DIR_COUNT = 4,
  IR_QS_SUB_COUNT = 2
};

typedef struct IrInvSlot {
  bool occupied;
  uint16_t def_id;
  uint16_t quantity;
  uint16_t loaded_ammo;
  bool equipped;
  bool upgraded;
} IrInvSlot;

typedef struct IrInventory {
  IrInvSlot slots[IR_INV_MAX_SLOTS];
  uint32_t capacity;

  int32_t health;
  int32_t max_health;
  uint32_t blood_samples;
  uint32_t blood_capacity;

  bool has_blood_collector;
  bool molotov_recipe_unlocked;
  bool stabilizer_applied;
  bool chairman_code_revealed;
  uint32_t ink_ribbons_used;
  uint32_t items_collected;

  int32_t selected_slot;
  int32_t combine_source_slot;
  int32_t move_source_slot;
  bool examining;

  char status_msg[160];
  float status_timer;
} IrInventory;

void inventory_init(IrInventory* inv);
void inventory_tick(IrInventory* inv, float dt);

/* Add item directly (used by map pickup and tests). Returns true if added/harvested. */
bool inventory_add_item(IrInventory* inv, uint16_t def_id, uint16_t quantity);

/* Collect a map item instance into the inventory. */
bool inventory_pickup_map_item(IrInventory* inv, IrItemWorld* world,
                               int32_t map_item_idx);

/* Count currently occupied slots. */
uint32_t inventory_used_slots(const IrInventory* inv);

/* Authentic Resident Evil Requiem inventory actions. */
bool inventory_use_slot(IrInventory* inv, int32_t slot_idx);
bool inventory_equip_slot(IrInventory* inv, int32_t slot_idx);
bool inventory_select_equipped_weapon(IrInventory* inv, int32_t slot_idx);
const IrInvSlot* inventory_get_equipped_weapon(const IrInventory* inv);
bool inventory_fire_equipped_weapon(IrInventory* inv);
bool inventory_can_reload_equipped(const IrInventory* inv);
bool inventory_reload_equipped_weapon(IrInventory* inv);
float inventory_get_weapon_reload_time(uint16_t weapon_def_id);
uint32_t inventory_count_reserve_ammo(const IrInventory* inv,
                                      uint16_t weapon_def_id);
bool inventory_get_weapon_hud_uv(uint16_t weapon_def_id,
                                 float* u0, float* v0,
                                 float* u1, float* v1,
                                 float* out_aspect);
void inventory_get_flashlight_hud_uv(float* u0, float* v0,
                                     float* u1, float* v1,
                                     float* out_aspect);
void inventory_sync_quick_slots(const IrInventory* inv,
                                int32_t quick_slots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT]);
bool inventory_quick_switch_step(
    IrInventory* inv,
    int32_t quick_slots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT],
    bool was_open, int32_t* active_dir, int32_t* active_sub,
    int32_t pressed_dir, bool* flashlight_on);
bool inventory_can_combine(const IrInventory* inv, int32_t slot_a,
                           int32_t slot_b, const char** out_preview);
bool inventory_combine_slots(IrInventory* inv, int32_t slot_a, int32_t slot_b);
bool inventory_discard_slot(IrInventory* inv, int32_t slot_idx);
bool inventory_swap_slots(IrInventory* inv, int32_t slot_a, int32_t slot_b);

/* Health helper (allows testing/simulating damage & healing). */
void inventory_damage_player(IrInventory* inv, int32_t amount);
const char* inventory_health_condition(const IrInventory* inv);

#endif
