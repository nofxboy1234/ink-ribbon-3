#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cimgui.h"

#include "app_state.h"
#include "inventory.h"
#include "inventory_ui.h"
#include "item_atlas.h"
#include "items.h"
#include "items_data.h"
#include "theme.h"

#define IR_INV_SLOT_PX 80.0f
#define IR_INV_SLOT_GAP 8.0f

static ImU32 rgba_u32(IrRgba c) {
  return ((ImU32)c.a << 24) | ((ImU32)c.b << 16) | ((ImU32)c.g << 8) | (ImU32)c.r;
}

static ImVec4 rgba_v4(IrRgba c) {
  return IR_RGBA_TO_IMVEC4(c);
}

static IrRgba condition_color(const IrInventory* inv) {
  if (inv == NULL || inv->max_health <= 0) {
    return DRACULA_GREEN;
  }
  const float pct = (float)inv->health / (float)inv->max_health;
  if (pct >= 0.70f) {
    return DRACULA_GREEN;
  }
  if (pct >= 0.35f) {
    return DRACULA_YELLOW;
  }
  return DRACULA_RED;
}

static const char* equipped_weapon_label(const IrInventory* inv, char* buf,
                                         size_t cap) {
  for (uint32_t i = 0; i < inv->capacity && i < IR_INV_MAX_SLOTS; ++i) {
    const IrInvSlot* s = &inv->slots[i];
    if (s->occupied && s->equipped) {
      const IrItemDef* def = items_get_def(s->def_id);
      if (def != NULL && def->category == IR_ITEM_CAT_WEAPON) {
        if (def->mag_capacity > 0u) {
          const uint16_t max_mag =
              (uint16_t)(def->mag_capacity + (s->upgraded ? 4u : 0u));
          snprintf(buf, cap, "%s (%u/%u)", def->name,
                   (unsigned)s->loaded_ammo, (unsigned)max_mag);
        } else {
          snprintf(buf, cap, "%s", def->name);
        }
        return buf;
      }
    }
  }
  snprintf(buf, cap, "None");
  return buf;
}

static void draw_grid_slot(IrInventory* inv, IrMapRevealState* map_reveal,
                           int32_t slot_idx, bool locked,
                           ImTextureRef atlas_ref, bool atlas_ok) {
  ImDrawList* dl = igGetWindowDrawList();
  const ImVec2 p0 = igGetCursorScreenPos();
  const ImVec2 p1 = { p0.x + IR_INV_SLOT_PX, p0.y + IR_INV_SLOT_PX };

  char btn_id[32];
  snprintf(btn_id, sizeof(btn_id), "##inv_slot_%d", (int)slot_idx);
  const bool clicked =
      igInvisibleButton(btn_id, (ImVec2){ IR_INV_SLOT_PX, IR_INV_SLOT_PX }, 0);
  const bool hovered = igIsItemHovered(0);

  if (locked) {
    ImDrawList_AddRectFilledEx(dl, p0, p1, rgba_u32(IR_COLOR_INV_SLOT_LOCKED),
                               5.0f, 0);
    ImDrawList_AddRectEx(dl, p0, p1, rgba_u32(IR_COLOR_INV_LOCK_BORDER),
                         5.0f, 1.0f, 0);
    ImDrawList_AddText(dl, (ImVec2){ p0.x + 17.0f, p0.y + 32.0f },
                       rgba_u32(DRACULA_COMMENT), "LOCKED");
    if (hovered && igBeginTooltip()) {
      igText("Locked slot - collect and use a Hip Pouch to expand.");
      igEndTooltip();
    }
    return;
  }

  const IrInvSlot* s = &inv->slots[slot_idx];
  const IrItemDef* def = s->occupied ? items_get_def(s->def_id) : NULL;

  const bool is_selected = inv->selected_slot == slot_idx;
  const bool is_comb_src = inv->combine_source_slot == slot_idx;
  const bool is_move_src = inv->move_source_slot == slot_idx;
  const char* comb_preview = NULL;
  const bool is_comb_target =
      inv->combine_source_slot >= 0 &&
      inv->combine_source_slot != slot_idx &&
      inventory_can_combine(inv, inv->combine_source_slot, slot_idx,
                            &comb_preview);

  IrRgba bg = s->occupied ? IR_COLOR_INV_SLOT_USED : IR_COLOR_INV_SLOT_EMPTY;
  if (hovered) {
    bg = IR_COLOR_INV_SLOT_HOVER;
  }
  if (is_comb_target) {
    bg = IR_COLOR_INV_SLOT_COMBINE;
  }

  IrRgba border = DRACULA_COMMENT;
  float border_w = 1.0f;
  if (is_comb_src) {
    border = DRACULA_ORANGE;
    border_w = 2.4f;
  } else if (is_comb_target) {
    border = DRACULA_GREEN;
    border_w = 2.4f;
  } else if (is_move_src) {
    border = DRACULA_CYAN;
    border_w = 2.4f;
  } else if (is_selected) {
    border = DRACULA_PURPLE;
    border_w = 2.2f;
  } else if (hovered) {
    border = DRACULA_FG;
    border_w = 1.5f;
  }

  ImDrawList_AddRectFilledEx(dl, p0, p1, rgba_u32(bg), 5.0f, 0);

  if (s->occupied && def != NULL) {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    const bool icon_ok =
        atlas_ok && item_atlas_get_uv(s->def_id, def, &u0, &v0, &u1, &v1);
    if (icon_ok) {
      const float pad = 8.0f;
      ImDrawList_AddImageEx(dl, atlas_ref,
                            (ImVec2){ p0.x + pad, p0.y + pad },
                            (ImVec2){ p1.x - pad, p1.y - pad },
                            (ImVec2){ u0, v0 },
                            (ImVec2){ u1, v1 },
                            rgba_u32(IR_COLOR_WHITE));
    } else {
      ImDrawList_AddText(dl, (ImVec2){ p0.x + 6.0f, p0.y + 30.0f },
                         rgba_u32(DRACULA_FG), def->name);
    }

    if (s->equipped) {
      ImDrawList_AddRectFilledEx(dl, (ImVec2){ p0.x + 3.0f, p0.y + 3.0f },
                                 (ImVec2){ p0.x + 23.0f, p0.y + 19.0f },
                                 rgba_u32(DRACULA_GREEN), 3.0f, 0);
      ImDrawList_AddText(dl, (ImVec2){ p0.x + 6.0f, p0.y + 4.0f },
                         rgba_u32(IR_COLOR_BG), "E");
    }

    if (s->upgraded) {
      ImDrawList_AddRectFilledEx(dl, (ImVec2){ p1.x - 20.0f, p0.y + 3.0f },
                                 (ImVec2){ p1.x - 3.0f, p0.y + 19.0f },
                                 rgba_u32(DRACULA_CYAN), 3.0f, 0);
      ImDrawList_AddText(dl, (ImVec2){ p1.x - 16.0f, p0.y + 4.0f },
                         rgba_u32(IR_COLOR_BG), "+");
    }

    char badge[16];
    badge[0] = '\0';
    if (def->category == IR_ITEM_CAT_WEAPON && def->mag_capacity > 0u) {
      snprintf(badge, sizeof(badge), "%u", (unsigned)s->loaded_ammo);
    } else if (s->quantity > 1u) {
      snprintf(badge, sizeof(badge), "x%u", (unsigned)s->quantity);
    }
    if (badge[0] != '\0') {
      const float bw = (float)strlen(badge) * 7.5f + 8.0f;
      ImDrawList_AddRectFilledEx(dl,
                                 (ImVec2){ p1.x - bw - 3.0f, p1.y - 19.0f },
                                 (ImVec2){ p1.x - 3.0f, p1.y - 3.0f },
                                 rgba_u32(IR_COLOR_INV_BADGE_BG), 3.0f, 0);
      ImDrawList_AddText(dl, (ImVec2){ p1.x - bw + 1.0f, p1.y - 18.0f },
                         rgba_u32(DRACULA_YELLOW), badge);
    }
  }

  ImDrawList_AddRectEx(dl, p0, p1, rgba_u32(border), 5.0f, border_w, 0);

  char popup_id[40];
  snprintf(popup_id, sizeof(popup_id), "inv_ctx_%d", (int)slot_idx);
  bool popup_open = false;
  if (s->occupied && def != NULL) {
    if (igBeginPopupContextItemEx(popup_id, ImGuiPopupFlags_MouseButtonRight)) {
      popup_open = true;
      inv->selected_slot = slot_idx;
      igTextColored(rgba_v4(DRACULA_PURPLE), "%s", def->name);
      igSeparator();

      const bool can_use = (def->actions & IR_ITEM_ACT_USE) != 0u;
      const bool can_equip = (def->actions & IR_ITEM_ACT_EQUIP) != 0u;
      const bool can_combine = (def->actions & IR_ITEM_ACT_COMBINE) != 0u;
      const bool can_discard = (def->actions & IR_ITEM_ACT_DISCARD) != 0u &&
                               def->category != IR_ITEM_CAT_KEY;
      const bool combining_this = inv->combine_source_slot == slot_idx;
      const bool moving_this = inv->move_source_slot == slot_idx;

      if (igMenuItemEx("Use", NULL, false, can_use)) {
        const uint16_t used_def = s->def_id;
        inv->combine_source_slot = -1;
        inv->move_source_slot = -1;
        if (inventory_use_slot(inv, slot_idx)) {
          (void)map_reveal_apply_map_item(map_reveal, used_def);
        }
      }
      if (igMenuItemEx(s->equipped ? "Unequip" : "Equip", NULL, s->equipped,
                       can_equip)) {
        inv->combine_source_slot = -1;
        inv->move_source_slot = -1;
        (void)inventory_equip_slot(inv, slot_idx);
      }
      if (igMenuItemEx(combining_this ? "Cancel Combine" : "Combine", NULL,
                       combining_this, can_combine)) {
        inv->move_source_slot = -1;
        inv->combine_source_slot = combining_this ? -1 : slot_idx;
      }
      if (igMenuItemEx(moving_this ? "Cancel Move" : "Move / Swap", NULL,
                       moving_this, true)) {
        inv->combine_source_slot = -1;
        inv->move_source_slot = moving_this ? -1 : slot_idx;
      }
      if (igMenuItemEx(inv->examining && inv->selected_slot == slot_idx
                           ? "Hide Examine"
                           : "Examine",
                       NULL, inv->examining && inv->selected_slot == slot_idx,
                       true)) {
        inv->examining = !inv->examining;
      }
      igSeparator();
      if (igMenuItemEx("Discard", NULL, false, can_discard)) {
        (void)inventory_discard_slot(inv, slot_idx);
      }
      igEndPopup();
    }
  }

  if (hovered && !popup_open && igBeginTooltip()) {
    if (s->occupied && def != NULL) {
      if (s->quantity > 1u) {
        igText("%s (x%u)", def->name, (unsigned)s->quantity);
      } else {
        igText("%s", def->name);
      }
      if (is_comb_target && comb_preview != NULL) {
        igTextColored(rgba_v4(DRACULA_GREEN), "Left-click to Combine: %s",
                      comb_preview);
      } else if (inv->move_source_slot >= 0 && inv->move_source_slot != slot_idx) {
        igTextColored(rgba_v4(DRACULA_CYAN), "Left-click to Swap");
      } else {
        igTextDisabled("Right-click for actions");
      }
    } else if (inv->move_source_slot >= 0) {
      igTextColored(rgba_v4(DRACULA_CYAN), "Left-click to Move here");
    } else {
      igTextDisabled("Empty Slot");
    }
    igEndTooltip();
  }

  if (clicked) {
    if (inv->combine_source_slot >= 0) {
      const int32_t src = inv->combine_source_slot;
      inv->combine_source_slot = -1;
      if (src != slot_idx && s->occupied) {
        if (inventory_combine_slots(inv, src, slot_idx)) {
          inv->selected_slot = inv->slots[src].occupied ? src : slot_idx;
          inv->examining = false;
        }
      }
    } else if (inv->move_source_slot >= 0) {
      const int32_t src = inv->move_source_slot;
      inv->move_source_slot = -1;
      if (src != slot_idx) {
        (void)inventory_swap_slots(inv, src, slot_idx);
      }
    } else {
      inv->selected_slot = slot_idx;
      inv->examining = false;
    }
  }
}

void inventory_ui_build(AppState* state) {
  if (state == NULL || !state->inventory_open) {
    if (state != NULL) {
      state->inv_x0 = 0.0f;
      state->inv_y0 = 0.0f;
      state->inv_x1 = 0.0f;
      state->inv_y1 = 0.0f;
    }
    return;
  }

  IrInventory* inv = &state->inventory;
  const float vw = state->camera.viewport_w > 0.0f ? state->camera.viewport_w : 1600.0f;
  const float vh = state->camera.viewport_h > 0.0f ? state->camera.viewport_h : 900.0f;
  const float win_w = 760.0f;
  const float rows_f = (float)((inv->capacity + IR_INV_COLS - 1u) / IR_INV_COLS);
  const float grid_h = rows_f * IR_INV_SLOT_PX + (rows_f - 1.0f) * IR_INV_SLOT_GAP;
  const float win_h = (grid_h + 180.0f) > 540.0f ? (grid_h + 180.0f) : 540.0f;

  igSetNextWindowPos((ImVec2){ (vw - win_w) * 0.5f, (vh - win_h) * 0.5f },
                     ImGuiCond_Appearing);
  igSetNextWindowSize((ImVec2){ win_w, win_h }, ImGuiCond_Always);

  bool open = state->inventory_open;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
  if (igBegin("Inventory - Rhodes Hill Care Center", &open, flags)) {
    const ImVec2 wp = igGetWindowPos();
    const ImVec2 ws = igGetWindowSize();
    state->inv_x0 = wp.x;
    state->inv_y0 = wp.y;
    state->inv_x1 = wp.x + ws.x;
    state->inv_y1 = wp.y + ws.y;

    /* Top status strip */
    const IrRgba cond_col = condition_color(inv);
    igTextColored(rgba_v4(cond_col), "%s  %d/%d HP",
                  inventory_health_condition(inv), (int)inv->health,
                  (int)inv->max_health);
    igSameLineEx(0.0f, 18.0f);
    igTextColored(rgba_v4(DRACULA_PINK), "Blood: %u/%u",
                  (unsigned)inv->blood_samples, (unsigned)inv->blood_capacity);
    igSameLineEx(0.0f, 18.0f);
    char wep_buf[64];
    igTextColored(rgba_v4(DRACULA_CYAN), "Equipped: %s",
                  equipped_weapon_label(inv, wep_buf, sizeof(wep_buf)));
    igSameLineEx(0.0f, 18.0f);
    igTextColored(rgba_v4(DRACULA_FG), "Slots: %u/%u",
                  (unsigned)inventory_used_slots(inv), (unsigned)inv->capacity);
    igSameLineEx(0.0f, 14.0f);
    if (igButton("Test -35 HP")) {
      inventory_damage_player(inv, 35);
    }

    igSeparator();

    const bool atlas_ok = item_atlas_ready();
    const ImTextureRef atlas_ref = item_atlas_imtexture_ref();
    const uint32_t total_rows =
        (inv->capacity + IR_INV_COLS - 1u) / IR_INV_COLS;
    const float grid_pane_w =
        (float)IR_INV_COLS * IR_INV_SLOT_PX +
        (float)(IR_INV_COLS - 1u) * IR_INV_SLOT_GAP + 20.0f;

    /* Left column: 4x4 (expandable) inventory grid */
    if (igBeginChild("inv_grid_pane", (ImVec2){ grid_pane_w, -42.0f }, 0, 0)) {
      if (inv->combine_source_slot >= 0) {
        igTextColored(rgba_v4(DRACULA_GREEN),
                      "COMBINE MODE - Select a green target slot");
      } else if (inv->move_source_slot >= 0) {
        igTextColored(rgba_v4(DRACULA_CYAN),
                      "MOVE MODE - Select destination slot");
      } else {
        igTextColored(rgba_v4(DRACULA_COMMENT),
                      "4x%u Case Grid (Right-click item for actions)",
                      (unsigned)total_rows);
      }
      igSpacing();

      for (uint32_t r = 0; r < total_rows; ++r) {
        for (uint32_t c = 0; c < IR_INV_COLS; ++c) {
          const uint32_t idx = r * IR_INV_COLS + c;
          if (c > 0u) {
            igSameLineEx(0.0f, IR_INV_SLOT_GAP);
          }
          draw_grid_slot(inv, &state->map_reveal, (int32_t)idx,
                         idx >= inv->capacity, atlas_ref, atlas_ok);
        }
        if (r + 1u < total_rows) {
          igDummy((ImVec2){ 0.0f, 2.0f });
        }
      }
    }
    igEndChild();

    igSameLineEx(0.0f, 12.0f);

    /* Right column: Selected item preview, actions & examine details */
    if (igBeginChild("inv_detail_pane", (ImVec2){ 0.0f, -42.0f }, 0, 0)) {
      const bool valid_sel = inv->selected_slot >= 0 &&
                             (uint32_t)inv->selected_slot < inv->capacity &&
                             inv->slots[inv->selected_slot].occupied;
      if (!valid_sel) {
        igTextColored(rgba_v4(DRACULA_PURPLE), "No Item Selected");
        igSeparator();
        igTextWrapped(
            "Explore the Care Center and press [E] near any item icon (or click "
            "a nearby item) to collect it into your 4x4 inventory.\n\n"
            "Right-click any occupied slot on the left to Use, Equip, "
            "Combine/Craft, Move, Examine, or Discard items.");
        igSpacing();
        igTextColored(rgba_v4(DRACULA_CYAN), "Crafting Quick Guide");
        igBulletText("Green Herb + Green Herb -> Mixed Herb (G+G)");
        igBulletText("Mixed (G+G) + Green Herb -> Mixed (G+G+G)");
        igBulletText("Green Herb + Blood Collector (60) -> Med Injector");
        igBulletText("Scrap + Blood Collector (40) -> Handgun Ammo x8");
        igBulletText("Rare Metal + Blood Collector (80) -> 12.7x55mm x2");
        igBulletText("Empty Bottle + Blood Collector (60) -> Molotov");
        igBulletText("Ink Ribbon Tin + Blood Collector (40) -> Ink Ribbon");
      } else {
        const int32_t sel = inv->selected_slot;
        const IrInvSlot* slot = &inv->slots[sel];
        const IrItemDef* def = items_get_def(slot->def_id);
        if (def != NULL) {
          float u0 = 0.0f;
          float v0 = 0.0f;
          float u1 = 0.0f;
          float v1 = 0.0f;
          const bool icon_ok = atlas_ok && item_atlas_get_uv(
              slot->def_id, def, &u0, &v0, &u1, &v1);
          if (icon_ok) {
            igImageEx(atlas_ref, (ImVec2){ 76.0f, 76.0f },
                      (ImVec2){ u0, v0 },
                      (ImVec2){ u1, v1 });
            igSameLineEx(0.0f, 12.0f);
          }
          igBeginGroup();
          igTextColored(rgba_v4(DRACULA_FG), "%s", def->name);
          igTextColored(rgba_v4(DRACULA_PURPLE), "%s",
                        items_category_name(def->category));
          if (def->category == IR_ITEM_CAT_WEAPON && def->mag_capacity > 0u) {
            const uint16_t max_mag =
                (uint16_t)(def->mag_capacity + (slot->upgraded ? 4u : 0u));
            igText("Loaded: %u / %u%s", (unsigned)slot->loaded_ammo,
                   (unsigned)max_mag, slot->upgraded ? " [Compensator]" : "");
          } else if (def->max_stack > 1u) {
            igText("Quantity: %u / %u", (unsigned)slot->quantity,
                   (unsigned)def->max_stack);
          }
          if (slot->equipped) {
            igTextColored(rgba_v4(DRACULA_GREEN), "[EQUIPPED]");
          }
          igEndGroup();

          igSeparator();
          igTextColored(rgba_v4(DRACULA_COMMENT),
                        "Right-click this item in the grid for actions.");
          igSpacing();
          if (inv->examining) {
            igTextColored(rgba_v4(DRACULA_YELLOW), "Examine - %s", def->name);
            igTextWrapped("%s", def->description);
            if (slot->def_id == IR_ITEM_LEATHERBOUND_NOTEBOOK &&
                inv->chairman_code_revealed) {
              igSpacing();
              igTextColored(
                  rgba_v4(DRACULA_GREEN),
                  "Graphite Shading Result: Moon - Sun - Star - Moon (Chairman's Puzzle Box)");
            }
          } else {
            igTextColored(rgba_v4(DRACULA_CYAN), "Overview");
            igTextWrapped("%s", def->description);
          }
          igSpacing();
          igSeparator();
          igTextColored(rgba_v4(DRACULA_COMMENT), "Crafting Quick Guide");
          igBulletText("Green Herb + Green Herb -> Mixed (G+G)");
          igBulletText("Mixed (G+G) + Green Herb -> Mixed (G+G+G)");
          igBulletText("Green Herb + Blood (60) -> Med Injector");
          igBulletText("Scrap + Blood (40) -> Handgun Ammo x8");
          igBulletText("Rare Metal + Blood (80) -> 12.7x55mm x2");
          igBulletText("Empty Bottle + Blood (60) -> Molotov");
          igBulletText("Ink Ribbon Tin + Blood (40) -> Ink Ribbon");
        }
      }
    }
    igEndChild();

    /* Bottom status / feedback strip */
    igSeparator();
    if (inv->status_msg[0] != '\0') {
      igTextColored(rgba_v4(DRACULA_GREEN), "%s", inv->status_msg);
    } else {
      igTextColored(rgba_v4(DRACULA_COMMENT),
                    "Press [I] or [Tab] to close Inventory | [E] Pick up nearby items on map");
    }
  }
  igEnd();

  state->inventory_open = open;
  if (!open) {
    inv->combine_source_slot = -1;
    inv->move_source_slot = -1;
  }
}
