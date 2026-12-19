#include <math.h>
#include <stddef.h>
#include <string.h>

#include "items_data.h"
#include "map_reveal.h"
#include "math2d.h"

static bool point_in_section_poly(const IrRe9MapSectionDef* sec,
                                  float px, float py) {
  const uint32_t n = sec->poly_count;
  if (n < 3u) {
    return false;
  }
  bool inside = false;
  uint32_t j = n - 1u;
  for (uint32_t i = 0u; i < n; ++i) {
    const float xi = sec->poly_x[i];
    const float yi = sec->poly_y[i];
    const float xj = sec->poly_x[j];
    const float yj = sec->poly_y[j];
    if (((yi > py) != (yj > py)) &&
        (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
      inside = !inside;
    }
    j = i;
  }
  return inside;
}

static float point_to_segment_dist2(float px, float py,
                                    float ax, float ay,
                                    float bx, float by) {
  const float abx = bx - ax;
  const float aby = by - ay;
  const float apx = px - ax;
  const float apy = py - ay;
  const float ab2 = abx * abx + aby * aby;
  float t = 0.0f;
  if (ab2 > 1e-6f) {
    t = ir_clampf((apx * abx + apy * aby) / ab2, 0.0f, 1.0f);
  }
  const float cx = ax + abx * t;
  const float cy = ay + aby * t;
  const float dx = px - cx;
  const float dy = py - cy;
  return dx * dx + dy * dy;
}

static bool point_near_section_poly(const IrRe9MapSectionDef* sec,
                                    float px, float py, float margin) {
  if (px < sec->min_x - margin || px > sec->max_x + margin ||
      py < sec->min_y - margin || py > sec->max_y + margin) {
    return false;
  }
  if (point_in_section_poly(sec, px, py)) {
    return true;
  }
  if (!(margin > 0.0f) || sec->poly_count < 2u) {
    return false;
  }
  const float max_d2 = margin * margin;
  const uint32_t n = sec->poly_count;
  uint32_t j = n - 1u;
  for (uint32_t i = 0u; i < n; ++i) {
    if (point_to_segment_dist2(px, py, sec->poly_x[j], sec->poly_y[j],
                               sec->poly_x[i], sec->poly_y[i]) <= max_d2) {
      return true;
    }
    j = i;
  }
  return false;
}

void map_reveal_init(IrMapRevealState* r) {
  if (r == NULL) {
    return;
  }
  memset(r, 0, sizeof(*r));
}

bool map_reveal_update_player(IrMapRevealState* r, uint32_t floor_id,
                              float wx, float wy, float dt, bool snap_initial) {
  if (r == NULL) {
    return false;
  }
  bool entered_new = false;
  /* Tight doorway sensor margin (2.5 world units) ensures walking across a
     door threshold immediately enters the room polygon, matching RE9 sensors. */
  const float sensor_margin = 2.5f;
  for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
    const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[i];
    if (sec->floor_id == floor_id &&
        point_near_section_poly(sec, wx, wy, sensor_margin)) {
      if (r->status[i] < (uint8_t)IR_MAP_SEC_ENTERED) {
        r->status[i] = (uint8_t)IR_MAP_SEC_ENTERED;
        entered_new = true;
      }
      if (snap_initial) {
        r->unlock_alpha[i] = 1.0f;
        r->enter_alpha[i] = 1.0f;
      }
    }
  }

  if (dt > 0.0f) {
    const float u_step = dt / 0.38f;
    const float e_step = dt / 0.34f;
    for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
      if (r->status[i] >= (uint8_t)IR_MAP_SEC_UNLOCKED) {
        r->unlock_alpha[i] = ir_minf(1.0f, r->unlock_alpha[i] + u_step);
      }
      if (r->status[i] >= (uint8_t)IR_MAP_SEC_ENTERED) {
        r->enter_alpha[i] = ir_minf(1.0f, r->enter_alpha[i] + e_step);
      }
    }
  }
  return entered_new;
}

uint32_t map_reveal_apply_bitmask(IrMapRevealState* r, uint8_t bitmask) {
  if (r == NULL || bitmask == 0u) {
    return 0u;
  }
  uint32_t newly_unlocked = 0u;
  for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
    if ((IR_RE9_SECTIONS[i].map_item_mask & bitmask) != 0u &&
        r->status[i] == (uint8_t)IR_MAP_SEC_LOCKED) {
      r->status[i] = (uint8_t)IR_MAP_SEC_UNLOCKED;
      newly_unlocked += 1u;
    }
  }
  return newly_unlocked;
}

uint32_t map_reveal_apply_map_item(IrMapRevealState* r, uint16_t item_def_id) {
  uint8_t bit = 0u;
  switch (item_def_id) {
    case IR_ITEM_CARE_CENTER_WEST_WING_MAP:
      bit = IR_RE9_MAP_BIT_WEST_WING;
      break;
    case IR_ITEM_CARE_CENTER_EAST_WING_MAP:
      bit = IR_RE9_MAP_BIT_EAST_WING;
      break;
    case IR_ITEM_CARE_CENTER_BASEMENT_FLOOR_PLAN:
      /* Basement removed from the kept Care Center map. */
      return 0u;
    default:
      return 0u;
  }
  return map_reveal_apply_bitmask(r, bit);
}

IrMapSectionStatus map_reveal_section_status(const IrMapRevealState* r,
                                             uint32_t sec_idx) {
  if (r == NULL || sec_idx >= IR_RE9_SECTION_COUNT) {
    return IR_MAP_SEC_LOCKED;
  }
  if (r->reveal_all) {
    return IR_MAP_SEC_ENTERED;
  }
  return (IrMapSectionStatus)r->status[sec_idx];
}

IrMapSectionStatus map_reveal_point_status(const IrMapRevealState* r,
                                           uint32_t floor_id,
                                           float wx, float wy, float margin) {
  if (r == NULL) {
    return IR_MAP_SEC_ENTERED;
  }
  if (r->reveal_all) {
    return IR_MAP_SEC_ENTERED;
  }
  IrMapSectionStatus best = IR_MAP_SEC_LOCKED;
  for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
    const IrRe9MapSectionDef* sec = &IR_RE9_SECTIONS[i];
    if (sec->floor_id != floor_id) {
      continue;
    }
    const IrMapSectionStatus st = (IrMapSectionStatus)r->status[i];
    if (st <= best) {
      continue;
    }
    if (point_near_section_poly(sec, wx, wy, margin)) {
      best = st;
      if (best == IR_MAP_SEC_ENTERED) {
        return best;
      }
    }
  }
  return best;
}

uint32_t map_reveal_count_min_status(const IrMapRevealState* r,
                                     IrMapSectionStatus min_status) {
  if (r == NULL) {
    return 0u;
  }
  if (r->reveal_all) {
    return IR_RE9_SECTION_COUNT;
  }
  uint32_t count = 0u;
  for (uint32_t i = 0u; i < IR_RE9_SECTION_COUNT; ++i) {
    if (r->status[i] >= (uint8_t)min_status) {
      count += 1u;
    }
  }
  return count;
}

const IrRe9MapSectionDef* map_reveal_get_section(uint32_t sec_idx) {
  if (sec_idx >= IR_RE9_SECTION_COUNT) {
    return NULL;
  }
  return &IR_RE9_SECTIONS[sec_idx];
}
