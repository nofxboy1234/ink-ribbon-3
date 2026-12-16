/*
  Single translation unit hosting every third-party implementation:
  sokol_app, sokol_gfx, sokol_glue, sokol_log, sokol_time, sokol_gl,
  sokol_fontstash (with fontstash + stb_truetype) and sokol_imgui (using the
  dcimgui C bindings). Build flags select the SOKOL_GLCORE backend.
*/

#define SOKOL_IMPL
#define SOKOL_GLCORE
#define SOKOL_IMGUI_IMPL
#define SOKOL_FONTSTASH_IMPL
#define FONTSTASH_IMPLEMENTATION
#define STB_TRUETYPE_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"
#include "sokol_time.h"
#include "cimgui.h"
#include "sokol_gl.h"
#include "fontstash.h"
#include "sokol_fontstash.h"
#include "sokol_imgui.h"
#include "stb_image.h"

