#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "inventory.h"
#include "items_data.h"

static void inv_set_status(IrInventory* inv, const char* msg) {
  if (inv == NULL || msg == NULL) {
    return;
  }
  snprintf(inv->status_msg, sizeof(inv->status_msg), "%s", msg);
  inv->status_timer = 3.5f;
}

static void inv_clear_slot(IrInvSlot* s) {
  memset(s, 0, sizeof(*s));
}

static bool inv_valid_occupied(const IrInventory* inv, int32_t idx) {
  return inv != NULL && idx >= 0 && (uint32_t)idx < inv->capacity &&
         inv->slots[idx].occupied;
}

static void inv_consume_one(IrInventory* inv, int32_t idx) {
  if (!inv_valid_occupied(inv, idx)) {
    return;
  }
  IrInvSlot* s = &inv->slots[idx];
  if (s->quantity > 1u) {
    s->quantity -= 1u;
  } else {
    inv_clear_slot(s);
    if (inv->selected_slot == idx) {
      inv->examining = false;
    }
  }
}

void inventory_init(IrInventory* inv) {
  if (inv == NULL) {
    return;
  }
  memset(inv, 0, sizeof(*inv));
  inv->capacity = IR_INV_BASE_SLOTS;
  inv->health = 100;
  inv->max_health = 100;
  inv->blood_samples = 0;
  inv->blood_capacity = 100;
  inv->selected_slot = -1;
  inv->combine_source_slot = -1;
  inv->move_source_slot = -1;
  inv->examining = false;
}

void inventory_tick(IrInventory* inv, float dt) {
  if (inv == NULL || !(dt > 0.0f)) {
    return;
  }
  if (inv->status_timer > 0.0f) {
    inv->status_timer -= dt;
    if (inv->status_timer < 0.0f) {
      inv->status_timer = 0.0f;
    }
  }
}

uint32_t inventory_used_slots(const IrInventory* inv) {
  if (inv == NULL) {
    return 0u;
  }
  uint32_t count = 0u;
  for (uint32_t i = 0; i < inv->capacity && i < IR_INV_MAX_SLOTS; ++i) {
    if (inv->slots[i].occupied) {
      count += 1u;
    }
  }
  return count;
}

bool inventory_add_item(IrInventory* inv, uint16_t def_id, uint16_t quantity) {
  if (inv == NULL || quantity == 0u) {
    return false;
  }
  const IrItemDef* def = items_get_def(def_id);
  if (def == NULL) {
    return false;
  }

  /* Infected Blood harvests straight into Blood Collector microsamples. */
  if (def_id == IR_ITEM_INFECTED_BLOOD) {
    if (inv->blood_samples >= inv->blood_capacity) {
      inv_set_status(inv, "Blood Collector is full.");
      return false;
    }
    uint32_t added = quantity;
    if (inv->blood_samples + added > inv->blood_capacity) {
      added = inv->blood_capacity - inv->blood_samples;
    }
    inv->blood_samples += added;
    char buf[160];
    snprintf(buf, sizeof(buf), "Harvested +%u Infected Blood (%u/%u).",
             (unsigned)added, (unsigned)inv->blood_samples,
             (unsigned)inv->blood_capacity);
    inv_set_status(inv, buf);
    return true;
  }

  uint16_t remaining = quantity;

  /* 1. Try stacking into existing slots of the same item type. */
  if (def->max_stack > 1u) {
    for (uint32_t i = 0; i < inv->capacity && remaining > 0u; ++i) {
      IrInvSlot* s = &inv->slots[i];
      if (s->occupied && s->def_id == def_id && s->quantity < def->max_stack) {
        const uint16_t space = (uint16_t)(def->max_stack - s->quantity);
        const uint16_t take = remaining < space ? remaining : space;
        s->quantity = (uint16_t)(s->quantity + take);
        remaining = (uint16_t)(remaining - take);
      }
    }
  }

  /* 2. Check if enough empty slots exist for any remaining quantity. */
  if (remaining > 0u) {
    const uint16_t per_slot = def->max_stack > 0u ? def->max_stack : 1u;
    const uint32_t needed = ((uint32_t)remaining + per_slot - 1u) / per_slot;
    uint32_t free_slots = 0u;
    for (uint32_t i = 0; i < inv->capacity; ++i) {
      if (!inv->slots[i].occupied) {
        free_slots += 1u;
      }
    }
    if (free_slots < needed) {
      if (remaining < quantity) {
        /* Partially stacked. */
        char buf[160];
        snprintf(buf, sizeof(buf), "Collected partial %s (inventory full).",
                 def->name);
        inv_set_status(inv, buf);
        return true;
      }
      inv_set_status(inv, "Inventory full! Use, combine, or discard an item.");
      return false;
    }

    for (uint32_t i = 0; i < inv->capacity && remaining > 0u; ++i) {
      IrInvSlot* s = &inv->slots[i];
      if (!s->occupied) {
        const uint16_t take = remaining < per_slot ? remaining : per_slot;
        inv_clear_slot(s);
        s->occupied = true;
        s->def_id = def_id;
        s->quantity = take;
        if (def->category == IR_ITEM_CAT_WEAPON && def->mag_capacity > 0u) {
          s->loaded_ammo = def->mag_capacity;
        }
        remaining = (uint16_t)(remaining - take);
      }
    }
  }

  if (def_id == IR_ITEM_BLOOD_COLLECTOR) {
    inv->has_blood_collector = true;
  }

  char buf[160];
  if (quantity > 1u) {
    snprintf(buf, sizeof(buf), "Collected %s (x%u).", def->name,
             (unsigned)quantity);
  } else {
    snprintf(buf, sizeof(buf), "Collected %s.", def->name);
  }
  inv_set_status(inv, buf);
  return true;
}

bool inventory_pickup_map_item(IrInventory* inv, IrItemWorld* world,
                               int32_t map_item_idx) {
  if (inv == NULL || world == NULL || map_item_idx < 0 ||
      (uint32_t)map_item_idx >= world->count) {
    return false;
  }
  IrMapItem* it = &world->items[map_item_idx];
  if (it->collected) {
    return false;
  }
  if (!inventory_add_item(inv, it->def_id, it->quantity)) {
    return false;
  }
  it->collected = true;
  inv->items_collected += 1u;
  /* Map pickups are acknowledged in-world by the item disappearing; keep the
     bottom-screen action toast free of the redundant "Collected ..." text. */
  inv->status_msg[0] = '\0';
  inv->status_timer = 0.0f;
  return true;
}

bool inventory_use_slot(IrInventory* inv, int32_t slot_idx) {
  if (!inv_valid_occupied(inv, slot_idx)) {
    return false;
  }
  IrInvSlot* s = &inv->slots[slot_idx];
  const IrItemDef* def = items_get_def(s->def_id);
  if (def == NULL || (def->actions & IR_ITEM_ACT_USE) == 0u) {
    inv_set_status(inv, "This item cannot be used directly.");
    return false;
  }

  /* Recovery herbs and Med Injector */
  if (def->category == IR_ITEM_CAT_RECOVERY && def->heal_amount > 0u) {
    if (inv->health >= inv->max_health) {
      inv_set_status(inv, "Health is already at maximum.");
      return false;
    }
    const int32_t before = inv->health;
    inv->health += (int32_t)def->heal_amount;
    if (inv->health > inv->max_health) {
      inv->health = inv->max_health;
    }
    const int32_t gained = inv->health - before;
    char buf[160];
    snprintf(buf, sizeof(buf), "Used %s (+%d HP, now %d/%d).", def->name,
             (int)gained, (int)inv->health, (int)inv->max_health);
    inv_consume_one(inv, slot_idx);
    inv_set_status(inv, buf);
    return true;
  }

  /* Hip Pouch expands inventory capacity by +2 slots */
  if (s->def_id == IR_ITEM_HIP_POUCH) {
    if (inv->capacity >= IR_INV_MAX_SLOTS) {
      inv_set_status(inv, "Inventory capacity is already maxed.");
      return false;
    }
    inv->capacity += 2u;
    if (inv->capacity > IR_INV_MAX_SLOTS) {
      inv->capacity = IR_INV_MAX_SLOTS;
    }
    inv_consume_one(inv, slot_idx);
    char buf[160];
    snprintf(buf, sizeof(buf), "Equipped Hip Pouch - inventory expanded to %u slots!",
             (unsigned)inv->capacity);
    inv_set_status(inv, buf);
    return true;
  }

  /* Steroids: +25 max HP and full heal */
  if (s->def_id == IR_ITEM_STEROIDS) {
    inv->max_health += 25;
    inv->health = inv->max_health;
    inv_consume_one(inv, slot_idx);
    char buf[160];
    snprintf(buf, sizeof(buf), "Used Steroids - Max HP increased to %d!",
             (int)inv->max_health);
    inv_set_status(inv, buf);
    return true;
  }

  /* Stabilizer */
  if (s->def_id == IR_ITEM_STABILIZER) {
    inv->stabilizer_applied = true;
    inv_consume_one(inv, slot_idx);
    inv_set_status(inv, "Used Stabilizer - weapon handling permanently improved.");
    return true;
  }

  /* Override Manual: Blood Collector capacity 100 -> 150 */
  if (s->def_id == IR_ITEM_OVERRIDE_MANUAL) {
    inv->blood_capacity = 150u;
    inv_consume_one(inv, slot_idx);
    inv_set_status(inv, "Read Override Manual - Blood Collector capacity is now 150.");
    return true;
  }

  /* Crafting Recipe: Molotov Cocktail */
  if (s->def_id == IR_ITEM_CRAFTING_RECIPE) {
    inv->molotov_recipe_unlocked = true;
    inv_consume_one(inv, slot_idx);
    inv_set_status(inv, "Learned recipe: Empty Bottle + 60 Blood -> Molotov Cocktail.");
    return true;
  }

  /* Transfusion Bag: pour blood into Blood Collector */
  if (s->def_id == IR_ITEM_TRANSFUSION_BAG) {
    if (inv->blood_samples >= inv->blood_capacity) {
      inv_set_status(inv, "Blood Collector is already full.");
      return false;
    }
    uint32_t added = s->quantity;
    if (inv->blood_samples + added > inv->blood_capacity) {
      added = inv->blood_capacity - inv->blood_samples;
    }
    inv->blood_samples += added;
    inv_clear_slot(s);
    char buf[160];
    snprintf(buf, sizeof(buf), "Extracted +%u Blood from Transfusion Bag (%u/%u).",
             (unsigned)added, (unsigned)inv->blood_samples,
             (unsigned)inv->blood_capacity);
    inv_set_status(inv, buf);
    return true;
  }

  /* Unicorn Trinket Box -> opens into Red Jewel */
  if (s->def_id == IR_ITEM_UNICORN_TRINKET_BOX) {
    s->def_id = IR_ITEM_RED_JEWEL;
    s->quantity = 1u;
    inv_set_status(inv, "Opened Unicorn Trinket Box - obtained Red Jewel!");
    return true;
  }

  /* Organ Transport Box -> unlocks into Artificial Lungs */
  if (s->def_id == IR_ITEM_ORGAN_TRANSPORT_BOX) {
    s->def_id = IR_ITEM_ARTIFICIAL_LUNGS;
    s->quantity = 1u;
    inv_set_status(inv, "Unlocked Organ Transport Box - obtained Artificial Lungs!");
    return true;
  }

  /* Ink Ribbon: record classic save */
  if (s->def_id == IR_ITEM_INK_RIBBON) {
    inv->ink_ribbons_used += 1u;
    inv_consume_one(inv, slot_idx);
    char buf[160];
    snprintf(buf, sizeof(buf), "Used Ink Ribbon at Typewriter (Saves recorded: %u).",
             (unsigned)inv->ink_ribbons_used);
    inv_set_status(inv, buf);
    return true;
  }

  /* Consumable tactical items */
  if (s->def_id == IR_ITEM_HAND_GRENADE ||
      s->def_id == IR_ITEM_MOLOTOV_COCKTAIL ||
      s->def_id == IR_ITEM_BOTTLE_OF_ACID ||
      s->def_id == IR_ITEM_HEMOLYTIC_INJECTOR ||
      s->def_id == IR_ITEM_LOCKPICK) {
    char buf[160];
    snprintf(buf, sizeof(buf), "Used %s.", def->name);
    inv_consume_one(inv, slot_idx);
    inv_set_status(inv, buf);
    return true;
  }

  /* Key items / Floor Plans / Antique Coins */
  char buf[160];
  if (s->def_id == IR_ITEM_CARE_CENTER_WEST_WING_MAP ||
      s->def_id == IR_ITEM_CARE_CENTER_EAST_WING_MAP ||
      s->def_id == IR_ITEM_CARE_CENTER_BASEMENT_FLOOR_PLAN ||
      s->def_id == IR_ITEM_RACCOON_ROUNDUP_MAP_RHODES_HILL) {
    snprintf(buf, sizeof(buf), "Consulted %s.", def->name);
  } else {
    snprintf(buf, sizeof(buf), "Held out %s - use at matching lock or fixture.",
             def->name);
  }
  inv_set_status(inv, buf);
  return true;
}

bool inventory_equip_slot(IrInventory* inv, int32_t slot_idx) {
  if (!inv_valid_occupied(inv, slot_idx)) {
    return false;
  }
  IrInvSlot* s = &inv->slots[slot_idx];
  const IrItemDef* def = items_get_def(s->def_id);
  if (def == NULL || (def->actions & IR_ITEM_ACT_EQUIP) == 0u) {
    inv_set_status(inv, "This item cannot be equipped.");
    return false;
  }

  if (s->equipped) {
    s->equipped = false;
    char buf[160];
    snprintf(buf, sizeof(buf), "Unequipped %s.", def->name);
    inv_set_status(inv, buf);
    return true;
  }

  /* Unequip other items of the same category (one primary weapon at a time). */
  if (def->category == IR_ITEM_CAT_WEAPON) {
    for (uint32_t i = 0; i < inv->capacity; ++i) {
      if (inv->slots[i].occupied && inv->slots[i].equipped) {
        const IrItemDef* other = items_get_def(inv->slots[i].def_id);
        if (other != NULL && other->category == IR_ITEM_CAT_WEAPON) {
          inv->slots[i].equipped = false;
        }
      }
    }
  }
  s->equipped = true;
  char buf[160];
  snprintf(buf, sizeof(buf), "Equipped %s.", def->name);
  inv_set_status(inv, buf);
  return true;
}

static bool inv_is_quick_equippable(const IrItemDef* def) {
  if (def == NULL) {
    return false;
  }
  return def->category == IR_ITEM_CAT_WEAPON ||
         def->id == (uint16_t)IR_ITEM_EMPTY_BOTTLE;
}

static uint16_t inv_ammo_def_for_weapon(uint16_t weapon_def_id) {
  switch (weapon_def_id) {
    case IR_ITEM_REQUIEM:
      return (uint16_t)IR_ITEM_127X55MM_AMMO;
    case IR_ITEM_B934:
    case IR_ITEM_S_AND_S_M232:
      return (uint16_t)IR_ITEM_HANDGUN_AMMO;
    case IR_ITEM_MSBG_500:
      return (uint16_t)IR_ITEM_SHOTGUN_SHELLS;
    case IR_ITEM_CLASSIC_70:
      return (uint16_t)IR_ITEM_RIFLE_AMMO;
    default:
      return 0xFFFFu;
  }
}

bool inventory_select_equipped_weapon(IrInventory* inv, int32_t slot_idx) {
  if (!inv_valid_occupied(inv, slot_idx)) {
    return false;
  }
  IrInvSlot* s = &inv->slots[slot_idx];
  const IrItemDef* def = items_get_def(s->def_id);
  if (!inv_is_quick_equippable(def)) {
    return false;
  }
  const uint32_t limit = inv->capacity < IR_INV_MAX_SLOTS
                             ? inv->capacity
                             : IR_INV_MAX_SLOTS;
  for (uint32_t i = 0; i < limit; ++i) {
    if (inv->slots[i].occupied && inv->slots[i].equipped) {
      const IrItemDef* other = items_get_def(inv->slots[i].def_id);
      if (inv_is_quick_equippable(other)) {
        inv->slots[i].equipped = false;
      }
    }
  }
  s->equipped = true;
  return true;
}

const IrInvSlot* inventory_get_equipped_weapon(const IrInventory* inv) {
  if (inv == NULL) {
    return NULL;
  }
  for (uint32_t i = 0; i < inv->capacity && i < IR_INV_MAX_SLOTS; ++i) {
    const IrInvSlot* s = &inv->slots[i];
    if (s->occupied && s->equipped) {
      const IrItemDef* def = items_get_def(s->def_id);
      if (inv_is_quick_equippable(def)) {
        return s;
      }
    }
  }
  return NULL;
}

bool inventory_fire_equipped_weapon(IrInventory* inv) {
  if (inv == NULL) {
    return false;
  }
  for (uint32_t i = 0; i < inv->capacity && i < IR_INV_MAX_SLOTS; ++i) {
    IrInvSlot* s = &inv->slots[i];
    if (s->occupied && s->equipped) {
      const IrItemDef* def = items_get_def(s->def_id);
      if (def != NULL && def->category == IR_ITEM_CAT_WEAPON &&
          def->mag_capacity > 0u) {
        if (s->loaded_ammo == 0u) {
          return false;
        }
        s->loaded_ammo -= 1u;
        return true;
      }
    }
  }
  return false;
}

bool inventory_can_reload_equipped(const IrInventory* inv) {
  const IrInvSlot* wep = inventory_get_equipped_weapon(inv);
  if (wep == NULL) {
    return false;
  }
  const IrItemDef* def = items_get_def(wep->def_id);
  if (def == NULL || def->mag_capacity == 0u ||
      wep->loaded_ammo >= def->mag_capacity) {
    return false;
  }
  return inventory_count_reserve_ammo(inv, wep->def_id) > 0u;
}

bool inventory_reload_equipped_weapon(IrInventory* inv) {
  if (inv == NULL) {
    return false;
  }
  const uint32_t limit = inv->capacity < IR_INV_MAX_SLOTS
                             ? inv->capacity
                             : IR_INV_MAX_SLOTS;
  IrInvSlot* wep = NULL;
  for (uint32_t i = 0; i < limit; ++i) {
    IrInvSlot* s = &inv->slots[i];
    if (s->occupied && s->equipped) {
      const IrItemDef* d = items_get_def(s->def_id);
      if (inv_is_quick_equippable(d)) {
        wep = s;
        break;
      }
    }
  }
  if (wep == NULL) {
    return false;
  }
  const IrItemDef* def = items_get_def(wep->def_id);
  if (def == NULL || def->mag_capacity == 0u ||
      wep->loaded_ammo >= def->mag_capacity) {
    return false;
  }
  const uint16_t ammo_def_id = inv_ammo_def_for_weapon(wep->def_id);
  if (ammo_def_id == 0xFFFFu) {
    return false;
  }

  uint16_t need = (uint16_t)(def->mag_capacity - wep->loaded_ammo);
  uint16_t loaded_now = 0u;
  for (uint32_t i = 0; i < limit && need > 0u; ++i) {
    IrInvSlot* s = &inv->slots[i];
    if (!s->occupied || s->def_id != ammo_def_id || s->quantity == 0u) {
      continue;
    }
    const uint16_t take = s->quantity < need ? s->quantity : need;
    wep->loaded_ammo = (uint16_t)(wep->loaded_ammo + take);
    loaded_now = (uint16_t)(loaded_now + take);
    need = (uint16_t)(need - take);
    if (s->quantity > take) {
      s->quantity = (uint16_t)(s->quantity - take);
    } else {
      inv_clear_slot(s);
    }
  }
  return loaded_now > 0u;
}

float inventory_get_weapon_reload_time(uint16_t weapon_def_id) {
  switch (weapon_def_id) {
    case IR_ITEM_REQUIEM:
      return 2.4f;
    case IR_ITEM_B934:
    case IR_ITEM_S_AND_S_M232:
      return 1.6f;
    case IR_ITEM_MSBG_500:
    case IR_ITEM_CLASSIC_70:
      return 2.1f;
    default:
      return 1.8f;
  }
}

uint32_t inventory_count_reserve_ammo(const IrInventory* inv,
                                      uint16_t weapon_def_id) {
  if (inv == NULL) {
    return 0u;
  }
  const uint16_t ammo_def_id = inv_ammo_def_for_weapon(weapon_def_id);
  if (ammo_def_id == 0xFFFFu) {
    return 0u;
  }
  const uint32_t limit = inv->capacity < IR_INV_MAX_SLOTS
                             ? inv->capacity
                             : IR_INV_MAX_SLOTS;
  uint32_t total = 0u;
  for (uint32_t i = 0; i < limit; ++i) {
    const IrInvSlot* s = &inv->slots[i];
    if (s->occupied && s->def_id == ammo_def_id) {
      total += (uint32_t)s->quantity;
    }
  }
  return total;
}

bool inventory_get_weapon_hud_uv(uint16_t weapon_def_id,
                                 float* u0, float* v0,
                                 float* u1, float* v1,
                                 float* out_aspect) {
  float a_u0 = 0.0f;
  float a_v0 = 0.0f;
  float a_u1 = 0.0f;
  float a_v1 = 0.0f;
  float aspect = 1.0f;
  switch (weapon_def_id) {
    case IR_ITEM_REQUIEM:
      a_u0 = 0.000488f;
      a_v0 = 0.704590f;
      a_u1 = 0.062500f;
      a_v1 = 0.734863f;
      aspect = 2.048f;
      break;
    case IR_ITEM_B934:
      a_u0 = 0.196777f;
      a_v0 = 0.639160f;
      a_u1 = 0.243164f;
      a_v1 = 0.676758f;
      aspect = 1.234f;
      break;
    case IR_ITEM_S_AND_S_M232:
      a_u0 = 0.071777f;
      a_v0 = 0.641113f;
      a_u1 = 0.117676f;
      a_v1 = 0.675293f;
      aspect = 1.343f;
      break;
    case IR_ITEM_MSBG_500:
      a_u0 = 0.505859f;
      a_v0 = 0.639648f;
      a_u1 = 0.619629f;
      a_v1 = 0.680664f;
      aspect = 2.774f;
      break;
    case IR_ITEM_CLASSIC_70:
      a_u0 = 0.504395f;
      a_v0 = 0.711426f;
      a_u1 = 0.620605f;
      a_v1 = 0.731934f;
      aspect = 5.667f;
      break;
    case IR_ITEM_HAND_GRENADE:
      a_u0 = 0.019043f;
      a_v0 = 0.758789f;
      a_u1 = 0.047852f;
      a_v1 = 0.802246f;
      aspect = 0.663f;
      break;
    case IR_ITEM_MOLOTOV_COCKTAIL:
      a_u0 = 0.086914f;
      a_v0 = 0.752441f;
      a_u1 = 0.106934f;
      a_v1 = 0.809082f;
      aspect = 0.353f;
      break;
    case IR_ITEM_EMPTY_BOTTLE:
      a_u0 = 0.145508f;
      a_v0 = 0.755859f;
      a_u1 = 0.167969f;
      a_v1 = 0.808594f;
      aspect = 0.426f;
      break;
    case IR_ITEM_HUNTING_KNIFE:
      a_u0 = 0.257812f;
      a_v0 = 0.757324f;
      a_u1 = 0.305176f;
      a_v1 = 0.806152f;
      aspect = 0.970f;
      break;
    case IR_ITEM_BOTTLE_OF_ACID:
      a_u0 = 0.333008f;
      a_v0 = 0.753418f;
      a_u1 = 0.355469f;
      a_v1 = 0.808594f;
      aspect = 0.407f;
      break;
    case IR_ITEM_MAKESHIFT_KNIFE:
      a_u0 = 0.634277f;
      a_v0 = 0.758301f;
      a_u1 = 0.677246f;
      a_v1 = 0.803711f;
      aspect = 0.946f;
      break;
    case IR_ITEM_FIRE_AXE:
      a_u0 = 0.438965f;
      a_v0 = 0.939941f;
      a_u1 = 0.498535f;
      a_v1 = 0.997559f;
      aspect = 1.034f;
      break;
    case IR_ITEM_HEMOLYTIC_INJECTOR:
      a_u0 = 0.522949f;
      a_v0 = 0.129395f;
      a_u1 = 0.540039f;
      a_v1 = 0.182617f;
      aspect = 0.321f;
      break;
    default:
      return false;
  }
  if (u0 != NULL) {
    *u0 = a_u0;
  }
  if (v0 != NULL) {
    *v0 = a_v0;
  }
  if (u1 != NULL) {
    *u1 = a_u1;
  }
  if (v1 != NULL) {
    *v1 = a_v1;
  }
  if (out_aspect != NULL) {
    *out_aspect = aspect;
  }
  return true;
}

void inventory_get_flashlight_hud_uv(float* u0, float* v0,
                                     float* u1, float* v1,
                                     float* out_aspect) {
  if (u0 != NULL) {
    *u0 = 0.253418f;
  }
  if (v0 != NULL) {
    *v0 = 0.148926f;
  }
  if (u1 != NULL) {
    *u1 = 0.308594f;
  }
  if (v1 != NULL) {
    *v1 = 0.163086f;
  }
  if (out_aspect != NULL) {
    *out_aspect = 3.897f;
  }
}

static int32_t inv_preferred_quick_arm(uint16_t def_id) {
  /* Matches RE9 quick-weapon-switch.mp4 default arm grouping:
     Right: heavy/primary firearms (Requiem, MSBG 500, Classic 70)
     Down:  handguns (S&S M232, B934)
     Left:  throwables & sub-weapons (Empty Bottle, Molotov, Grenade, etc.) */
  switch (def_id) {
    case IR_ITEM_REQUIEM:
    case IR_ITEM_MSBG_500:
    case IR_ITEM_CLASSIC_70:
      return IR_QS_DIR_RIGHT;
    case IR_ITEM_S_AND_S_M232:
    case IR_ITEM_B934:
      return IR_QS_DIR_DOWN;
    default:
      return IR_QS_DIR_LEFT;
  }
}

void inventory_sync_quick_slots(
    const IrInventory* inv,
    int32_t quick_slots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT]) {
  if (quick_slots == NULL) {
    return;
  }
  /* Up arm is reserved for the built-in Flashlight slot. */
  quick_slots[IR_QS_DIR_UP][0] = -1;
  quick_slots[IR_QS_DIR_UP][1] = -1;

  if (inv == NULL) {
    for (int32_t d = 1; d < IR_QS_DIR_COUNT; ++d) {
      quick_slots[d][0] = -1;
      quick_slots[d][1] = -1;
    }
    return;
  }

  const uint32_t limit = inv->capacity < IR_INV_MAX_SLOTS
                             ? inv->capacity
                             : IR_INV_MAX_SLOTS;
  bool claimed[IR_INV_MAX_SLOTS];
  memset(claimed, 0, sizeof(claimed));

  /* Validate existing assignments (keep stable order if still valid). */
  for (int32_t d = 1; d < IR_QS_DIR_COUNT; ++d) {
    for (int32_t sub = 0; sub < IR_QS_SUB_COUNT; ++sub) {
      const int32_t idx = quick_slots[d][sub];
      if (idx < 0 || (uint32_t)idx >= limit || !inv->slots[idx].occupied ||
          claimed[idx] ||
          !inv_is_quick_equippable(items_get_def(inv->slots[idx].def_id))) {
        quick_slots[d][sub] = -1;
      } else {
        claimed[idx] = true;
      }
    }
    /* Compact outer slot inward if inner slot became empty. */
    if (quick_slots[d][0] < 0 && quick_slots[d][1] >= 0) {
      quick_slots[d][0] = quick_slots[d][1];
      quick_slots[d][1] = -1;
    }
  }

  /* Auto-assign any newly acquired weapons/throwables into their preferred arm,
     or overflow into the next open arm slot if the preferred arm is full. */
  static const int32_t kArmOrder[3] = {
    IR_QS_DIR_RIGHT, IR_QS_DIR_DOWN, IR_QS_DIR_LEFT
  };
  for (uint32_t i = 0; i < limit; ++i) {
    if (claimed[i] || !inv->slots[i].occupied) {
      continue;
    }
    const IrItemDef* def = items_get_def(inv->slots[i].def_id);
    if (!inv_is_quick_equippable(def)) {
      continue;
    }
    const int32_t pref = inv_preferred_quick_arm(inv->slots[i].def_id);
    bool placed = false;
    for (int32_t sub = 0; sub < IR_QS_SUB_COUNT; ++sub) {
      if (quick_slots[pref][sub] < 0) {
        quick_slots[pref][sub] = (int32_t)i;
        claimed[i] = true;
        placed = true;
        break;
      }
    }
    if (!placed) {
      for (int32_t a = 0; a < 3 && !placed; ++a) {
        const int32_t arm = kArmOrder[a];
        for (int32_t sub = 0; sub < IR_QS_SUB_COUNT; ++sub) {
          if (quick_slots[arm][sub] < 0) {
            quick_slots[arm][sub] = (int32_t)i;
            claimed[i] = true;
            placed = true;
            break;
          }
        }
      }
    }
  }
}

bool inventory_quick_switch_step(
    IrInventory* inv,
    int32_t quick_slots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT],
    bool was_open, int32_t* active_dir, int32_t* active_sub,
    int32_t pressed_dir, bool* flashlight_on) {
  if (quick_slots == NULL || active_dir == NULL || active_sub == NULL ||
      pressed_dir < 0 || pressed_dir >= IR_QS_DIR_COUNT) {
    return false;
  }
  inventory_sync_quick_slots(inv, quick_slots);

  if (!was_open || *active_dir != pressed_dir) {
    *active_dir = pressed_dir;
    *active_sub = 0;
  } else if (pressed_dir == IR_QS_DIR_UP) {
    *active_sub = 0;
  } else {
    *active_sub = (*active_sub == 0) ? 1 : 0;
  }

  if (pressed_dir == IR_QS_DIR_UP) {
    if (flashlight_on != NULL) {
      *flashlight_on = !(*flashlight_on);
    }
    return false;
  }

  const int32_t slot_idx = quick_slots[*active_dir][*active_sub];
  if (inv != NULL && slot_idx >= 0) {
    return inventory_select_equipped_weapon(inv, slot_idx);
  }
  return false;
}

typedef enum CombineKind {
  COMB_NONE = 0,
  COMB_STACK_MERGE,
  COMB_HERB_GG,
  COMB_HERB_GGG,
  COMB_HERB_INJECTOR,
  COMB_BLOOD_MED_INJECTOR,
  COMB_BLOOD_HANDGUN_AMMO,
  COMB_BLOOD_MAGNUM_AMMO,
  COMB_BLOOD_MOLOTOV,
  COMB_BLOOD_INK_RIBBON,
  COMB_BLOOD_HEMOLYTIC,
  COMB_RELOAD_HANDGUN,
  COMB_RELOAD_SHOTGUN,
  COMB_RELOAD_REQUIEM,
  COMB_ATTACH_COMPENSATOR,
  COMB_NOTEBOOK_PENCIL
} CombineKind;

static bool match_pair(uint16_t a, uint16_t b, uint16_t x, uint16_t y) {
  return (a == x && b == y) || (a == y && b == x);
}

static CombineKind classify_combine(const IrInventory* inv, int32_t idx_a,
                                    int32_t idx_b, const char** out_preview) {
  if (out_preview != NULL) {
    *out_preview = NULL;
  }
  if (!inv_valid_occupied(inv, idx_a) || !inv_valid_occupied(inv, idx_b) ||
      idx_a == idx_b) {
    return COMB_NONE;
  }
  const IrInvSlot* sa = &inv->slots[idx_a];
  const IrInvSlot* sb = &inv->slots[idx_b];
  const uint16_t a = sa->def_id;
  const uint16_t b = sb->def_id;
  const IrItemDef* da = items_get_def(a);
  if (da == NULL) {
    return COMB_NONE;
  }

  if (a == IR_ITEM_GREEN_HERB && b == IR_ITEM_GREEN_HERB) {
    if (out_preview != NULL) {
      *out_preview = "Craft Mixed Herb (G+G)";
    }
    return COMB_HERB_GG;
  }
  if (match_pair(a, b, IR_ITEM_MIXED_HERB_GG, IR_ITEM_GREEN_HERB)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Mixed Herb (G+G+G)";
    }
    return COMB_HERB_GGG;
  }
  if (match_pair(a, b, IR_ITEM_GREEN_HERB, IR_ITEM_EMPTY_INJECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Med Injector";
    }
    return COMB_HERB_INJECTOR;
  }
  if (match_pair(a, b, IR_ITEM_GREEN_HERB, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Med Injector (60 Blood)";
    }
    return COMB_BLOOD_MED_INJECTOR;
  }
  if (match_pair(a, b, IR_ITEM_SCRAP, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Handgun Ammo x8 (40 Blood)";
    }
    return COMB_BLOOD_HANDGUN_AMMO;
  }
  if (match_pair(a, b, IR_ITEM_RARE_METAL, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft 12.7x55mm Ammo x2 (80 Blood)";
    }
    return COMB_BLOOD_MAGNUM_AMMO;
  }
  if (match_pair(a, b, IR_ITEM_EMPTY_BOTTLE, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Molotov Cocktail (60 Blood)";
    }
    return COMB_BLOOD_MOLOTOV;
  }
  if (match_pair(a, b, IR_ITEM_INK_RIBBON_TIN, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Ink Ribbon (40 Blood)";
    }
    return COMB_BLOOD_INK_RIBBON;
  }
  if (match_pair(a, b, IR_ITEM_EMPTY_INJECTOR, IR_ITEM_BLOOD_COLLECTOR)) {
    if (out_preview != NULL) {
      *out_preview = "Craft Hemolytic Injector (60 Blood)";
    }
    return COMB_BLOOD_HEMOLYTIC;
  }
  if (match_pair(a, b, IR_ITEM_HANDGUN_AMMO, IR_ITEM_B934) ||
      match_pair(a, b, IR_ITEM_HANDGUN_AMMO, IR_ITEM_S_AND_S_M232)) {
    if (out_preview != NULL) {
      *out_preview = "Reload Handgun";
    }
    return COMB_RELOAD_HANDGUN;
  }
  if (match_pair(a, b, IR_ITEM_SHOTGUN_SHELLS, IR_ITEM_MSBG_500)) {
    if (out_preview != NULL) {
      *out_preview = "Reload MSBG 500";
    }
    return COMB_RELOAD_SHOTGUN;
  }
  if (match_pair(a, b, IR_ITEM_127X55MM_AMMO, IR_ITEM_REQUIEM)) {
    if (out_preview != NULL) {
      *out_preview = "Reload Requiem";
    }
    return COMB_RELOAD_REQUIEM;
  }
  if (match_pair(a, b, IR_ITEM_COMPENSATOR, IR_ITEM_B934) ||
      match_pair(a, b, IR_ITEM_COMPENSATOR, IR_ITEM_S_AND_S_M232)) {
    if (out_preview != NULL) {
      *out_preview = "Attach Compensator";
    }
    return COMB_ATTACH_COMPENSATOR;
  }
  if (match_pair(a, b, IR_ITEM_PENCIL, IR_ITEM_LEATHERBOUND_NOTEBOOK)) {
    if (out_preview != NULL) {
      *out_preview = "Shade page to reveal code";
    }
    return COMB_NOTEBOOK_PENCIL;
  }
  if (a == b && da->max_stack > 1u &&
      (sa->quantity < da->max_stack || sb->quantity < da->max_stack)) {
    if (out_preview != NULL) {
      *out_preview = "Merge Stacks";
    }
    return COMB_STACK_MERGE;
  }
  return COMB_NONE;
}

bool inventory_can_combine(const IrInventory* inv, int32_t slot_a,
                           int32_t slot_b, const char** out_preview) {
  return classify_combine(inv, slot_a, slot_b, out_preview) != COMB_NONE;
}

static bool inv_craft_with_blood(IrInventory* inv, int32_t mat_slot,
                                 uint32_t blood_cost, uint16_t result_def,
                                 uint16_t result_qty, const char* label) {
  if (inv->blood_samples < blood_cost) {
    char buf[160];
    snprintf(buf, sizeof(buf), "Need %u Infected Blood (have %u/%u).",
             (unsigned)blood_cost, (unsigned)inv->blood_samples,
             (unsigned)inv->blood_capacity);
    inv_set_status(inv, buf);
    return false;
  }
  const uint16_t prev_qty = inv->slots[mat_slot].quantity;
  if (prev_qty == 1u) {
    /* Replace material slot directly so crafting works even when full! */
    inv->blood_samples -= blood_cost;
    inv_clear_slot(&inv->slots[mat_slot]);
    inv->slots[mat_slot].occupied = true;
    inv->slots[mat_slot].def_id = result_def;
    inv->slots[mat_slot].quantity = result_qty;
    char buf[160];
    snprintf(buf, sizeof(buf), "Synthesized %s (-%u Blood).", label,
             (unsigned)blood_cost);
    inv_set_status(inv, buf);
    return true;
  }
  /* Material stack > 1: need room to add result item. */
  if (!inventory_add_item(inv, result_def, result_qty)) {
    return false;
  }
  inv->blood_samples -= blood_cost;
  inv_consume_one(inv, mat_slot);
  char buf[160];
  snprintf(buf, sizeof(buf), "Synthesized %s (-%u Blood).", label,
           (unsigned)blood_cost);
  inv_set_status(inv, buf);
  return true;
}

bool inventory_combine_slots(IrInventory* inv, int32_t slot_a, int32_t slot_b) {
  const CombineKind kind = classify_combine(inv, slot_a, slot_b, NULL);
  if (kind == COMB_NONE) {
    inv_set_status(inv, "These items cannot be combined.");
    return false;
  }

  IrInvSlot* sa = &inv->slots[slot_a];
  IrInvSlot* sb = &inv->slots[slot_b];

  switch (kind) {
    case COMB_HERB_GG:
      inv_clear_slot(sb);
      sa->def_id = IR_ITEM_MIXED_HERB_GG;
      sa->quantity = 1u;
      inv_set_status(inv, "Combined into Mixed Herb (G+G).");
      return true;

    case COMB_HERB_GGG:
      inv_clear_slot(sb);
      sa->def_id = IR_ITEM_MIXED_HERB_GGG;
      sa->quantity = 1u;
      inv_set_status(inv, "Combined into Mixed Herb (G+G+G).");
      return true;

    case COMB_HERB_INJECTOR: {
      const int32_t herb = sa->def_id == IR_ITEM_GREEN_HERB ? slot_a : slot_b;
      const int32_t inj = herb == slot_a ? slot_b : slot_a;
      inv_consume_one(inv, inj);
      inv_clear_slot(&inv->slots[herb]);
      inv->slots[herb].occupied = true;
      inv->slots[herb].def_id = IR_ITEM_MED_INJECTOR;
      inv->slots[herb].quantity = 1u;
      inv_set_status(inv, "Crafted Med Injector.");
      return true;
    }

    case COMB_BLOOD_MED_INJECTOR: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 60u, IR_ITEM_MED_INJECTOR, 1u,
                                  "Med Injector");
    }

    case COMB_BLOOD_HANDGUN_AMMO: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 40u, IR_ITEM_HANDGUN_AMMO, 8u,
                                  "Handgun Ammo (x8)");
    }

    case COMB_BLOOD_MAGNUM_AMMO: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 80u, IR_ITEM_127X55MM_AMMO, 2u,
                                  "12.7x55mm Ammo (x2)");
    }

    case COMB_BLOOD_MOLOTOV: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 60u, IR_ITEM_MOLOTOV_COCKTAIL, 1u,
                                  "Molotov Cocktail");
    }

    case COMB_BLOOD_INK_RIBBON: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 40u, IR_ITEM_INK_RIBBON, 1u,
                                  "Ink Ribbon");
    }

    case COMB_BLOOD_HEMOLYTIC: {
      const int32_t mat = sa->def_id == IR_ITEM_BLOOD_COLLECTOR ? slot_b : slot_a;
      return inv_craft_with_blood(inv, mat, 60u, IR_ITEM_HEMOLYTIC_INJECTOR, 1u,
                                  "Hemolytic Injector");
    }

    case COMB_RELOAD_HANDGUN:
    case COMB_RELOAD_SHOTGUN:
    case COMB_RELOAD_REQUIEM: {
      const IrItemDef* da = items_get_def(sa->def_id);
      const int32_t wep_i =
          (da != NULL && da->category == IR_ITEM_CAT_WEAPON) ? slot_a : slot_b;
      const int32_t ammo_i = wep_i == slot_a ? slot_b : slot_a;
      IrInvSlot* wep = &inv->slots[wep_i];
      IrInvSlot* ammo = &inv->slots[ammo_i];
      const IrItemDef* wdef = items_get_def(wep->def_id);
      if (wdef == NULL) {
        return false;
      }
      const uint16_t max_mag = (uint16_t)(wdef->mag_capacity + (wep->upgraded ? 4u : 0u));
      if (wep->loaded_ammo >= max_mag) {
        inv_set_status(inv, "Weapon magazine is already full.");
        return false;
      }
      const uint16_t need = (uint16_t)(max_mag - wep->loaded_ammo);
      const uint16_t load = ammo->quantity < need ? ammo->quantity : need;
      wep->loaded_ammo = (uint16_t)(wep->loaded_ammo + load);
      if (ammo->quantity > load) {
        ammo->quantity = (uint16_t)(ammo->quantity - load);
      } else {
        inv_clear_slot(ammo);
      }
      char buf[160];
      snprintf(buf, sizeof(buf), "Reloaded %s (%u/%u).", wdef->name,
               (unsigned)wep->loaded_ammo, (unsigned)max_mag);
      inv_set_status(inv, buf);
      return true;
    }

    case COMB_ATTACH_COMPENSATOR: {
      const int32_t comp_i = sa->def_id == IR_ITEM_COMPENSATOR ? slot_a : slot_b;
      const int32_t wep_i = comp_i == slot_a ? slot_b : slot_a;
      IrInvSlot* wep = &inv->slots[wep_i];
      if (wep->upgraded) {
        inv_set_status(inv, "Weapon already has a Compensator attached.");
        return false;
      }
      wep->upgraded = true;
      inv_clear_slot(&inv->slots[comp_i]);
      const IrItemDef* wdef = items_get_def(wep->def_id);
      char buf[160];
      snprintf(buf, sizeof(buf), "Attached Compensator to %s!",
               wdef != NULL ? wdef->name : "weapon");
      inv_set_status(inv, buf);
      return true;
    }

    case COMB_NOTEBOOK_PENCIL: {
      const int32_t pen_i = sa->def_id == IR_ITEM_PENCIL ? slot_a : slot_b;
      inv->chairman_code_revealed = true;
      inv_clear_slot(&inv->slots[pen_i]);
      inv_set_status(inv,
                     "Shaded page with Pencil - revealed Chairman's Puzzle Box code!");
      return true;
    }

    case COMB_STACK_MERGE: {
      const IrItemDef* d = items_get_def(sa->def_id);
      if (d == NULL || sa->quantity >= d->max_stack) {
        return false;
      }
      const uint16_t space = (uint16_t)(d->max_stack - sa->quantity);
      const uint16_t move = sb->quantity < space ? sb->quantity : space;
      sa->quantity = (uint16_t)(sa->quantity + move);
      if (sb->quantity > move) {
        sb->quantity = (uint16_t)(sb->quantity - move);
      } else {
        inv_clear_slot(sb);
      }
      char buf[160];
      snprintf(buf, sizeof(buf), "Merged %s stack (x%u).", d->name,
               (unsigned)sa->quantity);
      inv_set_status(inv, buf);
      return true;
    }

    case COMB_NONE:
    default:
      return false;
  }
}

bool inventory_discard_slot(IrInventory* inv, int32_t slot_idx) {
  if (!inv_valid_occupied(inv, slot_idx)) {
    return false;
  }
  IrInvSlot* s = &inv->slots[slot_idx];
  const IrItemDef* def = items_get_def(s->def_id);
  if (def == NULL) {
    return false;
  }
  if ((def->actions & IR_ITEM_ACT_DISCARD) == 0u ||
      def->category == IR_ITEM_CAT_KEY) {
    inv_set_status(inv, "Cannot discard a key or essential item.");
    return false;
  }
  char buf[160];
  snprintf(buf, sizeof(buf), "Discarded %s.", def->name);
  inv_clear_slot(s);
  inv->examining = false;
  inv->combine_source_slot = -1;
  inv->move_source_slot = -1;
  inv_set_status(inv, buf);
  return true;
}

bool inventory_swap_slots(IrInventory* inv, int32_t slot_a, int32_t slot_b) {
  if (inv == NULL || slot_a < 0 || slot_b < 0 ||
      (uint32_t)slot_a >= inv->capacity || (uint32_t)slot_b >= inv->capacity ||
      slot_a == slot_b) {
    return false;
  }
  const IrInvSlot tmp = inv->slots[slot_a];
  inv->slots[slot_a] = inv->slots[slot_b];
  inv->slots[slot_b] = tmp;
  inv->selected_slot = slot_b;
  return true;
}

void inventory_damage_player(IrInventory* inv, int32_t amount) {
  if (inv == NULL || amount <= 0) {
    return;
  }
  inv->health -= amount;
  if (inv->health < 1) {
    inv->health = 1;
  }
  char buf[160];
  snprintf(buf, sizeof(buf), "Took %d damage (HP %d/%d - %s).", (int)amount,
           (int)inv->health, (int)inv->max_health,
           inventory_health_condition(inv));
  inv_set_status(inv, buf);
}

const char* inventory_health_condition(const IrInventory* inv) {
  if (inv == NULL || inv->max_health <= 0) {
    return "FINE";
  }
  const float pct = (float)inv->health / (float)inv->max_health;
  if (pct >= 0.70f) {
    return "FINE";
  }
  if (pct >= 0.35f) {
    return "CAUTION";
  }
  return "DANGER";
}
