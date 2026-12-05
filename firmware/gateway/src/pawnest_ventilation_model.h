#pragma once
#include <cmath>

// Trained on synthetic PawNest ventilation labels.
inline bool modelNeedsVentilation(float temperatureC)
{
    if (!std::isfinite(temperatureC))
        return false;
    return static_cast<double>(temperatureC) <= 27.949999809265137
        ? false : true;
}
