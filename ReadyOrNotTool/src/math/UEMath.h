// Unreal Engine math primitives.
//
// Coordinate system (Unreal Engine, all versions): left-handed, Z is up,
// +X is forward, +Y is right. Rotations are FRotator (Pitch, Yaw, Roll) in
// DEGREES, applied in that order. Matrices in UE are row-major.
//
// Scalar width: UE4 stores FVector as three floats; UE5 switched to double
// (FVector3d). Ready or Not's engine generation decides this and it has NOT
// been measured here -- see docs/OFFSET_RECIPES.md, "Engine version". Flip
// RON_DOUBLE_VECTORS if a dump shows 24-byte FVectors.
#pragma once

#include <cmath>
#include <cstdint>

#ifndef RON_DOUBLE_VECTORS
#define RON_DOUBLE_VECTORS 0
#endif

namespace ron::math {

#if RON_DOUBLE_VECTORS
using FReal = double;
#else
using FReal = float;
#endif

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr FReal kDegToRad = static_cast<FReal>(kPi / 180.0);
inline constexpr FReal kRadToDeg = static_cast<FReal>(180.0 / kPi);

struct FVector2D {
    FReal x{0};
    FReal y{0};
};

struct FVector {
    FReal x{0};
    FReal y{0};
    FReal z{0};

    constexpr FVector operator+(const FVector& o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr FVector operator-(const FVector& o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr FVector operator*(FReal s) const { return {x * s, y * s, z * s}; }

    constexpr FReal Dot(const FVector& o) const { return x * o.x + y * o.y + z * o.z; }
    FReal Length() const { return std::sqrt(x * x + y * y + z * z); }
    constexpr FReal LengthSquared() const { return x * x + y * y + z * z; }

    // Returns the zero vector when the input is degenerate, so callers can test
    // the result instead of propagating NaN.
    FVector Normalized() const {
        const FReal len = Length();
        if (!(len > FReal(1e-8))) return {0, 0, 0};
        return {x / len, y / len, z / len};
    }
};

struct FRotator {
    FReal pitch{0};
    FReal yaw{0};
    FReal roll{0};
};

// The three basis vectors of an FRotator, matching UE's FRotationMatrix.
struct FRotationAxes {
    FVector forward;  // AxisX
    FVector right;    // AxisY
    FVector up;       // AxisZ
};

inline bool IsFinite(FReal v) { return std::isfinite(static_cast<double>(v)); }
inline bool IsFinite(const FVector& v) { return IsFinite(v.x) && IsFinite(v.y) && IsFinite(v.z); }
inline bool IsFinite(const FRotator& r) { return IsFinite(r.pitch) && IsFinite(r.yaw) && IsFinite(r.roll); }

// Direct port of UE's FRotationMatrix construction.
FRotationAxes RotationToAxes(const FRotator& rotation);

// Forward unit vector of a rotation (== RotationToAxes(r).forward).
FVector RotationToForward(const FRotator& rotation);

}  // namespace ron::math
