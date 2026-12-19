#include <math.h>
#include <stddef.h>
#include <string.h>

#include "items.h"
#include "items_data.h"

uint32_t items_def_count(void) {
  return (uint32_t)IR_ITEM_DEF_COUNT;
}

const IrItemDef* items_get_def(uint16_t def_id) {
  if ((uint32_t)def_id >= IR_ITEM_DEF_COUNT) {
    return NULL;
  }
  return &IR_ITEM_DEFS[def_id];
}

const char* items_category_name(IrItemCategory cat) {
  switch (cat) {
    case IR_ITEM_CAT_RECOVERY:
      return "Recovery";
    case IR_ITEM_CAT_WEAPON:
      return "Weapon";
    case IR_ITEM_CAT_AMMO:
      return "Ammo";
    case IR_ITEM_CAT_CRAFTING:
      return "Crafting";
    case IR_ITEM_CAT_KEY:
      return "Key Item";
    case IR_ITEM_CAT_CHARM:
      return "Charm";
    case IR_ITEM_CAT_UPGRADE:
      return "Upgrade";
    case IR_ITEM_CAT_MISC:
    default:
      return "Item";
  }
}

void items_world_init(IrItemWorld* world) {
  if (world == NULL) {
    return;
  }
  memset(world, 0, sizeof(*world));
  const uint32_t n = IR_MAP_ITEM_COUNT < IR_MAP_ITEM_MAX
                         ? (uint32_t)IR_MAP_ITEM_COUNT
                         : (uint32_t)IR_MAP_ITEM_MAX;
  world->count = n;
  for (uint32_t i = 0; i < n; ++i) {
    const IrMapItemInit* src = &IR_MAP_ITEM_SPAWNS[i];
    world->items[i].def_id = src->def_id;
    world->items[i].floor_id = src->floor_id;
    world->items[i].collected = false;
    world->items[i].revealed = false;
    world->items[i].reveal_in_range = false;
    world->items[i].reveal_pulse_timer = 0.0f;
    world->items[i].x = src->x;
    world->items[i].y = src->y;
    world->items[i].quantity = src->quantity;
    world->items[i].room_name = src->room_name;
  }
}

bool items_is_visible(const IrItemWorld* world, const IrMapItem* item) {
  if (world == NULL || item == NULL || item->collected) {
    return false;
  }
  return item->revealed || world->reveal_all;
}

void items_reveal_near(IrItemWorld* world, uint8_t floor_id,
                       float x, float y, float reveal_dist, float dt) {
  if (world == NULL || reveal_dist <= 0.0f) {
    return;
  }
  const float max_d2 = reveal_dist * reveal_dist;
  for (uint32_t i = 0; i < world->count; ++i) {
    IrMapItem* it = &world->items[i];
    if (it->reveal_pulse_timer > 0.0f && dt > 0.0f) {
      it->reveal_pulse_timer -= dt;
      if (it->reveal_pulse_timer < 0.0f) {
        it->reveal_pulse_timer = 0.0f;
      }
    }
    if (it->collected || it->floor_id != floor_id) {
      it->reveal_in_range = false;
      continue;
    }
    const float dx = it->x - x;
    const float dy = it->y - y;
    const bool in_range = (dx * dx + dy * dy) <= max_d2;
    if (in_range) {
      if (!it->reveal_in_range) {
        it->revealed = true;
        it->reveal_pulse_timer = 0.55f;
      }
      it->reveal_in_range = true;
    } else {
      it->reveal_in_range = false;
    }
  }
}

int32_t items_find_nearest_uncollected(const IrItemWorld* world,
                                       uint8_t floor_id, float x, float y,
                                       float max_dist) {
  if (world == NULL || max_dist <= 0.0f) {
    return -1;
  }
  const float max_d2 = max_dist * max_dist;
  int32_t best = -1;
  float best_d2 = max_d2;
  for (uint32_t i = 0; i < world->count; ++i) {
    const IrMapItem* it = &world->items[i];
    if (it->collected || it->floor_id != floor_id) {
      continue;
    }
    const float dx = it->x - x;
    const float dy = it->y - y;
    const float d2 = dx * dx + dy * dy;
    if (d2 <= best_d2) {
      best_d2 = d2;
      best = (int32_t)i;
    }
  }
  return best;
}
