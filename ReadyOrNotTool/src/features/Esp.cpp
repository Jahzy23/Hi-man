#include "Esp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ron::features {

bool BuildBox(const math::FVector& feet, const math::FVector& head, const math::ViewInfo& view,
              const math::Viewport& viewport, float aspect, Rect& outBox) {
    if (!(aspect > 0.0f) || !std::isfinite(aspect)) return false;

    math::FVector2D feetScreen{};
    math::FVector2D headScreen{};
    if (!math::WorldToScreen(feet, view, viewport, feetScreen)) return false;
    if (!math::WorldToScreen(head, view, viewport, headScreen)) return false;

    // The head must project above the feet. If it does not, the actor is
    // upside down relative to the camera or one of the two is a misread.
    const float height = static_cast<float>(feetScreen.y - headScreen.y);
    if (!(height > 0.0f) || !std::isfinite(height)) return false;

    const float halfWidth = height * aspect * 0.5f;
    const float centreX = static_cast<float>((feetScreen.x + headScreen.x) * 0.5);

    outBox.left = centreX - halfWidth;
    outBox.right = centreX + halfWidth;
    outBox.top = static_cast<float>(headScreen.y);
    outBox.bottom = static_cast<float>(feetScreen.y);
    return true;
}

std::vector<EspItem> BuildDrawList(const sdk::WorldSnapshot& snapshot, const EspSettings& settings) {
    std::vector<EspItem> items;
    if (!snapshot.valid || !settings.enabled) return items;
    items.reserve(snapshot.entities.size());

    for (const sdk::Entity& entity : snapshot.entities) {
        if (settings.maxDistanceMetres > 0.0f && entity.distanceMetres > settings.maxDistanceMetres) {
            continue;
        }

        EspItem item;
        item.actor = entity.actor;
        item.distanceMetres = entity.distanceMetres;
        item.depth = static_cast<float>(math::ViewDepth(entity.origin, snapshot.view));

        math::FVector2D feetScreen{};
        if (!math::WorldToScreen(entity.origin, snapshot.view, snapshot.viewport, feetScreen)) {
            continue;
        }

        if (settings.drawBox && entity.hasAimPoint) {
            if (BuildBox(entity.origin, entity.aimPoint, snapshot.view, snapshot.viewport,
                         settings.boxAspect, item.box)) {
                // An actor that projects below the legibility threshold is too
                // far to be worth drawing at all. Dropping only the box would
                // leave a bare label floating in the distance, which is noise,
                // so the whole entity goes.
                if (item.box.Height() < settings.minBoxHeightPixels) continue;
                item.hasBox = true;
            }
        }

        // Everything below is anchored to the box when there is one, and to the
        // feet when there is not, so an entity is never drawn with its parts in
        // two different places.
        const float anchorLeft = item.hasBox ? item.box.left : static_cast<float>(feetScreen.x);
        const float anchorTop = item.hasBox ? item.box.top : static_cast<float>(feetScreen.y);
        const float anchorBottom = item.hasBox ? item.box.bottom : static_cast<float>(feetScreen.y);

        if (settings.drawHealthBar && entity.hasHealth && entity.maxHealth > 0.0f) {
            item.healthFraction = std::clamp(entity.health / entity.maxHealth, 0.0f, 1.0f);
            item.hasHealthBar = item.hasBox;
        }

        if (settings.drawName || settings.drawDistance) {
            std::string label;
            if (settings.drawName && !entity.displayName.empty()) label = entity.displayName;
            if (settings.drawDistance) {
                char distance[32];
                std::snprintf(distance, sizeof(distance), "%.0fm", entity.distanceMetres);
                if (!label.empty()) label += "  ";
                label += distance;
            }
            if (!label.empty()) {
                item.label = std::move(label);
                item.labelAt = {static_cast<math::FReal>(anchorLeft),
                                static_cast<math::FReal>(anchorTop - 14.0f)};
            }
        }

        if (settings.snapline != SnaplineOrigin::None) {
            const float width = static_cast<float>(snapshot.viewport.width);
            const float height = static_cast<float>(snapshot.viewport.height);
            switch (settings.snapline) {
                case SnaplineOrigin::Bottom: item.snaplineFrom = {width * 0.5f, height}; break;
                case SnaplineOrigin::Top: item.snaplineFrom = {width * 0.5f, 0.0f}; break;
                case SnaplineOrigin::Centre: item.snaplineFrom = {width * 0.5f, height * 0.5f}; break;
                case SnaplineOrigin::None: break;
            }
            item.snaplineTo = {static_cast<math::FReal>(item.hasBox ? (item.box.left + item.box.right) * 0.5f
                                                                   : static_cast<float>(feetScreen.x)),
                               static_cast<math::FReal>(anchorBottom)};
            item.hasSnapline = true;
        }

        if (item.hasBox || item.hasSnapline || !item.label.empty()) items.push_back(std::move(item));
    }

    // Far first, near last: the nearest entity's label ends up on top.
    std::sort(items.begin(), items.end(),
              [](const EspItem& a, const EspItem& b) { return a.depth > b.depth; });
    return items;
}

}  // namespace ron::features
