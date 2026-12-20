#ifndef IR_THEME_H
#define IR_THEME_H

#include <stdint.h>

/*
  Canonical Ink Ribbon color specification. Every rendering and UI module must
  include this header and use these constants; raw RGB literals are forbidden
  anywhere else in the codebase.
*/

typedef struct IrRgba {
  uint8_t r;
  uint8_t g;
  uint8_t b;
  uint8_t a;
} IrRgba;

_Static_assert(sizeof(IrRgba) == 4, "IrRgba must stay tightly packed");

#define IR_RGBA(r, g, b, a) \
  ((IrRgba){ (uint8_t)(r), (uint8_t)(g), (uint8_t)(b), (uint8_t)(a) })

/* Map, door and shutter colors. */
#define IR_COLOR_BG                IR_RGBA(6, 7, 9, 255)
#define IR_COLOR_WHITE             IR_RGBA(248, 248, 242, 255)
#define IR_COLOR_RED               IR_RGBA(218, 62, 62, 255)
#define IR_COLOR_BLUE              IR_RGBA(86, 152, 245, 255)
#define IR_COLOR_SHUTTER_STRIPE    IR_RGBA(205, 42, 48, 255)
#define IR_COLOR_SHUTTER_BG        IR_RGBA(16, 17, 19, 245)
#define IR_COLOR_SHUTTER_BORDER    IR_RGBA(112, 114, 112, 240)
#define IR_COLOR_SHUTTER_RAIL      IR_RGBA(64, 66, 64, 210)
#define IR_COLOR_LABEL             IR_RGBA(228, 228, 222, 240)
#define IR_COLOR_LABEL_SHADOW      IR_RGBA(4, 5, 7, 210)

/* Dracula palette (debug UI, waypoints, FPS). */
#define DRACULA_BG                 IR_RGBA(40, 42, 54, 245)
#define DRACULA_CURRENT            IR_RGBA(68, 71, 90, 255)
#define DRACULA_FG                 IR_RGBA(248, 248, 242, 255)
#define DRACULA_COMMENT            IR_RGBA(98, 114, 164, 255)
#define DRACULA_CYAN               IR_RGBA(139, 233, 253, 255)
#define DRACULA_GREEN              IR_RGBA(80, 250, 123, 255)
#define DRACULA_ORANGE             IR_RGBA(255, 184, 108, 255)
#define DRACULA_PINK               IR_RGBA(255, 121, 198, 255)
#define DRACULA_PURPLE             IR_RGBA(189, 147, 249, 255)
#define DRACULA_RED                IR_RGBA(255, 85, 85, 255)
#define DRACULA_YELLOW             IR_RGBA(241, 250, 140, 255)

/* Authentic Resident Evil Requiem in-game map palette (sampled from reference video). */
#define IR_COLOR_RE9_CURSOR_FILL   IR_RGBA(206, 200, 154, 255)
#define IR_COLOR_RE9_CURSOR_RING   IR_RGBA(158, 158, 138, 235)
#define IR_COLOR_RE9_CURSOR_DISC   IR_RGBA(14, 15, 18, 220)
#define IR_COLOR_RE9_CURSOR_GLOW   IR_RGBA(218, 212, 180, 155)
#define IR_COLOR_RE9_PLAYER_TINT   IR_RGBA(206, 200, 154, 255)
#define IR_COLOR_RE9_PLAYER_PULSE  IR_RGBA(224, 218, 188, 255)
#define IR_COLOR_RE9_MAP_CURSOR    IR_RGBA(162, 162, 142, 235)
#define IR_COLOR_RE9_MAP_CURSOR_HI IR_RGBA(224, 218, 178, 255)
#define IR_COLOR_RE9_DOOR_OPEN     IR_RGBA(134, 198, 228, 255)
#define IR_COLOR_RE9_DOOR_LOCKED   IR_RGBA(218, 62, 62, 255)
#define IR_COLOR_RE9_DOOR_KEY      IR_RGBA(86, 152, 245, 255)

/* Official RE9 aiming reticle green (measured from reference/aiming.mp4) & muzzle flash. */
#define IR_COLOR_AIM_RETICLE       IR_RGBA(83, 232, 88, 255)
#define IR_COLOR_AIM_RETICLE_DARK  IR_RGBA(6, 14, 7, 210)
#define IR_COLOR_FLASH_CORE        IR_RGBA(255, 255, 242, 255)
#define IR_COLOR_FLASH_MID         IR_RGBA(255, 232, 145, 235)
#define IR_COLOR_FLASH_OUTER       IR_RGBA(255, 148, 52, 165)

/* Official RE9 bottom-right weapon & ammo HUD palette. */
#define IR_COLOR_HUD_AMMO_OK        IR_RGBA(236, 242, 244, 255)
#define IR_COLOR_HUD_AMMO_FULL      IR_RGBA(178, 236, 188, 255)
#define IR_COLOR_HUD_AMMO_EMPTY     IR_RGBA(228, 74, 85, 255)
#define IR_COLOR_HUD_AMMO_RESERVE   IR_RGBA(146, 150, 152, 255)
#define IR_COLOR_HUD_AMMO_SHADOW    IR_RGBA(0, 0, 0, 210)
#define IR_COLOR_HUD_DURAB_FILL     IR_RGBA(120, 150, 126, 220)
#define IR_COLOR_HUD_DURAB_BG       IR_RGBA(104, 108, 106, 200)
#define IR_COLOR_HUD_DURAB_BORDER   IR_RGBA(0, 0, 0, 180)
#define IR_COLOR_HUD_INFINITY       IR_RGBA(246, 250, 250, 255)
#define IR_COLOR_HUD_KNIFE_TINT     IR_RGBA(242, 245, 245, 255)
#define IR_COLOR_HUD_DIVIDER_TINT   IR_RGBA(145, 150, 148, 215)
#define IR_COLOR_HUD_WEAPON_TINT    IR_RGBA(245, 247, 250, 255)
#define IR_COLOR_HUD_RELOAD_ICON    IR_RGBA(224, 232, 236, 215)

/* Official RE9 quick-weapon-switch cross palette (measured from quick-weapon-switch.mp4). */
#define IR_COLOR_QS_BOX_BG           IR_RGBA(20, 21, 25, 210)
#define IR_COLOR_QS_BOX_BORDER       IR_RGBA(92, 95, 102, 185)
#define IR_COLOR_QS_BOX_SEL_BG       IR_RGBA(92, 95, 102, 188)
#define IR_COLOR_QS_BOX_SEL_BORDER   IR_RGBA(236, 240, 244, 245)
#define IR_COLOR_QS_BOX_SEL_GLOW     IR_RGBA(232, 236, 242, 168)
#define IR_COLOR_QS_BOX_SIB_BG       IR_RGBA(44, 46, 52, 188)
#define IR_COLOR_QS_BOX_SIB_BORDER   IR_RGBA(170, 175, 184, 190)
#define IR_COLOR_QS_BOX_SIB_GLOW     IR_RGBA(214, 220, 228, 95)
#define IR_COLOR_QS_BOX_GHOST_BG     IR_RGBA(18, 20, 24, 42)
#define IR_COLOR_QS_BOX_GHOST_BORDER IR_RGBA(115, 120, 128, 62)
#define IR_COLOR_QS_DPAD_DIM         IR_RGBA(38, 40, 44, 220)
#define IR_COLOR_QS_DPAD_LIT         IR_RGBA(140, 144, 150, 240)
#define IR_COLOR_QS_ICON_DIM         IR_RGBA(198, 202, 208, 195)
#define IR_COLOR_QS_ICON_LIT         IR_RGBA(245, 248, 250, 255)

/* Authentic RE9 Map Screen frame & HUD palette. */
#define IR_COLOR_RE9_SURROUND      IR_RGBA(8, 9, 11, 238)
#define IR_COLOR_RE9_FRAME_LINE    IR_RGBA(126, 124, 104, 220)
#define IR_COLOR_RE9_FRAME_DIM     IR_RGBA(78, 76, 64, 165)
#define IR_COLOR_RE9_GOLD          IR_RGBA(206, 198, 154, 255)
#define IR_COLOR_RE9_GOLD_MUTED    IR_RGBA(146, 140, 108, 225)
#define IR_COLOR_RE9_TEXT          IR_RGBA(232, 232, 226, 245)
#define IR_COLOR_RE9_TEXT_DIM      IR_RGBA(156, 154, 142, 215)
#define IR_COLOR_RE9_TOOLTIP_BG    IR_RGBA(6, 8, 10, 218)
#define IR_COLOR_RE9_TAB_ACTIVE    IR_RGBA(248, 248, 245, 22)
#define IR_COLOR_RE9_MENU_WHITE    IR_RGBA(246, 246, 242, 255)
#define IR_COLOR_RE9_MENU_DIM      IR_RGBA(178, 180, 174, 210)
#define IR_COLOR_RE9_MENU_GLOW     IR_RGBA(245, 248, 255, 72)
#define IR_COLOR_RE9_GRID_DOT      IR_RGBA(198, 200, 192, 45)
#define IR_COLOR_RE9_GRID_DOT_HI   IR_RGBA(222, 224, 218, 96)
#define IR_COLOR_RE9_EDGE_FADE     IR_RGBA(6, 7, 9, 255)
#define IR_COLOR_RE9_PULSE_CORE    IR_RGBA(10, 11, 13, 255)
#define IR_COLOR_RE9_ROOM_MAPPED_FILL  IR_RGBA(22, 26, 32, 232)
#define IR_COLOR_RE9_ROOM_MAPPED_WALL  IR_RGBA(96, 100, 106, 205)
#define IR_COLOR_RE9_ROOM_ENTERED_TINT IR_RGBA(143, 143, 138, 245)
#define IR_COLOR_RE9_LABEL_MAPPED      IR_RGBA(108, 112, 118, 178)

/* Clean custom-art Care Center map palette. The wall/fill shades are sampled
   from the original entered map textures (ui2500_m030_001_0_0/0_1_iam.png)
   tinted by IR_COLOR_RE9_ROOM_ENTERED_TINT, and the mapped shades mirror the
   official RE9 progressive-reveal palette. */
#define IR_COLOR_CUSTOM_ROOM_FILL      IR_RGBA(22, 24, 26, 245)
#define IR_COLOR_CUSTOM_ROOM_MAPPED    IR_RGBA(16, 18, 22, 230)
#define IR_COLOR_CUSTOM_WALL           IR_RGBA(136, 142, 136, 255)
#define IR_COLOR_CUSTOM_WALL_MAPPED    IR_COLOR_RE9_ROOM_MAPPED_WALL
#define IR_COLOR_CUSTOM_STAIR_TREAD    IR_RGBA(86, 92, 86, 190)
#define IR_COLOR_CUSTOM_GRID_DOT       IR_RGBA(198, 200, 192, 22)
#define IR_COLOR_CUSTOM_GRID_DOT_HI    IR_RGBA(222, 224, 218, 48)

/* Map item backing & inventory grid slot tints. */
#define IR_COLOR_ITEM_BACKING      IR_RGBA(16, 18, 24, 210)
#define IR_COLOR_INV_SLOT_LOCKED   IR_RGBA(28, 30, 38, 220)
#define IR_COLOR_INV_LOCK_BORDER   IR_RGBA(68, 71, 90, 140)
#define IR_COLOR_INV_SLOT_EMPTY    IR_RGBA(35, 37, 48, 255)
#define IR_COLOR_INV_SLOT_USED     IR_RGBA(48, 51, 66, 255)
#define IR_COLOR_INV_SLOT_HOVER    IR_RGBA(62, 66, 86, 255)
#define IR_COLOR_INV_SLOT_COMBINE  IR_RGBA(42, 74, 58, 255)
#define IR_COLOR_INV_BADGE_BG      IR_RGBA(20, 22, 29, 230)

/*
  ImGui color conversion. Only expand these macros in translation units that
  include cimgui.h before theme.h (currently src/debug_ui.c).
*/
#define IR_RGBA_TO_IMVEC4(c) \
  ((ImVec4){ \
    .x = (float)(c).r / 255.0f, \
    .y = (float)(c).g / 255.0f, \
    .z = (float)(c).b / 255.0f, \
    .w = (float)(c).a / 255.0f, \
  })

#define DRACULA_GREEN_VEC4 IR_RGBA_TO_IMVEC4(DRACULA_GREEN)

#endif
