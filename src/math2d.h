#ifndef IR_MATH2D_H
#define IR_MATH2D_H

#include <math.h>

#define IR_PI 3.14159265358979323846f

typedef struct IrVec2 {
  float x;
  float y;
} IrVec2;

static inline float ir_clampf(float v, float lo, float hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

static inline float ir_minf(float a, float b) {
  return a < b ? a : b;
}

static inline float ir_maxf(float a, float b) {
  return a > b ? a : b;
}

static inline IrVec2 ir_v2(float x, float y) {
  const IrVec2 v = { x, y };
  return v;
}

static inline IrVec2 ir_v2_add(IrVec2 a, IrVec2 b) {
  return ir_v2(a.x + b.x, a.y + b.y);
}

static inline IrVec2 ir_v2_sub(IrVec2 a, IrVec2 b) {
  return ir_v2(a.x - b.x, a.y - b.y);
}

static inline IrVec2 ir_v2_scale(IrVec2 v, float s) {
  return ir_v2(v.x * s, v.y * s);
}

static inline float ir_v2_len(IrVec2 v) {
  return sqrtf(v.x * v.x + v.y * v.y);
}

static inline IrVec2 ir_v2_normalize(IrVec2 v) {
  const float len = ir_v2_len(v);
  if (len <= 1e-12f) {
    return ir_v2(0.0f, 0.0f);
  }
  return ir_v2(v.x / len, v.y / len);
}

static inline float ir_v2_dot(IrVec2 a, IrVec2 b) {
  return a.x * b.x + a.y * b.y;
}

static inline IrVec2 ir_v2_perp(IrVec2 v) {
  return ir_v2(-v.y, v.x);
}

static inline IrVec2 ir_v2_rotate(IrVec2 v, float angle) {
  const float c = cosf(angle);
  const float s = sinf(angle);
  return ir_v2(v.x * c - v.y * s, v.x * s + v.y * c);
}

static inline float ir_point_segment_dist2(IrVec2 p, IrVec2 a, IrVec2 b) {
  const IrVec2 ab = ir_v2_sub(b, a);
  const float len2 = ir_v2_dot(ab, ab);
  if (len2 <= 1e-12f) {
    const IrVec2 d = ir_v2_sub(p, a);
    return ir_v2_dot(d, d);
  }
  float t = ir_v2_dot(ir_v2_sub(p, a), ab) / len2;
  t = ir_clampf(t, 0.0f, 1.0f);
  const IrVec2 q = ir_v2_add(a, ir_v2_scale(ab, t));
  const IrVec2 d = ir_v2_sub(p, q);
  return ir_v2_dot(d, d);
}

#endif
