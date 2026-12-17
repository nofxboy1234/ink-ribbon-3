#ifndef IR_MAP_REVEAL_H
#define IR_MAP_REVEAL_H

#include <stdbool.h>
#include <stdint.h>

#include "re9_map_sections.h"

/* Matches official RE9 app.GuiMapSectionStatus enum:
   Locked   (0): unexplored & unmapped — completely hidden
   Unlocked (1): revealed by a Map item — blank inner fill + dim walls/label
   Entered  (2): visited by player — detailed floor texture + crisp walls/label */
typedef enum IrMapSectionStatus {
  IR_MAP_SEC_LOCKED = 0,
  IR_MAP_SEC_UNLOCKED = 1,
  IR_MAP_SEC_ENTERED = 2
} IrMapSectionStatus;

typedef struct IrMapRevealState {
  uint8_t status[IR_RE9_SECTION_COUNT];
  float unlock_alpha[IR_RE9_SECTION_COUNT];
  float enter_alpha[IR_RE9_SECTION_COUNT];
  bool reveal_all;
} IrMapRevealState;

void map_reveal_init(IrMapRevealState* r);

/* Evaluate player position against RE9 section sensor polygons and advance
   smooth reveal/detail fade timers. Returns true if any new section was entered. */
bool map_reveal_update_player(IrMapRevealState* r, uint32_t floor_id,
                              float wx, float wy, float dt, bool snap_initial);

/* Reveal all sections belonging to a Care Center map item as UNLOCKED
   (West Wing Map, East Wing Map, Basement Floor Plan). Returns newly unlocked count. */
uint32_t map_reveal_apply_map_item(IrMapRevealState* r, uint16_t item_def_id);
uint32_t map_reveal_apply_bitmask(IrMapRevealState* r, uint8_t bitmask);

IrMapSectionStatus map_reveal_section_status(const IrMapRevealState* r,
                                             uint32_t sec_idx);

/* Highest reveal status among sections on floor_id containing (wx, wy) or
   within 'margin' world units of their sensor polygon boundary. */
IrMapSectionStatus map_reveal_point_status(const IrMapRevealState* r,
                                           uint32_t floor_id,
                                           float wx, float wy, float margin);

uint32_t map_reveal_count_min_status(const IrMapRevealState* r,
                                     IrMapSectionStatus min_status);

const IrRe9MapSectionDef* map_reveal_get_section(uint32_t sec_idx);

#endif
