// Math types and compact encodings for unit transforms.
//
// Size per unit (MiusPlayer: 38 bytes + 5-byte id, always):
//   position     x, z 1 cm over +-16 km (22 bits each), height 1 cm over -1..+4 km (19 bits)        63 bits
//   rotation     smallest-three quaternion, 2-bit index + 3 x 14 bits                                44 bits
//   at rest      1 bit; when moving: velocity 1 cm/s over +-160 m/s (15 bits x3),
//                angular 1 mrad/s over +-16 rad/s (15 bits x3)                                        1 / 91 bits
// = ~14 bytes for a unit standing still, ~25 bytes moving, and the entity index is delta-coded (usually 1 byte).
#pragma once
#include "serialize.h"
#include <cmath>

namespace fl {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3() {}
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3 &o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator-(const Vec3 &o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
    float dot(const Vec3 &o) const { return x * o.x + y * o.y + z * o.z; }
    float length() const { return std::sqrt(dot(*this)); }
};

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    float dot(const Quat &o) const { return x * o.x + y * o.y + z * o.z + w * o.w; }
    Quat normalized() const
    {
        float n = std::sqrt(x * x + y * y + z * z + w * w);
        if (n < 1e-8f) return Quat();
        return { x / n, y / n, z / n, w / n };
    }
};

// Normalised linear interpolation the short way round (smooth enough between snapshots 33-200 ms apart).
inline Quat nlerp(const Quat &a, Quat b, float t)
{
    if (a.dot(b) < 0) b = { -b.x, -b.y, -b.z, -b.w };
    Quat q{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t };
    return q.normalized();
}

// Angle between two orientations, radians.
inline float quat_angle(const Quat &a, const Quat &b)
{
    float d = std::fabs(a.dot(b));
    return d >= 1 ? 0.0f : 2.0f * std::acos(d);
}

// Integrate an angular velocity (rad/s, world frame) over dt. (Not for a unit's: the engine keeps that about its own axes.)
inline Quat integrate(const Quat &q, const Vec3 &w, float dt)
{
    Quat dq{ w.x * dt * 0.5f, w.y * dt * 0.5f, w.z * dt * 0.5f, 0 };
    Quat r{ q.x + (dq.w * q.x + dq.x * q.w + dq.y * q.z - dq.z * q.y),
            q.y + (dq.w * q.y - dq.x * q.z + dq.y * q.w + dq.z * q.x),
            q.z + (dq.w * q.z + dq.x * q.y - dq.y * q.x + dq.z * q.w),
            q.w + (dq.w * q.w - dq.x * q.x - dq.y * q.y - dq.z * q.z) };
    return r.normalized();
}

// Rotation matrix rows (the engine keeps 3 rows of 4 floats) <-> quaternion.
inline Quat quat_from_rows(const float r[3][4])
{
    Quat q;
    float t = r[0][0] + r[1][1] + r[2][2];
    if (t > 0) {
        float s = std::sqrt(t + 1.0f) * 2;
        q = { (r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s, 0.25f * s };
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        float s = std::sqrt(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2;
        q = { 0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s };
    } else if (r[1][1] > r[2][2]) {
        float s = std::sqrt(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2;
        q = { (r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s };
    } else {
        float s = std::sqrt(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2;
        q = { (r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s, (r[1][0] - r[0][1]) / s };
    }
    return q.normalized();
}

inline void rows_from_quat(const Quat &q, float r[3][4])
{
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    r[0][0] = 1 - 2 * (yy + zz); r[0][1] = 2 * (xy - wz);     r[0][2] = 2 * (xz + wy);     r[0][3] = 0;
    r[1][0] = 2 * (xy + wz);     r[1][1] = 1 - 2 * (xx + zz); r[1][2] = 2 * (yz - wx);     r[1][3] = 0;
    r[2][0] = 2 * (xz - wy);     r[2][1] = 2 * (yz + wx);     r[2][2] = 1 - 2 * (xx + yy); r[2][3] = 0;
}

struct Transform {
    Vec3 pos, lin, ang;       // position (x, height, z), linear velocity m/s, angular velocity rad/s
    Quat rot;
    float steer = 0;          // vehicles: steering angle, radians
};

// "Smallest three": drop the largest component (rebuilt from the others, made positive by flipping the sign).
template <class S> bool serialize_quat(S &s, Quat &q, int bits = 14)
{
    const float lim = 0.70710678f;
    const u32 maxq = (1u << bits) - 1;
    u32 largest = 0;
    float c[4] = { q.x, q.y, q.z, q.w };
    if (S::writing) {
        float best = -1;
        for (u32 i = 0; i < 4; i++) if (std::fabs(c[i]) > best) { best = std::fabs(c[i]); largest = i; }
    }
    FL_SER(s.bits(largest, 2));
    float sign = (S::writing && c[largest] < 0) ? -1.0f : 1.0f;
    float rest[3];
    for (u32 i = 0, j = 0; i < 4; i++) {
        if (i == largest) continue;
        u32 v = 0;
        if (S::writing) {
            float f = clamp(c[i] * sign, -lim, lim);
            v = (u32)std::lround((f + lim) / (2 * lim) * maxq);
        }
        FL_SER(s.bits(v, bits));
        if (v > maxq) return false;
        rest[j++] = (float)v / maxq * (2 * lim) - lim;
    }
    if (S::reading) {
        float sum = rest[0] * rest[0] + rest[1] * rest[1] + rest[2] * rest[2];
        float big = std::sqrt(sum < 1 ? 1 - sum : 0);
        float out[4];
        for (u32 i = 0, j = 0; i < 4; i++) out[i] = i == largest ? big : rest[j++];
        q = Quat{ out[0], out[1], out[2], out[3] }.normalized();
    }
    return true;
}

template <class S> bool serialize_transform(S &s, Transform &t)
{
    FL_SER(s.qfloat(t.pos.x, -16384, 16384, 0.01f));
    FL_SER(s.qfloat(t.pos.y, -1024, 4096, 0.01f));
    FL_SER(s.qfloat(t.pos.z, -16384, 16384, 0.01f));
    FL_SER(serialize_quat(s, t.rot));
    bool at_rest = S::writing && t.lin.length() < 0.005f && t.ang.length() < 0.0005f;
    FL_SER(s.boolean(at_rest));
    if (at_rest) {
        if (S::reading) t.lin = t.ang = Vec3();
    } else {
        FL_SER(s.qfloat(t.lin.x, -160, 160, 0.01f));
        FL_SER(s.qfloat(t.lin.y, -160, 160, 0.01f));
        FL_SER(s.qfloat(t.lin.z, -160, 160, 0.01f));
        FL_SER(s.qfloat(t.ang.x, -16, 16, 0.001f));
        FL_SER(s.qfloat(t.ang.y, -16, 16, 0.001f));
        FL_SER(s.qfloat(t.ang.z, -16, 16, 0.001f));
    }
    bool steers = S::writing && std::fabs(t.steer) >= 0.005f;
    FL_SER(s.boolean(steers));
    if (steers) FL_SER(s.qfloat(t.steer, -1.0f, 1.0f, 0.005f));
    else if (S::reading) t.steer = 0;
    return true;
}

}  // namespace fl
