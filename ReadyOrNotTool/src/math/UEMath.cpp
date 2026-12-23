#include "UEMath.h"

namespace ron::math {

FRotationAxes RotationToAxes(const FRotator& rotation) {
    const double rp = static_cast<double>(rotation.pitch) * (kPi / 180.0);
    const double ry = static_cast<double>(rotation.yaw) * (kPi / 180.0);
    const double rr = static_cast<double>(rotation.roll) * (kPi / 180.0);

    const double sp = std::sin(rp), cp = std::cos(rp);
    const double sy = std::sin(ry), cy = std::cos(ry);
    const double sr = std::sin(rr), cr = std::cos(rr);

    FRotationAxes axes;
    axes.forward = {static_cast<FReal>(cp * cy), static_cast<FReal>(cp * sy), static_cast<FReal>(sp)};
    axes.right = {static_cast<FReal>(sr * sp * cy - cr * sy), static_cast<FReal>(sr * sp * sy + cr * cy),
                  static_cast<FReal>(-sr * cp)};
    axes.up = {static_cast<FReal>(-(cr * sp * cy + sr * sy)), static_cast<FReal>(cy * sr - cr * sp * sy),
               static_cast<FReal>(cr * cp)};
    return axes;
}

FVector RotationToForward(const FRotator& rotation) {
    const double rp = static_cast<double>(rotation.pitch) * (kPi / 180.0);
    const double ry = static_cast<double>(rotation.yaw) * (kPi / 180.0);
    const double cp = std::cos(rp);
    return {static_cast<FReal>(cp * std::cos(ry)), static_cast<FReal>(cp * std::sin(ry)),
            static_cast<FReal>(std::sin(rp))};
}

}  // namespace ron::math
