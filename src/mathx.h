// Small vector / matrix helpers in the client's convention: row vectors, v' = v * M, translation in row 3.
#pragma once

#include <cmath>

namespace sb {

struct V3 {
  float x, y, z;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 norm(V3 a) {
  float l = len(a);
  return l > 1e-12f ? a * (1.0f / l) : V3{0, 0, 0};
}

struct M44 {
  float m[16];
};

inline M44 identity() {
  M44 r{};
  r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1;
  return r;
}

inline M44 mul(const M44& a, const M44& b) {
  M44 r;
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j)
      r.m[i * 4 + j] = a.m[i * 4 + 0] * b.m[0 * 4 + j] + a.m[i * 4 + 1] * b.m[1 * 4 + j] +
                       a.m[i * 4 + 2] * b.m[2 * 4 + j] + a.m[i * 4 + 3] * b.m[3 * 4 + j];
  return r;
}

// point (w = 1)
inline V3 xformP(V3 v, const float* m) {
  return {v.x * m[0] + v.y * m[4] + v.z * m[8] + m[12], v.x * m[1] + v.y * m[5] + v.z * m[9] + m[13],
          v.x * m[2] + v.y * m[6] + v.z * m[10] + m[14]};
}
// direction (w = 0)
inline V3 xformD(V3 v, const float* m) {
  return {v.x * m[0] + v.y * m[4] + v.z * m[8], v.x * m[1] + v.y * m[5] + v.z * m[9],
          v.x * m[2] + v.y * m[6] + v.z * m[10]};
}

// In place: M = M * D (D affine).
inline void postMul(float* M, const M44& D) {
  M44 a;
  for (int i = 0; i < 16; ++i) a.m[i] = M[i];
  M44 r = mul(a, D);
  for (int i = 0; i < 16; ++i) M[i] = r.m[i];
}

// Rotation (row-vector) about unit axis by angle.
inline M44 rotation(V3 axis, float ang) {
  float c = std::cos(ang), s = std::sin(ang), t = 1 - c;
  float x = axis.x, y = axis.y, z = axis.z;
  M44 r = identity();
  // column-vector R, transposed for row vectors
  r.m[0] = t * x * x + c;     r.m[4] = t * x * y - s * z; r.m[8] = t * x * z + s * y;
  r.m[1] = t * x * y + s * z; r.m[5] = t * y * y + c;     r.m[9] = t * y * z - s * x;
  r.m[2] = t * x * z - s * y; r.m[6] = t * y * z + s * x; r.m[10] = t * z * z + c;
  return r;
}

inline M44 translation(V3 t) {
  M44 r = identity();
  r.m[12] = t.x, r.m[13] = t.y, r.m[14] = t.z;
  return r;
}

}  // namespace sb
