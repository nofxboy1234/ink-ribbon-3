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

