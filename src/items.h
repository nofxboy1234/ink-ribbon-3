#ifndef IR_ITEMS_H
#define IR_ITEMS_H

#include <stdbool.h>
#include <stdint.h>

#define IR_MAP_ITEM_MAX 320u
#define IR_ITEM_PICKUP_RADIUS 17.5f
#define IR_ITEM_REVEAL_RADIUS 37.8f

typedef enum IrItemCategory {
  IR_ITEM_CAT_RECOVERY = 0,
  IR_ITEM_CAT_WEAPON = 1,
  IR_ITEM_CAT_AMMO = 2,
  IR_ITEM_CAT_CRAFTING = 3,
  IR_ITEM_CAT_KEY = 4,
  IR_ITEM_CAT_CHARM = 5,
  IR_ITEM_CAT_UPGRADE = 6,
  IR_ITEM_CAT_MISC = 7
} IrItemCategory;

enum {
  IR_ITEM_ACT_USE = 1u << 0,
  IR_ITEM_ACT_EQUIP = 1u << 1,
  IR_ITEM_ACT_COMBINE = 1u << 2,
  IR_ITEM_ACT_EXAMINE = 1u << 3,
  IR_ITEM_ACT_DISCARD = 1u << 4
};

typedef struct IrItemDef {
  uint16_t id;
  const char* slug;
  const char* name;
  IrItemCategory category;
  uint32_t actions;
  uint16_t max_stack;
  uint16_t heal_amount;
  uint16_t mag_capacity;
  float u0;
  float v0;
  float u1;
  float v1;
  const char* description;
} IrItemDef;

typedef struct IrMapItemInit {
  uint16_t def_id;
  uint8_t floor_id;
  float x;
  float y;
  uint16_t quantity;
  const char* room_name;
} IrMapItemInit;

typedef struct IrMapItem {
  uint16_t def_id;
  uint8_t floor_id;
  bool collected;
  bool revealed;
  bool reveal_in_range;
  float reveal_pulse_timer;
  float x;
  float y;
  uint16_t quantity;
  const char* room_name;
} IrMapItem;

typedef struct IrItemWorld {
  IrMapItem items[IR_MAP_ITEM_MAX];
  uint32_t count;
  bool reveal_all;
} IrItemWorld;

uint32_t items_def_count(void);
const IrItemDef* items_get_def(uint16_t def_id);
const char* items_category_name(IrItemCategory cat);

void items_world_init(IrItemWorld* world);
bool items_is_visible(const IrItemWorld* world, const IrMapItem* item);
void items_reveal_near(IrItemWorld* world, uint8_t floor_id,
                       float x, float y, float reveal_dist, float dt);
int32_t items_find_nearest_uncollected(const IrItemWorld* world,
                                       uint8_t floor_id, float x, float y,
                                       float max_dist);

#endif
