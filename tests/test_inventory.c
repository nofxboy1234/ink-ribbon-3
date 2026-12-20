#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "inventory.h"
#include "items.h"
#include "items_data.h"
#include "map_reveal.h"
#include "map_io.h"
#include "nav.h"

static int g_failures = 0;

#define CHECK(expr)                                                      \
  do {                                                                   \
    if (!(expr)) {                                                       \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);             \
      g_failures += 1;                                                   \
    }                                                                    \
  } while (0)

static void test_world_spawns_valid(void) {
  IrMap map;
  CHECK(ir_map_load(&map, "data/care_center.irmap") ||
        ir_map_load(&map, "../data/care_center.irmap"));

  IrItemWorld world;
  items_world_init(&world);
  CHECK(world.count == IR_MAP_ITEM_COUNT);
  CHECK(world.count >= 160u);

  uint32_t per_floor[3] = { 0, 0, 0 };
  for (uint32_t i = 0; i < world.count; ++i) {
    const IrMapItem* it = &world.items[i];
    CHECK(it->floor_id < 3u);
    CHECK(items_get_def(it->def_id) != NULL);
    CHECK(it->quantity >= 1u);
    CHECK(!it->collected);
    CHECK(isfinite(it->x) && isfinite(it->y));
    int32_t tri = -1;
    float cx = 0.0f;
    float cy = 0.0f;
    CHECK(nav_find_triangle(&map, it->floor_id, it->x, it->y, 0.0f,
                            &tri, &cx, &cy));
    CHECK(tri >= 0);
    if (it->floor_id < 3u) {
      per_floor[it->floor_id] += 1u;
    }
  }
  CHECK(per_floor[0] > 0u);
  CHECK(per_floor[1] > 0u);
  CHECK(per_floor[2] > 0u);

  ir_map_free(&map);
}

static void test_4x4_capacity_and_hip_pouch(void) {
  IrInventory inv;
  inventory_init(&inv);
  CHECK(inv.capacity == 16u);
  CHECK(inventory_used_slots(&inv) == 0u);

  /* Fill all 16 slots with non-stacking Green Herbs. */
  for (uint32_t i = 0; i < 16u; ++i) {
    CHECK(inventory_add_item(&inv, IR_ITEM_GREEN_HERB, 1u));
  }
  CHECK(inventory_used_slots(&inv) == 16u);
  /* 17th non-stacking item must fail when 4x4 grid is full. */
  CHECK(!inventory_add_item(&inv, IR_ITEM_GREEN_HERB, 1u));

  /* Discard one slot, add Hip Pouch, use Hip Pouch -> expands 16 -> 18 slots! */
  CHECK(inventory_discard_slot(&inv, 15));
  CHECK(inventory_used_slots(&inv) == 15u);
  CHECK(inventory_add_item(&inv, IR_ITEM_HIP_POUCH, 1u));
  CHECK(inventory_use_slot(&inv, 15));
  CHECK(inv.capacity == 18u);
  CHECK(inventory_used_slots(&inv) == 15u);
}

static void test_actions_and_recipes(void) {
  IrInventory inv;
  inventory_init(&inv);

  /* Healing & Herb combination: G + G -> G+G; G+G + G -> G+G+G */
  CHECK(inventory_add_item(&inv, IR_ITEM_GREEN_HERB, 1u));
  CHECK(inventory_add_item(&inv, IR_ITEM_GREEN_HERB, 1u));
  CHECK(inventory_add_item(&inv, IR_ITEM_GREEN_HERB, 1u));
  const char* preview = NULL;
  CHECK(inventory_can_combine(&inv, 0, 1, &preview));
  CHECK(inventory_combine_slots(&inv, 0, 1));
  CHECK(inv.slots[0].def_id == IR_ITEM_MIXED_HERB_GG);
  CHECK(!inv.slots[1].occupied);

  CHECK(inventory_combine_slots(&inv, 0, 2));
  CHECK(inv.slots[0].def_id == IR_ITEM_MIXED_HERB_GGG);

  /* Cannot use healing when already full HP. */
  CHECK(!inventory_use_slot(&inv, 0));
  inventory_damage_player(&inv, 65);
  CHECK(inv.health == 35);
  CHECK(strcmp(inventory_health_condition(&inv), "CAUTION") == 0);
  CHECK(inventory_use_slot(&inv, 0));
  CHECK(inv.health == 100);
  CHECK(strcmp(inventory_health_condition(&inv), "FINE") == 0);
  CHECK(!inv.slots[0].occupied);

  /* Blood Collector crafting: Scrap + 40 Blood -> Handgun Ammo x8 */
  CHECK(inventory_add_item(&inv, IR_ITEM_BLOOD_COLLECTOR, 1u));
  CHECK(inv.has_blood_collector);
  CHECK(inventory_add_item(&inv, IR_ITEM_INFECTED_BLOOD, 60u));
  CHECK(inv.blood_samples == 60u);
  CHECK(inventory_add_item(&inv, IR_ITEM_SCRAP, 1u));
  CHECK(inventory_combine_slots(&inv, 0, 1));
  CHECK(inv.blood_samples == 20u);
  CHECK(inv.slots[1].def_id == IR_ITEM_HANDGUN_AMMO);
  CHECK(inv.slots[1].quantity == 8u);

  /* Equip, Fire, Reload & Compensator */
  CHECK(inventory_add_item(&inv, IR_ITEM_B934, 1u));
  CHECK(inventory_equip_slot(&inv, 2));
  CHECK(inv.slots[2].equipped);
  CHECK(inventory_get_equipped_weapon(&inv) == &inv.slots[2]);
  inv.slots[2].loaded_ammo = 1u;
  CHECK(inventory_fire_equipped_weapon(&inv));
  CHECK(inv.slots[2].loaded_ammo == 0u);
  CHECK(!inventory_fire_equipped_weapon(&inv));
  inv.slots[2].loaded_ammo = 4u;
  CHECK(inventory_combine_slots(&inv, 1, 2));
  CHECK(inv.slots[2].loaded_ammo == 12u);
  CHECK(!inv.slots[1].occupied);

  CHECK(inventory_add_item(&inv, IR_ITEM_COMPENSATOR, 1u));
  CHECK(inventory_combine_slots(&inv, 1, 2));
  CHECK(inv.slots[2].upgraded);

  /* Key item discard protection + Unicorn Trinket Box -> Red Jewel */
  CHECK(inventory_add_item(&inv, IR_ITEM_UNICORN_TRINKET_BOX, 1u));
  CHECK(!inventory_discard_slot(&inv, 1));
  CHECK(inventory_use_slot(&inv, 1));
  CHECK(inv.slots[1].def_id == IR_ITEM_RED_JEWEL);

  /* Pencil + Leatherbound Notebook puzzle combine */
  CHECK(inventory_add_item(&inv, IR_ITEM_LEATHERBOUND_NOTEBOOK, 1u));
  CHECK(inventory_add_item(&inv, IR_ITEM_PENCIL, 1u));
  CHECK(inventory_combine_slots(&inv, 3, 4));
  CHECK(inv.chairman_code_revealed);
}

static void test_map_pickup(void) {
  IrItemWorld world;
  items_world_init(&world);
  IrInventory inv;
  inventory_init(&inv);

  const IrMapItem* first = &world.items[0];
  CHECK(!first->revealed);
  CHECK(!first->reveal_in_range);
  items_reveal_near(&world, first->floor_id,
                    first->x + IR_ITEM_REVEAL_RADIUS + 5.0f, first->y,
                    IR_ITEM_REVEAL_RADIUS, 0.016f);
  CHECK(!first->revealed);
  CHECK(!first->reveal_in_range);
  items_reveal_near(&world, first->floor_id,
                    first->x + IR_ITEM_REVEAL_RADIUS - 1.0f, first->y,
                    IR_ITEM_REVEAL_RADIUS, 0.016f);
  CHECK(first->revealed);
  CHECK(first->reveal_in_range);
  CHECK(first->reveal_pulse_timer > 0.4f);
  items_reveal_near(&world, first->floor_id,
                    first->x + IR_ITEM_REVEAL_RADIUS - 1.0f, first->y,
                    IR_ITEM_REVEAL_RADIUS, 0.60f);
  CHECK(first->reveal_in_range);
  CHECK(first->reveal_pulse_timer == 0.0f);
  const int32_t nearest = items_find_nearest_uncollected(
      &world, first->floor_id, first->x, first->y, IR_ITEM_PICKUP_RADIUS);
  CHECK(nearest >= 0);
  CHECK(inventory_pickup_map_item(&inv, &world, nearest));
  CHECK(world.items[nearest].collected);
  CHECK(inv.items_collected == 1u);
  /* Map pickups must not leave a "Collected ..." status toast on screen. */
  CHECK(inv.status_msg[0] == '\0');
  CHECK(inv.status_timer == 0.0f);
}

static void test_reserve_ammo_helpers(void) {
  IrInventory inv;
  inventory_init(&inv);
  CHECK(inventory_count_reserve_ammo(NULL, IR_ITEM_REQUIEM) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_B934) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_S_AND_S_M232) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_MSBG_500) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_GREEN_HERB) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, (uint16_t)65000u) == 0u);

  /* Stacked handgun ammo is shared by B934 and S&S M232. */
  CHECK(inventory_add_item(&inv, IR_ITEM_HANDGUN_AMMO, 10u));
  CHECK(inventory_add_item(&inv, IR_ITEM_HANDGUN_AMMO, 5u));
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_B934) == 15u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_S_AND_S_M232) == 15u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 0u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_MSBG_500) == 0u);

  /* Multi-slot handgun ammo (stacks max 60 + remainder in a second slot). */
  CHECK(inventory_add_item(&inv, IR_ITEM_HANDGUN_AMMO, 70u));
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_B934) == 85u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_S_AND_S_M232) == 85u);

  /* Other ammo types never leak into a weapon's reserve count. */
  CHECK(inventory_add_item(&inv, IR_ITEM_SHOTGUN_SHELLS, 30u));
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_MSBG_500) == 30u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_B934) == 85u);
  CHECK(inventory_add_item(&inv, IR_ITEM_127X55MM_AMMO, 15u));
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 15u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_B934) == 85u);

  /* B934 after reloading from a reserve slot: loaded ammo is not reserve ammo. */
  IrInventory reload_inv;
  inventory_init(&reload_inv);
  CHECK(inventory_add_item(&reload_inv, IR_ITEM_B934, 1u));
  CHECK(inventory_add_item(&reload_inv, IR_ITEM_HANDGUN_AMMO, 20u));
  CHECK(reload_inv.slots[0].loaded_ammo == 12u);
  CHECK(inventory_count_reserve_ammo(&reload_inv, IR_ITEM_B934) == 20u);
  reload_inv.slots[0].loaded_ammo = 4u;
  CHECK(inventory_count_reserve_ammo(&reload_inv, IR_ITEM_B934) == 20u);
  CHECK(inventory_combine_slots(&reload_inv, 0, 1));
  CHECK(reload_inv.slots[0].loaded_ammo == 12u);
  CHECK(reload_inv.slots[1].quantity == 12u);
  CHECK(inventory_count_reserve_ammo(&reload_inv, IR_ITEM_B934) == 12u);
  CHECK(inventory_count_reserve_ammo(&reload_inv, IR_ITEM_S_AND_S_M232) ==
        12u);

  /* S&S M232 after reloading. */
  IrInventory sms_inv;
  inventory_init(&sms_inv);
  CHECK(inventory_add_item(&sms_inv, IR_ITEM_S_AND_S_M232, 1u));
  CHECK(inventory_add_item(&sms_inv, IR_ITEM_HANDGUN_AMMO, 7u));
  CHECK(inventory_count_reserve_ammo(&sms_inv, IR_ITEM_S_AND_S_M232) == 7u);
  CHECK(inventory_count_reserve_ammo(&sms_inv, IR_ITEM_B934) == 7u);
  sms_inv.slots[0].loaded_ammo = 6u;
  CHECK(inventory_combine_slots(&sms_inv, 0, 1));
  CHECK(sms_inv.slots[0].loaded_ammo == 10u);
  CHECK(sms_inv.slots[1].quantity == 3u);
  CHECK(inventory_count_reserve_ammo(&sms_inv, IR_ITEM_S_AND_S_M232) == 3u);

  /* Requiem after reloading. */
  IrInventory req_inv;
  inventory_init(&req_inv);
  CHECK(inventory_add_item(&req_inv, IR_ITEM_REQUIEM, 1u));
  CHECK(inventory_add_item(&req_inv, IR_ITEM_127X55MM_AMMO, 8u));
  CHECK(inventory_count_reserve_ammo(&req_inv, IR_ITEM_REQUIEM) == 8u);
  req_inv.slots[0].loaded_ammo = 2u;
  CHECK(inventory_combine_slots(&req_inv, 0, 1));
  CHECK(req_inv.slots[0].loaded_ammo == 5u);
  CHECK(req_inv.slots[1].quantity == 5u);
  CHECK(inventory_count_reserve_ammo(&req_inv, IR_ITEM_REQUIEM) == 5u);
  CHECK(inventory_count_reserve_ammo(&req_inv, IR_ITEM_B934) == 0u);

  /* MSBG 500 after reloading. */
  IrInventory shotgun_inv;
  inventory_init(&shotgun_inv);
  CHECK(inventory_add_item(&shotgun_inv, IR_ITEM_MSBG_500, 1u));
  CHECK(inventory_add_item(&shotgun_inv, IR_ITEM_SHOTGUN_SHELLS, 10u));
  CHECK(inventory_count_reserve_ammo(&shotgun_inv, IR_ITEM_MSBG_500) == 10u);
  shotgun_inv.slots[0].loaded_ammo = 1u;
  CHECK(inventory_combine_slots(&shotgun_inv, 0, 1));
  CHECK(shotgun_inv.slots[0].loaded_ammo == 6u);
  CHECK(shotgun_inv.slots[1].quantity == 5u);
  CHECK(inventory_count_reserve_ammo(&shotgun_inv, IR_ITEM_MSBG_500) == 5u);
  CHECK(inventory_count_reserve_ammo(&shotgun_inv, IR_ITEM_REQUIEM) == 0u);
}

static void test_weapon_hud_uv(void) {
  static const struct {
    uint16_t def_id;
    float u0;
    float v0;
    float u1;
    float v1;
    float aspect;
  } expected[] = {
    { IR_ITEM_REQUIEM, 0.000488f, 0.704590f, 0.062500f, 0.734863f, 2.048f },
    { IR_ITEM_B934, 0.196777f, 0.639160f, 0.243164f, 0.676758f, 1.234f },
    { IR_ITEM_S_AND_S_M232, 0.071777f, 0.641113f, 0.117676f, 0.675293f,
      1.343f },
    { IR_ITEM_MSBG_500, 0.505859f, 0.639648f, 0.619629f, 0.680664f,
      2.774f },
  };
  for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
    float u0 = -1.0f;
    float v0 = -1.0f;
    float u1 = -1.0f;
    float v1 = -1.0f;
    float aspect = -1.0f;
    CHECK(inventory_get_weapon_hud_uv(expected[i].def_id,
                                      &u0, &v0, &u1, &v1, &aspect));
    CHECK(fabsf(u0 - expected[i].u0) < 1e-6f);
    CHECK(fabsf(v0 - expected[i].v0) < 1e-6f);
    CHECK(fabsf(u1 - expected[i].u1) < 1e-6f);
    CHECK(fabsf(v1 - expected[i].v1) < 1e-6f);
    CHECK(fabsf(aspect - expected[i].aspect) < 1e-6f);
  }
  CHECK(inventory_get_weapon_hud_uv(IR_ITEM_REQUIEM,
                                    NULL, NULL, NULL, NULL, NULL));
  float aspect = 0.0f;
  CHECK(inventory_get_weapon_hud_uv(IR_ITEM_B934,
                                    NULL, NULL, NULL, NULL, &aspect));
  CHECK(fabsf(aspect - 1.234f) < 1e-6f);
  CHECK(!inventory_get_weapon_hud_uv(IR_ITEM_GREEN_HERB,
                                     NULL, NULL, NULL, NULL, NULL));
  CHECK(!inventory_get_weapon_hud_uv((uint16_t)65000u,
                                     NULL, NULL, NULL, NULL, NULL));
  CHECK(inventory_get_weapon_hud_uv(IR_ITEM_EMPTY_BOTTLE,
                                    NULL, NULL, NULL, NULL, &aspect));
  CHECK(aspect > 0.0f);
  float fl_u0 = 0.0f;
  float fl_v0 = 0.0f;
  float fl_u1 = 0.0f;
  float fl_v1 = 0.0f;
  float fl_aspect = 0.0f;
  inventory_get_flashlight_hud_uv(&fl_u0, &fl_v0, &fl_u1, &fl_v1, &fl_aspect);
  CHECK(fl_u1 > fl_u0 && fl_v1 > fl_v0 && fl_aspect > 3.0f);
}

static void test_reload_and_quick_switch(void) {
  IrInventory inv;
  inventory_init(&inv);
  CHECK(inventory_add_item(&inv, IR_ITEM_REQUIEM, 1u));
  CHECK(inventory_select_equipped_weapon(&inv, 0));
  CHECK(inv.slots[0].loaded_ammo == 5u);
  /* Full magazine cannot reload even when reserve exists. */
  CHECK(inventory_add_item(&inv, IR_ITEM_127X55MM_AMMO, 2u));
  CHECK(!inventory_can_reload_equipped(&inv));
  CHECK(!inventory_reload_equipped_weapon(&inv));

  /* Empty all 5 rounds, then auto/manual reload loads the 2 spare rounds. */
  for (int i = 0; i < 5; ++i) {
    CHECK(inventory_fire_equipped_weapon(&inv));
  }
  CHECK(!inventory_fire_equipped_weapon(&inv));
  CHECK(inv.slots[0].loaded_ammo == 0u);
  CHECK(inventory_can_reload_equipped(&inv));
  CHECK(inventory_reload_equipped_weapon(&inv));
  CHECK(inv.slots[0].loaded_ammo == 2u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 0u);
  CHECK(!inventory_can_reload_equipped(&inv));

  /* Multi-slot reserve refill tops up magazine to full and leaves remainder. */
  CHECK(inventory_add_item(&inv, IR_ITEM_127X55MM_AMMO, 12u));
  CHECK(inventory_add_item(&inv, IR_ITEM_127X55MM_AMMO, 4u));
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 16u);
  CHECK(inventory_reload_equipped_weapon(&inv));
  CHECK(inv.slots[0].loaded_ammo == 5u);
  CHECK(inventory_count_reserve_ammo(&inv, IR_ITEM_REQUIEM) == 13u);

  /* Quick-switch slot mapping & double-tap stepping on each arm. */
  IrInventory qs_inv;
  inventory_init(&qs_inv);
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_REQUIEM, 1u));      /* slot 0 -> Right[0] */
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_MSBG_500, 1u));     /* slot 1 -> Right[1] */
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_S_AND_S_M232, 1u)); /* slot 2 -> Down[0] */
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_B934, 1u));         /* slot 3 -> Down[1] */
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_EMPTY_BOTTLE, 1u)); /* slot 4 -> Left[0] */
  CHECK(inventory_add_item(&qs_inv, IR_ITEM_HAND_GRENADE, 2u)); /* slot 5 -> Left[1] */

  int32_t qslots[IR_QS_DIR_COUNT][IR_QS_SUB_COUNT];
  for (int d = 0; d < IR_QS_DIR_COUNT; ++d) {
    qslots[d][0] = -1;
    qslots[d][1] = -1;
  }
  inventory_sync_quick_slots(&qs_inv, qslots);
  CHECK(qslots[IR_QS_DIR_RIGHT][0] == 0);
  CHECK(qslots[IR_QS_DIR_RIGHT][1] == 1);
  CHECK(qslots[IR_QS_DIR_DOWN][0] == 2);
  CHECK(qslots[IR_QS_DIR_DOWN][1] == 3);
  CHECK(qslots[IR_QS_DIR_LEFT][0] == 4);
  CHECK(qslots[IR_QS_DIR_LEFT][1] == 5);

  int32_t dir = IR_QS_DIR_RIGHT;
  int32_t sub = 0;
  bool fl = true;
  /* Press Right while closed -> selects Right[0] (Requiem). */
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, false, &dir, &sub,
                                    IR_QS_DIR_RIGHT, &fl));
  CHECK(dir == IR_QS_DIR_RIGHT && sub == 0);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_REQUIEM);
  /* Press Right a second time while open -> selects Right[1] (MSBG 500). */
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                    IR_QS_DIR_RIGHT, &fl));
  CHECK(dir == IR_QS_DIR_RIGHT && sub == 1);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_MSBG_500);
  /* Press Left once -> selects Left[0] (Empty Bottle), then Left again -> Left[1] (Hand Grenade). */
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                    IR_QS_DIR_LEFT, &fl));
  CHECK(dir == IR_QS_DIR_LEFT && sub == 0);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_EMPTY_BOTTLE);
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                    IR_QS_DIR_LEFT, &fl));
  CHECK(dir == IR_QS_DIR_LEFT && sub == 1);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_HAND_GRENADE);
  /* Press Down twice -> S&S M232 then B934. */
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                    IR_QS_DIR_DOWN, &fl));
  CHECK(dir == IR_QS_DIR_DOWN && sub == 0);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_S_AND_S_M232);
  CHECK(inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                    IR_QS_DIR_DOWN, &fl));
  CHECK(dir == IR_QS_DIR_DOWN && sub == 1);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_B934);
  /* Press Up -> selects Up[0] and toggles flashlight without unequipping gun. */
  CHECK(!inventory_quick_switch_step(&qs_inv, qslots, true, &dir, &sub,
                                     IR_QS_DIR_UP, &fl));
  CHECK(dir == IR_QS_DIR_UP && sub == 0 && !fl);
  CHECK(inventory_get_equipped_weapon(&qs_inv)->def_id == IR_ITEM_B934);
}

static void test_progressive_map_reveal(void) {
  IrMapRevealState rev;
  map_reveal_init(&rev);
  CHECK(map_reveal_count_min_status(&rev, IR_MAP_SEC_UNLOCKED) == 0u);
  CHECK(map_reveal_count_min_status(&rev, IR_MAP_SEC_ENTERED) == 0u);

  /* Grace's 2F Central Hall spawn immediately enters Central Hall (M030_002_110).
     Kept floor IDs are remapped: 0=1F, 1=2F, 2=3F. */
  CHECK(map_reveal_update_player(&rev, 1u, 879.9f, 547.5f, 0.0f, true));
  CHECK(map_reveal_count_min_status(&rev, IR_MAP_SEC_ENTERED) == 1u);
  CHECK(map_reveal_point_status(&rev, 1u, 879.9f, 547.5f, 0.0f) ==
        IR_MAP_SEC_ENTERED);
  /* Far-away 2F room (e.g. Room 203 at ~1340, 220) is still LOCKED. */
  CHECK(map_reveal_point_status(&rev, 1u, 1340.0f, 220.0f, 0.0f) ==
        IR_MAP_SEC_LOCKED);

  /* East Wing Map unlocks 18 sections on 1F + 16 additional on 2F (Central Hall
     2F is already ENTERED and must NOT be downgraded to UNLOCKED). */
  const uint32_t east_new =
      map_reveal_apply_map_item(&rev, IR_ITEM_CARE_CENTER_EAST_WING_MAP);
  CHECK(east_new == 34u);
  CHECK(map_reveal_point_status(&rev, 1u, 879.9f, 547.5f, 0.0f) ==
        IR_MAP_SEC_ENTERED);
  CHECK(map_reveal_point_status(&rev, 1u, 1340.0f, 220.0f, 0.0f) ==
        IR_MAP_SEC_UNLOCKED);

  /* Walking into Room 203 promotes it from UNLOCKED -> ENTERED. */
  CHECK(map_reveal_update_player(&rev, 1u, 1340.0f, 220.0f, 0.5f, false));
  CHECK(map_reveal_point_status(&rev, 1u, 1340.0f, 220.0f, 0.0f) ==
        IR_MAP_SEC_ENTERED);

  /* West Wing Map unlocks its kept wing cleanly; removed Basement Plan is a no-op. */
  const uint32_t west_new =
      map_reveal_apply_map_item(&rev, IR_ITEM_CARE_CENTER_WEST_WING_MAP);
  CHECK(west_new > 15u);
  const uint32_t bsmt_new =
      map_reveal_apply_map_item(&rev, IR_ITEM_CARE_CENTER_BASEMENT_FLOOR_PLAN);
  CHECK(bsmt_new == 0u);
}

int main(void) {
  test_world_spawns_valid();
  test_4x4_capacity_and_hip_pouch();
  test_actions_and_recipes();
  test_map_pickup();
  test_reserve_ammo_helpers();
  test_weapon_hud_uv();
  test_reload_and_quick_switch();
  test_progressive_map_reveal();
  if (g_failures != 0) {
    printf("test_inventory: %d check(s) failed\n", g_failures);
    return 1;
  }
  printf("test_inventory: OK (%u items verified)\n",
         (unsigned)IR_MAP_ITEM_COUNT);
  return 0;
}
