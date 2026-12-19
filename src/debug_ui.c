#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cimgui.h"

#include "sokol_app.h"

#include "app_state.h"
#include "debug_ui.h"
#include "theme.h"

#define IRV4(c) IR_RGBA_TO_IMVEC4(c)

void debug_ui_apply_dracula_theme(void) {
  igStyleColorsDark(NULL);

  ImGuiStyle* style = igGetStyle();
  style->WindowRounding = 6.0f;
  style->FrameRounding = 4.0f;
  style->WindowBorderSize = 1.0f;
  style->ChildBorderSize = 1.0f;
  style->PopupBorderSize = 1.0f;
  style->FrameBorderSize = 1.0f;
  style->TabBorderSize = 1.0f;

  ImVec4* colors = style->Colors;
  colors[ImGuiCol_Text] = IRV4(DRACULA_FG);
  colors[ImGuiCol_TextDisabled] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_WindowBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_ChildBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_PopupBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_Border] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_BorderShadow] = IRV4(DRACULA_BG);
  colors[ImGuiCol_FrameBg] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_FrameBgHovered] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_FrameBgActive] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_TitleBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_TitleBgActive] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TitleBgCollapsed] = IRV4(DRACULA_BG);
  colors[ImGuiCol_MenuBarBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_ScrollbarBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_ScrollbarGrab] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_ScrollbarGrabHovered] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_ScrollbarGrabActive] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_CheckMark] = IRV4(DRACULA_GREEN);
  colors[ImGuiCol_CheckboxSelectedBg] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_SliderGrab] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_SliderGrabActive] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_Button] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_ButtonHovered] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_ButtonActive] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_Header] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_HeaderHovered] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_HeaderActive] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_Separator] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_SeparatorHovered] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_SeparatorActive] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_ResizeGrip] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_ResizeGripHovered] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_ResizeGripActive] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_InputTextCursor] = IRV4(DRACULA_FG);
  colors[ImGuiCol_TabHovered] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_Tab] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TabSelected] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_TabSelectedOverline] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_TabDimmed] = IRV4(DRACULA_BG);
  colors[ImGuiCol_TabDimmedSelected] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TabDimmedSelectedOverline] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_PlotLines] = IRV4(DRACULA_CYAN);
  colors[ImGuiCol_PlotLinesHovered] = IRV4(DRACULA_PINK);
  colors[ImGuiCol_PlotHistogram] = IRV4(DRACULA_GREEN);
  colors[ImGuiCol_PlotHistogramHovered] = IRV4(DRACULA_ORANGE);
  colors[ImGuiCol_TableHeaderBg] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TableBorderStrong] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_TableBorderLight] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TableRowBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_TableRowBgAlt] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_TextLink] = IRV4(DRACULA_CYAN);
  colors[ImGuiCol_TextSelectedBg] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_TreeLines] = IRV4(DRACULA_COMMENT);
  colors[ImGuiCol_DragDropTarget] = IRV4(DRACULA_GREEN);
  colors[ImGuiCol_DragDropTargetBg] = IRV4(DRACULA_CURRENT);
  colors[ImGuiCol_UnsavedMarker] = IRV4(DRACULA_ORANGE);
  colors[ImGuiCol_NavCursor] = IRV4(DRACULA_PURPLE);
  colors[ImGuiCol_NavWindowingHighlight] = IRV4(DRACULA_FG);
  colors[ImGuiCol_NavWindowingDimBg] = IRV4(DRACULA_BG);
  colors[ImGuiCol_ModalWindowDimBg] = IRV4(DRACULA_BG);
}

static IrRgba door_display_color(uint8_t color) {
  if (color == DOOR_RED) {
    return IR_COLOR_RED;
  }
  if (color == DOOR_BLUE) {
    return IR_COLOR_BLUE;
  }
  return IR_COLOR_WHITE;
}

static const char* door_color_name(uint8_t color) {
  if (color == DOOR_RED) {
    return "Red";
  }
  if (color == DOOR_BLUE) {
    return "Blue";
  }
  return "White";
}

static char lower_ascii(char c) {
  if (c >= 'A' && c <= 'Z') {
    return (char)(c - 'A' + 'a');
  }
  return c;
}

static bool name_matches_filter(const char* name, const char* filter) {
  if (filter == NULL || filter[0] == '\0') {
    return true;
  }
  if (name == NULL) {
    return false;
  }
  for (size_t start = 0; name[start] != '\0'; ++start) {
    size_t i = 0;
    while (filter[i] != '\0' && name[start + i] != '\0' &&
           lower_ascii(name[start + i]) == lower_ascii(filter[i])) {
      ++i;
    }
    if (filter[i] == '\0') {
      return true;
    }
  }
  return false;
}

static void build_fps_overlay(const AppState* state) {
  const ImGuiIO* io = igGetIO();
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration |
      ImGuiWindowFlags_NoInputs |
      ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoSavedSettings |
      ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav |
      ImGuiWindowFlags_NoBackground |
      ImGuiWindowFlags_AlwaysAutoResize;

  igSetNextWindowPosEx(
      (ImVec2){ io->DisplaySize.x - 12.0f, 12.0f },
      ImGuiCond_Always,
      (ImVec2){ 1.0f, 0.0f });
  if (igBegin("##ir_fps_overlay", NULL, flags)) {
    igTextColored(DRACULA_GREEN_VEC4, "FPS: %.0f (%.2f ms)", state->fps, state->frame_ms);
  }
  igEnd();
}

static bool color_selector_button(AppState* state, uint32_t door_index,
                                  uint8_t color, const char* label) {
  const IrRgba c = door_display_color(color);
  igPushStyleColorImVec4(ImGuiCol_Button, IRV4(c));
  igPushStyleColorImVec4(ImGuiCol_ButtonHovered, IRV4(c));
  igPushStyleColorImVec4(ImGuiCol_ButtonActive, IRV4(c));
  igPushStyleColorImVec4(ImGuiCol_Text, IRV4(DRACULA_BG));
  const bool clicked = igButton(label);
  igPopStyleColorEx(4);
  if (clicked) {
    app_state_set_door_color(state, door_index, color);
  }
  return clicked;
}

static void build_floor_selector(AppState* state) {
  const uint32_t floor_count =
      state->map_loaded && state->map.floor_count > 0u
          ? state->map.floor_count
          : 0u;
  for (uint32_t i = 0; i < floor_count && i < 3u; ++i) {
    if (i > 0) {
      igSameLine();
    }
    const bool active = state->map_loaded && i == state->active_floor;
    if (active) {
      igPushStyleColorImVec4(ImGuiCol_Button, IRV4(DRACULA_PURPLE));
      igPushStyleColorImVec4(ImGuiCol_ButtonHovered, IRV4(DRACULA_PINK));
      igPushStyleColorImVec4(ImGuiCol_ButtonActive, IRV4(DRACULA_PINK));
    }
    const char* label = "?";
    if (state->map_loaded && i < state->map.floor_count) {
      label = state->map.floors[i].short_name;
    } else {
      static const char* const fallback[3] = { "1F", "2F", "3F" };
      label = fallback[i];
    }
    if (igButtonEx(label, (ImVec2){ 54.0f, 28.0f })) {
      app_state_select_floor(state, i);
    }
    if (active) {
      igPopStyleColorEx(3);
    }
  }
}

static void build_door_list(AppState* state) {
  const IrMap* map = &state->map;
  igTextUnformatted("Door List");
  igSameLine();
  if (igButton("Unlock All Doors")) {
    app_state_unlock_all_doors(state);
  }
  igSetNextItemWidth(-1.0f);
  igInputText("##door_filter", state->door_filter, sizeof(state->door_filter),
              ImGuiInputTextFlags_None);
  if (igBeginChild("##door_list", (ImVec2){ 0.0f, 215.0f },
                   ImGuiChildFlags_Borders, 0)) {
    const float line_h = igGetTextLineHeight();
    for (uint32_t i = 0; i < map->door_count; ++i) {
      const IrDoor* door = &map->doors[i];
      if (door->floor_id != state->active_floor) {
        continue;
      }
      const char* name = map->string_table + door->name_offset;
      if (!name_matches_filter(name, state->door_filter)) {
        continue;
      }
      igPushIDInt((int)i);
      const ImVec2 pos = igGetCursorScreenPos();
      const IrRgba dot = door_display_color(door->color);
      ImDrawList_AddCircleFilled(igGetWindowDrawList(),
                                 (ImVec2){ pos.x + 8.0f, pos.y + line_h * 0.5f },
                                 4.0f, igGetColorU32ImVec4(IRV4(dot)), 12);
      char row[192];
      size_t len = 0;
      row[len++] = ' ';
      row[len++] = ' ';
      row[len++] = ' ';
      row[len++] = ' ';
      for (size_t k = 0; name[k] != '\0' && len + 1 < sizeof(row); ++k) {
        row[len++] = name[k];
      }
      row[len] = '\0';
      const bool selected = (int)i == state->selected_door_id;
      if (igSelectableEx(row, selected, ImGuiSelectableFlags_None,
                         (ImVec2){ 0.0f, 0.0f })) {
        state->selected_door_id = (int)i;
      }
      igPopID();
    }
  }
  igEndChild();
}

static void build_door_properties(AppState* state) {
  const IrMap* map = &state->map;
  igSeparatorText("Door Properties");
  const int sel = state->selected_door_id;
  if (sel < 0 || (uint32_t)sel >= map->door_count ||
      map->doors[sel].floor_id != state->active_floor) {
    igTextDisabled("No door selected. Click a door on the map or in the list.");
    return;
  }
  const uint32_t idx = (uint32_t)sel;
  const IrDoor* door = &map->doors[idx];
  const char* name = map->string_table + door->name_offset;
  const char* floor_name = map->floors[state->active_floor].short_name;
  igText("Door ID: %u", (unsigned)door->id);
  igText("Floor: %s", floor_name);
  igTextWrapped("Name: %s", name);
  igText("World: (%.1f, %.1f) -> (%.1f, %.1f)",
         (double)door->x0, (double)door->y0,
         (double)door->x1, (double)door->y1);
  if (door->color == DOOR_RED) {
    igTextColored(IRV4(DRACULA_RED), "Passability: Blocked (Impassable)");
  } else {
    igTextColored(IRV4(DRACULA_GREEN), "Passability: Passable");
  }
  igText("Color: %s", door_color_name(door->color));
  color_selector_button(state, idx, DOOR_WHITE, "White");
  igSameLine();
  color_selector_button(state, idx, DOOR_RED, "Red");
  igSameLine();
  color_selector_button(state, idx, DOOR_BLUE, "Blue");
}

static void build_overlay_section(AppState* state) {
  igSeparatorText("Debug Overlays");
  igCheckbox("Show Collision Walls, Railings & Shutters", &state->overlay_collision);
  igCheckbox("Show NavMesh Triangles & Door/Stair/Vertical Portals", &state->overlay_navmesh);
  igCheckbox("Show Pathfinding Raw Polyline vs Smoothed Spline", &state->overlay_path);
  igCheckbox("Show Player Collision Circle & Lookahead Point", &state->overlay_player);

  igSeparatorText("Progressive Map Reveal");
  const uint32_t entered =
      map_reveal_count_min_status(&state->map_reveal, IR_MAP_SEC_ENTERED);
  const uint32_t visible =
      map_reveal_count_min_status(&state->map_reveal, IR_MAP_SEC_UNLOCKED);
  igText("Sections: %u visited / %u mapped / %u total",
         (unsigned)entered, (unsigned)visible, (unsigned)IR_RE9_SECTION_COUNT);
  igCheckbox("Reveal All Rooms (Override)", &state->map_reveal.reveal_all);
  igCheckbox("Reveal All Items (Override)", &state->item_world.reveal_all);
  if (igButton("West Wing Map")) {
    (void)map_reveal_apply_bitmask(&state->map_reveal, IR_RE9_MAP_BIT_WEST_WING);
  }
  igSameLine();
  if (igButton("East Wing Map")) {
    (void)map_reveal_apply_bitmask(&state->map_reveal, IR_RE9_MAP_BIT_EAST_WING);
  }
  if (igButton("Reset Fog of War")) {
    map_reveal_init(&state->map_reveal);
    (void)map_reveal_update_player(&state->map_reveal, state->player.floor_id,
                                   state->player.x, state->player.y,
                                   0.0f, true);
  }
}

static void build_editor_window(AppState* state) {
  const ImGuiIO* io = igGetIO();
  igSetNextWindowPos((ImVec2){ 12.0f, 12.0f }, ImGuiCond_Always);
  igSetNextWindowSize((ImVec2){ 430.0f, io->DisplaySize.y - 24.0f },
                      ImGuiCond_Always);
  if (igBegin("Ink Ribbon - Map Editor", NULL, ImGuiWindowFlags_None)) {
    igTextColored(IRV4(DRACULA_PURPLE), "INK RIBBON // CARE CENTER");
    igSeparator();
    build_floor_selector(state);
    igSameLine();
    igText("Zoom: %.0f%%", (double)(state->camera.zoom_factor * 100.0f));
    if (igButton("Reset 100%")) {
      camera_reset(&state->camera,
                   state->active_floor == state->player.floor_id,
                   state->player.x, state->player.y);
    }
    igSeparator();
    if (state->map.modified) {
      igTextColored(IRV4(DRACULA_ORANGE), "* MODIFIED");
    } else {
      igTextColored(IRV4(DRACULA_GREEN), "SAVED");
    }
    igSameLine();
    if (igButton("Save (Ctrl+S)")) {
      (void)app_state_save_map(state);
    }
    igSameLine();
    igBeginDisabled(!state->map.modified);
    if (igButton("Revert")) {
      app_state_revert_map(state);
    }
    igEndDisabled();
    igSameLine();
    if (igButton("Inventory [I]")) {
      state->inventory_open = !state->inventory_open;
    }
    if (state->saved_toast_timer > 0.0f) {
      igSameLine();
      igTextColored(IRV4(DRACULA_GREEN), "Saved");
    }
    igSeparator();
    build_door_list(state);
    igSeparator();
    build_door_properties(state);
    igSeparator();
    build_overlay_section(state);
    igSeparator();
    igText("Renderer: sokol_gfx + sokol_gl");
    igText("Text: sokol_fontstash | UI: sokol_imgui");
    igText("MSAA: %d samples", sapp_sample_count());
    igText("Map: %s", state->map_loaded ? state->map_path : "not loaded");
    if (state->mode == IR_MODE_PLAN) {
      igTextColored(IRV4(DRACULA_ORANGE), "Simulation: PAUSED (Plan Mode)");
    } else {
      igTextColored(IRV4(DRACULA_GREEN), "Simulation: LIVE (Play Mode)");
    }
    igTextDisabled("F1 or ` : toggle Debug Overlay | P : Plan Mode | Ctrl+S : save");
  }
  igEnd();
}

static void build_quit_modal(AppState* state) {
  if (!state->show_quit_modal) {
    return;
  }
  const ImGuiIO* io = igGetIO();
  if (!igIsPopupOpen("Unsaved Changes", ImGuiPopupFlags_None)) {
    igOpenPopup("Unsaved Changes", ImGuiPopupFlags_None);
  }
  igSetNextWindowPosEx(
      (ImVec2){ io->DisplaySize.x * 0.5f, io->DisplaySize.y * 0.5f },
      ImGuiCond_Always,
      (ImVec2){ 0.5f, 0.5f });
  bool quit_after = false;
  if (igBeginPopupModal("Unsaved Changes", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
    igPushTextWrapPos(440.0f);
    igTextUnformatted("You have unsaved map modifications. Save changes before closing?");
    igPopTextWrapPos();
    igSeparator();
    if (igButton("Save & Quit")) {
      if (app_state_save_map(state)) {
        state->show_quit_modal = false;
        quit_after = true;
      }
    }
    igSameLine();
    if (igButton("Discard & Quit")) {
      state->show_quit_modal = false;
      quit_after = true;
    }
    igSameLine();
    if (igButton("Cancel")) {
      state->show_quit_modal = false;
      igCloseCurrentPopup();
    }
    igEndPopup();
  }
  if (quit_after) {
    sapp_quit();
  }
}

void debug_ui_build(AppState* state) {
  const ImGuiIO* io = igGetIO();
  state->imgui_wants_mouse = io->WantCaptureMouse;
  state->imgui_wants_keyboard = io->WantCaptureKeyboard;
  if (state->debug_open) {
    build_fps_overlay(state);
    state->editor_x0 = 12.0f;
    state->editor_y0 = 12.0f;
    state->editor_x1 = 442.0f;
    state->editor_y1 = io->DisplaySize.y - 12.0f;
    build_editor_window(state);
  } else {
    state->editor_x0 = 0.0f;
    state->editor_y0 = 0.0f;
    state->editor_x1 = 0.0f;
    state->editor_y1 = 0.0f;
  }
  build_quit_modal(state);
}

#undef IRV4
