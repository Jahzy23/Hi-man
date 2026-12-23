// ESP geometry.
//
// BuildDrawList is a pure function of a snapshot: it reads no game memory and
// touches no graphics API, so the box and bar geometry is covered by
// tests/test_esp.cpp. The renderer consumes the list it returns.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../math/Projection.h"
#include "../sdk/WorldSnapshot.h"

namespace ron::features {

struct Rect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const { return right - left; }
    float Height() const { return bottom - top; }
};

struct EspItem {
    uintptr_t actor = 0;

    bool hasBox = false;
    Rect box;

    bool hasHealthBar = false;
    float healthFraction = 0.0f;  // clamped to [0, 1]

    bool hasSnapline = false;
    math::FVector2D snaplineFrom;  // on the viewport edge
    math::FVector2D snaplineTo;    // the actor's feet

    std::string label;        // name and/or distance, already composed
    math::FVector2D labelAt;  // top-left of the label

    float distanceMetres = 0.0f;
    float depth = 0.0f;  // view-space depth, for painter's-algorithm ordering
};

enum class SnaplineOrigin { None, Bottom, Top, Centre };

struct EspSettings {
    bool enabled = false;
    bool drawBox = true;
    bool drawHealthBar = true;
    bool drawName = true;
    bool drawDistance = true;
    SnaplineOrigin snapline = SnaplineOrigin::None;

    // Box width as a fraction of its height. 0.45 suits a standing humanoid.
    float boxAspect = 0.45f;
    // Entities whose projected height is below this are too far to be legible.
    float minBoxHeightPixels = 6.0f;
    float maxDistanceMetres = 0.0f;  // 0 = no limit
};

// Builds the draw list, nearest last so later draws sit on top.
// Entities that do not project, or that project too small to read, are left
// out rather than drawn as a degenerate rectangle.
std::vector<EspItem> BuildDrawList(const sdk::WorldSnapshot& snapshot, const EspSettings& settings);

// Box from a pair of world positions. Exposed for testing and reuse.
// Returns false when either end does not project or the result is degenerate.
bool BuildBox(const math::FVector& feet, const math::FVector& head, const math::ViewInfo& view,
              const math::Viewport& viewport, float aspect, Rect& outBox);

}  // namespace ron::features
