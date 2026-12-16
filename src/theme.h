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
#define IR_COLOR_BG                IR_RGBA(0, 0, 0, 255)
#define IR_COLOR_WHITE             IR_RGBA(248, 248, 242, 255)
#define IR_COLOR_RED               IR_RGBA(255, 85, 85, 255)
#define IR_COLOR_BLUE              IR_RGBA(77, 166, 255, 255)
#define IR_COLOR_SHUTTER_STRIPE    IR_RGBA(201, 74, 90, 255)
#define IR_COLOR_SHUTTER_BG        IR_RGBA(28, 18, 22, 255)
#define IR_COLOR_LABEL             IR_RGBA(204, 204, 204, 230)

/* Dracula palette (debug UI, player arrow, waypoints, FPS). */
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

/* Authentic Resident Evil Requiem in-game map cursor & reticle palette. */
#define IR_COLOR_RE9_CURSOR_FILL   IR_RGBA(207, 201, 155, 255)
#define IR_COLOR_RE9_CURSOR_RING   IR_RGBA(154, 150, 118, 230)
#define IR_COLOR_RE9_CURSOR_DISC   IR_RGBA(14, 15, 18, 220)
#define IR_COLOR_RE9_CURSOR_GLOW   IR_RGBA(207, 201, 155, 56)
#define IR_COLOR_RE9_PLAYER_TINT   IR_RGBA(185, 180, 148, 255)
#define IR_COLOR_RE9_MAP_CURSOR    IR_RGBA(175, 178, 156, 255)
#define IR_COLOR_RE9_MAP_CURSOR_HI IR_RGBA(228, 222, 178, 255)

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

