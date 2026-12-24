// SPDX-License-Identifier: GPL-3.0-or-later
// WetSim: small math helpers (Skyrim axes: +X right, +Y forward, +Z up; game units).
#pragma once
#include <cmath>
#include <algorithm>

namespace ws
{
    constexpr float kPi = 3.14159265358979f;

    struct V3
    {
        float x = 0, y = 0, z = 0;
        V3() = default;
        constexpr V3(float a, float b, float c) : x(a), y(b), z(c) {}
        V3 operator+(const V3& o) const { return { x + o.x, y + o.y, z + o.z }; }
        V3 operator-(const V3& o) const { return { x - o.x, y - o.y, z - o.z }; }
        V3 operator*(float s) const { return { x * s, y * s, z * s }; }
        V3 operator-() const { return { -x, -y, -z }; }
        V3& operator+=(const V3& o) { x += o.x; y += o.y; z += o.z; return *this; }
        float operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
    };
    inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    inline float Len(const V3& a) { return std::sqrt(Dot(a, a)); }
    inline V3 Norm(const V3& a) { const float l = Len(a); return l > 1e-12f ? a * (1.0f / l) : V3(0, 0, 1); }

    // 3x3 matrix, rows. v' = M v
    struct M3
    {
        float m[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        V3 operator*(const V3& v) const { return { m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z, m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z }; }
        M3 operator*(const M3& o) const
        {
            M3 r;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
            return r;
        }
        M3 Transposed() const { M3 r; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r.m[i][j] = m[j][i]; return r; }
        M3 Inverse() const
        {
            const float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1], i = m[2][2];
            const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
            float det = a * A + b * B + c * C;
            if (std::fabs(det) < 1e-20f) return M3{};
            det = 1.0f / det;
            M3 r;
            r.m[0][0] = A * det; r.m[0][1] = -(b * i - c * h) * det; r.m[0][2] = (b * f - c * e) * det;
            r.m[1][0] = B * det; r.m[1][1] = (a * i - c * g) * det; r.m[1][2] = -(a * f - c * d) * det;
            r.m[2][0] = C * det; r.m[2][1] = -(a * h - b * g) * det; r.m[2][2] = (a * e - b * d) * det;
            return r;
        }
        static M3 RotX(float a) { M3 r; const float c = std::cos(a), s = std::sin(a); r.m[1][1] = c; r.m[1][2] = -s; r.m[2][1] = s; r.m[2][2] = c; return r; }
        static M3 RotY(float a) { M3 r; const float c = std::cos(a), s = std::sin(a); r.m[0][0] = c; r.m[0][2] = s; r.m[2][0] = -s; r.m[2][2] = c; return r; }
        static M3 RotZ(float a) { M3 r; const float c = std::cos(a), s = std::sin(a); r.m[0][0] = c; r.m[0][1] = -s; r.m[1][0] = s; r.m[1][1] = c; return r; }
        // rotation of angle (radians) about a unit axis
        static M3 AxisAngle(const V3& axis, float ang)
        {
            const V3 u = Norm(axis);
            const float c = std::cos(ang), s = std::sin(ang), t = 1 - c;
            M3 r;
            r.m[0][0] = t * u.x * u.x + c;       r.m[0][1] = t * u.x * u.y - s * u.z; r.m[0][2] = t * u.x * u.z + s * u.y;
            r.m[1][0] = t * u.x * u.y + s * u.z; r.m[1][1] = t * u.y * u.y + c;       r.m[1][2] = t * u.y * u.z - s * u.x;
            r.m[2][0] = t * u.x * u.z - s * u.y; r.m[2][1] = t * u.y * u.z + s * u.x; r.m[2][2] = t * u.z * u.z + c;
            return r;
        }
    };

    // affine transform: p' = R p + t (R may contain uniform scale)
    struct Xf
    {
        M3 r;
        V3 t;
        V3 operator*(const V3& p) const { return r * p + t; }
        Xf operator*(const Xf& o) const { return { r * o.r, r * o.t + t }; }
        Xf Inverse() const { const M3 ri = r.Inverse(); return { ri, -(ri * t) }; }
        // 3x4 row-major for HLSL (float3x4 / row_major)
        void To3x4(float out[12]) const
        {
            for (int i = 0; i < 3; ++i) {
                out[i * 4 + 0] = r.m[i][0]; out[i * 4 + 1] = r.m[i][1]; out[i * 4 + 2] = r.m[i][2]; out[i * 4 + 3] = t[i];
            }
        }
    };

    // 4x4 row-major (v' = M v, column vectors) for the camera
    struct M4
    {
        float m[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
        M4 operator*(const M4& o) const
        {
            M4 r;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j] + m[i][3] * o.m[3][j];
            return r;
        }
        static M4 LookAt(const V3& eye, const V3& at, const V3& up)
        {
            const V3 f = Norm(at - eye), s = Norm(Cross(f, up)), u = Cross(s, f);
            M4 r;  // view space: x right, y up, z forward (left handed, D3D)
            r.m[0][0] = s.x; r.m[0][1] = s.y; r.m[0][2] = s.z; r.m[0][3] = -Dot(s, eye);
            r.m[1][0] = u.x; r.m[1][1] = u.y; r.m[1][2] = u.z; r.m[1][3] = -Dot(u, eye);
            r.m[2][0] = f.x; r.m[2][1] = f.y; r.m[2][2] = f.z; r.m[2][3] = -Dot(f, eye);
            return r;
        }
        static M4 Perspective(float fovY, float aspect, float zn, float zf)
        {
            const float h = 1.0f / std::tan(fovY * 0.5f), w = h / aspect;
            M4 r;
            r.m[0][0] = w; r.m[1][1] = h; r.m[2][2] = zf / (zf - zn); r.m[2][3] = -zn * zf / (zf - zn); r.m[3][2] = 1; r.m[3][3] = 0;
            return r;
        }
        M4 Inverse() const
        {
            float a[4][8];
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i][j] : (j - 4 == i ? 1.0f : 0.0f);
            for (int c = 0; c < 4; ++c) {
                int piv = c;
                for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[piv][c])) piv = r;
                for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[piv][j]);
                const float d = a[c][c];
                if (std::fabs(d) < 1e-20f) return M4{};
                for (int j = 0; j < 8; ++j) a[c][j] /= d;
                for (int r = 0; r < 4; ++r) {
                    if (r == c) continue;
                    const float f = a[r][c];
                    for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
                }
            }
            M4 r;
            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) r.m[i][j] = a[i][j + 4];
            return r;
        }
        static M4 Ortho(float w, float h, float zn, float zf)
        {
            M4 r;
            r.m[0][0] = 2.0f / w; r.m[1][1] = 2.0f / h; r.m[2][2] = 1.0f / (zf - zn); r.m[2][3] = -zn / (zf - zn);
            return r;
        }
    };

    inline float Clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
    inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
    inline float SmoothStep(float a, float b, float x) { const float t = Clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t); }
    // exponential approach: rate per second
    inline float Approach(float cur, float target, float ratePerSec, float dt) { return target + (cur - target) * std::exp(-ratePerSec * dt); }
}
