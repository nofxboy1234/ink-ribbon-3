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

static void build_debug_window(const AppState* state) {
  igSetNextWindowPos(
      (ImVec2){ 12.0f, 12.0f },
      ImGuiCond_FirstUseEver);

  if (igBegin("Ink Ribbon - Debug", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
    igTextColored(IRV4(DRACULA_PURPLE), "INK RIBBON // CARE CENTER");
    igSeparator();
    const char* floor_name = "--";
    if (state->map_loaded && state->active_floor < state->map.floor_count) {
      floor_name = state->map.floors[state->active_floor].short_name;
    }
    igText("Floor: %s   Zoom: %.0f%%", floor_name,
           (double)(state->camera.zoom_factor * 100.0f));
    igText("Map: %s", state->map_loaded ? "data/care_center.irmap" : "not loaded");
    igSeparator();
    igText("Renderer: sokol_gfx + sokol_gl (vectors)");
    igText("Text:     sokol_fontstash");
    igText("UI:       sokol_imgui + dcimgui");
    igText("MSAA:     %d samples", sapp_sample_count());
    igSeparator();
    igText("Simulation paused (Debug Mode)");
    igTextDisabled("F1 or ` : toggle Play Mode");
    igTextDisabled("R / Home : reset 100%% view");
    igTextDisabled("1-4 : switch floor (B / 1F / 2F / 3F)");
  }
  igEnd();
}

void debug_ui_build(AppState* state) {
  const ImGuiIO* io = igGetIO();
  state->imgui_wants_mouse = io->WantCaptureMouse;
  state->imgui_wants_keyboard = io->WantCaptureKeyboard;
  if (state->mode != IR_MODE_DEBUG) {
    return;
  }
  build_fps_overlay(state);
  build_debug_window(state);
}

#undef IRV4
