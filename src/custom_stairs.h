#ifndef IR_CUSTOM_STAIRS_H
#define IR_CUSTOM_STAIRS_H

#include <stdint.h>

#include "theme.h"

/*
  Procedural visual staircase table for the custom Care Center map.

  The collision / transition trigger boxes in map->stairs (IrStair) are not
  visually aligned with the actual RE9 staircase artwork on every floor, so
  the custom map draws the real stair flights from this hand-measured table
  instead. Every value below was measured from the 2x RE9 floor fill atlases
  (floor_*_fill.png): exact tread bounds, tread count, world-space thickness,
  low -> high elevation direction, and the tinted tread gradient endpoints.
  Every flight is tagged with the IR_RE9_SECTIONS[] index that owns it so it
  fades in with that section's enter_alpha[].
*/

#define IR_CUSTOM_STAIR_SHAPE_STRAIGHT 0u
#define IR_CUSTOM_STAIR_SHAPE_CURVED   1u

typedef struct CustomVisualStair {
  uint8_t floor_id;
  uint8_t section_id;
  uint8_t shape;
  uint8_t tread_count;
  /* World-space bounds of the flight. Straight stairs fill this rectangle;
     curved fans use it as their bounding box. */
  float x0;
  float y0;
  float x1;
  float y1;
  /* Tread direction, lower elevation -> higher elevation. For straight stairs
     these are the centres of the lowest and highest tread bars; for curved
     fans they lie on the arc mid-radius at the low and high angles. */
  float start_x;
  float start_y;
  float end_x;
  float end_y;
  /* Tread thickness in world units (along the progression axis for straight
     stairs, tangential width for curved fans). */
  float thickness;
  uint32_t low_color; /* packed 0xAABBGGRR, from theme.h */
  uint32_t high_color;
  /* Curved fan geometry (IR_CUSTOM_STAIR_SHAPE_CURVED only). */
  float arc_cx;
  float arc_cy;
  float arc_r_in;
  float arc_r_out;
  float arc_angle_low;
  float arc_angle_high;
} CustomVisualStair;

static const CustomVisualStair IR_CUSTOM_STAIRS[] = {
  /* ---------------- 1F ---------------- */
  /* NW Stairway flight (west of the central divider). */
  {
    .floor_id = 0u, .section_id = 26u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 12u,
    .x0 = 289.5f, .y0 = 190.5f, .x1 = 312.5f, .y1 = 239.5f,
    .start_x = 301.0f, .start_y = 238.5f,
    .end_x = 301.0f, .end_y = 191.5f,
    .thickness = 2.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_037,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* NW Stairway top landing edge on the east side. */
  {
    .floor_id = 0u, .section_id = 26u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 1u,
    .x0 = 318.5f, .y0 = 190.5f, .x1 = 341.5f, .y1 = 193.0f,
    .start_x = 330.0f, .start_y = 191.75f,
    .end_x = 330.0f, .end_y = 191.75f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_087,
    .high_color = IR_COLOR_CUSTOM_STAIR_087
  },
  /* NW horizontal flight, vertical tread bars. */
  {
    .floor_id = 0u, .section_id = 26u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 6u,
    .x0 = 225.5f, .y0 = 250.0f, .x1 = 250.5f, .y1 = 272.0f,
    .start_x = 226.75f, .start_y = 261.0f,
    .end_x = 249.25f, .end_y = 261.0f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_048,
    .high_color = IR_COLOR_CUSTOM_STAIR_104
  },
  /* Guard Office entry steps (vertical tread bars). */
  {
    .floor_id = 0u, .section_id = 1u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 3u,
    .x0 = 664.0f, .y0 = 637.0f, .x1 = 675.5f, .y1 = 653.5f,
    .start_x = 665.25f, .start_y = 645.25f,
    .end_x = 674.25f, .end_y = 645.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_062,
    .high_color = IR_COLOR_CUSTOM_STAIR_104
  },
  /* Central Hall 1F north-west side steps. */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 3u,
    .x0 = 747.0f, .y0 = 412.5f, .x1 = 758.5f, .y1 = 444.0f,
    .start_x = 757.25f, .start_y = 428.25f,
    .end_x = 748.25f, .end_y = 428.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_069,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* Central Hall 1F north-east side steps. */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 3u,
    .x0 = 835.5f, .y0 = 412.5f, .x1 = 847.0f, .y1 = 444.0f,
    .start_x = 836.75f, .start_y = 428.25f,
    .end_x = 845.75f, .end_y = 428.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_074,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* Central Hall 1F west stair flight (fades into the stairwell opening). */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 8u,
    .x0 = 716.0f, .y0 = 444.0f, .x1 = 740.0f, .y1 = 480.5f,
    .start_x = 728.0f, .start_y = 479.25f,
    .end_x = 728.0f, .end_y = 445.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_BLACK,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* Central Hall 1F east stair flight (fades into the stairwell opening). */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 8u,
    .x0 = 852.0f, .y0 = 444.0f, .x1 = 876.0f, .y1 = 480.5f,
    .start_x = 864.0f, .start_y = 479.25f,
    .end_x = 864.0f, .end_y = 445.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_BLACK,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* Central Hall 1F west curved fan staircase. */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_CURVED, .tread_count = 11u,
    .x0 = 744.0f, .y0 = 446.0f, .x1 = 796.0f, .y1 = 510.0f,
    .start_x = 765.5f, .start_y = 499.8f,
    .end_x = 758.3f, .end_y = 453.3f,
    .thickness = 3.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_069B,
    .high_color = IR_COLOR_CUSTOM_STAIR_139,
    .arc_cx = 795.8f, .arc_cy = 471.6f,
    .arc_r_in = 29.8f, .arc_r_out = 50.4f,
    .arc_angle_low = 2.363176f, .arc_angle_high = 3.567453f
  },
  /* Central Hall 1F east curved fan staircase. */
  {
    .floor_id = 0u, .section_id = 41u,
    .shape = IR_CUSTOM_STAIR_SHAPE_CURVED, .tread_count = 11u,
    .x0 = 796.0f, .y0 = 446.0f, .x1 = 848.0f, .y1 = 510.0f,
    .start_x = 826.1f, .start_y = 499.8f,
    .end_x = 833.3f, .end_y = 453.3f,
    .thickness = 3.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_069B,
    .high_color = IR_COLOR_CUSTOM_STAIR_139,
    .arc_cx = 795.8f, .arc_cy = 471.6f,
    .arc_r_in = 29.8f, .arc_r_out = 50.4f,
    .arc_angle_low = 0.780162f, .arc_angle_high = -0.427606f
  },
  /* East Wing SE Stairway horizontal flight (vertical tread bars). */
  {
    .floor_id = 0u, .section_id = 7u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 13u,
    .x0 = 1283.0f, .y0 = 523.0f, .x1 = 1334.5f, .y1 = 546.5f,
    .start_x = 1284.0f, .start_y = 534.75f,
    .end_x = 1333.0f, .end_y = 534.75f,
    .thickness = 2.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_051,
    .high_color = IR_COLOR_CUSTOM_STAIR_098
  },
  /* East Wing SE Stairway vertical flight. */
  {
    .floor_id = 0u, .section_id = 7u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 12u,
    .x0 = 1338.5f, .y0 = 546.0f, .x1 = 1363.0f, .y1 = 602.5f,
    .start_x = 1350.75f, .start_y = 547.25f,
    .end_x = 1350.75f, .end_y = 601.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_104,
    .high_color = IR_COLOR_CUSTOM_STAIR_153
  },
  /* SW Stairway west flight. */
  {
    .floor_id = 0u, .section_id = 28u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 12u,
    .x0 = 318.5f, .y0 = 636.0f, .x1 = 341.5f, .y1 = 684.5f,
    .start_x = 330.0f, .start_y = 637.0f,
    .end_x = 330.0f, .end_y = 683.5f,
    .thickness = 2.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_038,
    .high_color = IR_COLOR_CUSTOM_STAIR_104
  },
  /* SW Stairway east flight (short upper run). */
  {
    .floor_id = 0u, .section_id = 28u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 3u,
    .x0 = 372.0f, .y0 = 676.0f, .x1 = 402.0f, .y1 = 687.0f,
    .start_x = 387.0f, .start_y = 685.75f,
    .end_x = 387.0f, .end_y = 677.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_062B,
    .high_color = IR_COLOR_CUSTOM_STAIR_105
  },
  /* SW Stairway connecting landing step. */
  {
    .floor_id = 0u, .section_id = 28u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 1u,
    .x0 = 347.5f, .y0 = 682.5f, .x1 = 371.5f, .y1 = 685.0f,
    .start_x = 359.5f, .start_y = 683.75f,
    .end_x = 359.5f, .end_y = 683.75f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_102,
    .high_color = IR_COLOR_CUSTOM_STAIR_102
  },
  /* South/Rehab Stairway upper shadowed tread bar. */
  {
    .floor_id = 0u, .section_id = 35u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 1u,
    .x0 = 1005.5f, .y0 = 822.0f, .x1 = 1008.5f, .y1 = 845.0f,
    .start_x = 1007.0f, .start_y = 833.5f,
    .end_x = 1007.0f, .end_y = 833.5f,
    .thickness = 3.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_071,
    .high_color = IR_COLOR_CUSTOM_STAIR_071
  },
  /* South/Rehab Stairway upper flight (vertical tread bars). */
  {
    .floor_id = 0u, .section_id = 35u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 4u,
    .x0 = 1010.5f, .y0 = 822.0f, .x1 = 1028.5f, .y1 = 845.0f,
    .start_x = 1027.0f, .start_y = 833.5f,
    .end_x = 1012.0f, .end_y = 833.5f,
    .thickness = 3.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_125,
    .high_color = IR_COLOR_CUSTOM_STAIR_139B
  },
  /* South/Rehab Stairway lower flight. */
  {
    .floor_id = 0u, .section_id = 35u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 12u,
    .x0 = 1031.0f, .y0 = 848.0f, .x1 = 1056.0f, .y1 = 897.5f,
    .start_x = 1043.5f, .start_y = 896.375f,
    .end_x = 1043.5f, .end_y = 849.125f,
    .thickness = 2.25f,
    .low_color = IR_COLOR_CUSTOM_STAIR_077,
    .high_color = IR_COLOR_CUSTOM_STAIR_118
  },

  /* ---------------- 2F ---------------- */
  /* NW Stairway west flight. */
  {
    .floor_id = 1u, .section_id = 59u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 11u,
    .x0 = 289.5f, .y0 = 190.5f, .x1 = 312.5f, .y1 = 239.5f,
    .start_x = 301.0f, .start_y = 238.25f,
    .end_x = 301.0f, .end_y = 191.75f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_097,
    .high_color = IR_COLOR_CUSTOM_STAIR_160
  },
  /* NW Stairway east flight. */
  {
    .floor_id = 1u, .section_id = 59u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 11u,
    .x0 = 318.5f, .y0 = 195.0f, .x1 = 341.5f, .y1 = 239.5f,
    .start_x = 330.0f, .start_y = 196.0f,
    .end_x = 330.0f, .end_y = 238.5f,
    .thickness = 2.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_041,
    .high_color = IR_COLOR_CUSTOM_STAIR_097
  },
  /* Central Hall 2F west stair. */
  {
    .floor_id = 1u, .section_id = 53u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 8u,
    .x0 = 716.0f, .y0 = 444.0f, .x1 = 740.0f, .y1 = 480.5f,
    .start_x = 728.0f, .start_y = 445.25f,
    .end_x = 728.0f, .end_y = 479.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_097,
    .high_color = IR_COLOR_CUSTOM_STAIR_146
  },
  /* Central Hall 2F east stair. */
  {
    .floor_id = 1u, .section_id = 53u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 8u,
    .x0 = 852.0f, .y0 = 444.0f, .x1 = 876.0f, .y1 = 480.5f,
    .start_x = 864.0f, .start_y = 445.25f,
    .end_x = 864.0f, .end_y = 479.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_097,
    .high_color = IR_COLOR_CUSTOM_STAIR_146
  },
  /* SW Stairway west flight. */
  {
    .floor_id = 1u, .section_id = 61u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 10u,
    .x0 = 318.5f, .y0 = 636.0f, .x1 = 341.5f, .y1 = 681.5f,
    .start_x = 330.0f, .start_y = 637.25f,
    .end_x = 330.0f, .end_y = 680.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_104,
    .high_color = IR_COLOR_CUSTOM_STAIR_160
  },
  /* SW Stairway east flight. */
  {
    .floor_id = 1u, .section_id = 61u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 9u,
    .x0 = 347.5f, .y0 = 636.0f, .x1 = 370.5f, .y1 = 673.0f,
    .start_x = 359.0f, .start_y = 671.875f,
    .end_x = 359.0f, .end_y = 637.125f,
    .thickness = 2.25f,
    .low_color = IR_COLOR_CUSTOM_STAIR_062,
    .high_color = IR_COLOR_CUSTOM_STAIR_104
  },
  /* East Wing SE Stairway vertical flight. */
  {
    .floor_id = 1u, .section_id = 63u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 12u,
    .x0 = 1339.0f, .y0 = 546.0f, .x1 = 1363.0f, .y1 = 602.5f,
    .start_x = 1351.0f, .start_y = 547.25f,
    .end_x = 1351.0f, .end_y = 601.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_104,
    .high_color = IR_COLOR_CUSTOM_STAIR_153
  },
  /* South/Rehab Stairway upper flight. */
  {
    .floor_id = 1u, .section_id = 68u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 6u,
    .x0 = 970.5f, .y0 = 681.0f, .x1 = 999.0f, .y1 = 707.5f,
    .start_x = 984.75f, .start_y = 706.25f,
    .end_x = 984.75f, .end_y = 682.25f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_090,
    .high_color = IR_COLOR_CUSTOM_STAIR_153
  },
  /* South/Rehab Stairway lower flight (vertical tread bars). */
  {
    .floor_id = 1u, .section_id = 68u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 4u,
    .x0 = 1000.5f, .y0 = 822.0f, .x1 = 1018.5f, .y1 = 845.0f,
    .start_x = 1017.0f, .start_y = 833.5f,
    .end_x = 1002.0f, .end_y = 833.5f,
    .thickness = 3.0f,
    .low_color = IR_COLOR_CUSTOM_STAIR_073,
    .high_color = IR_COLOR_CUSTOM_STAIR_153
  },

  /* ---------------- 3F ---------------- */
  /* NW Stairway 3F vestibule flight. */
  {
    .floor_id = 2u, .section_id = 75u,
    .shape = IR_CUSTOM_STAIR_SHAPE_STRAIGHT, .tread_count = 11u,
    .x0 = 318.5f, .y0 = 190.0f, .x1 = 341.5f, .y1 = 239.0f,
    .start_x = 330.0f, .start_y = 191.25f,
    .end_x = 330.0f, .end_y = 237.75f,
    .thickness = 2.5f,
    .low_color = IR_COLOR_CUSTOM_STAIR_090B,
    .high_color = IR_COLOR_CUSTOM_STAIR_160
  }
};

#endif
