// The eye image the core offers the game while the focus views aren't drawn yet.
#pragma once
#include <string>

namespace dr2 {

enum class Mode {
    quad,       // the periphery at its resolution, a sharp focus view in it
    crop,       // the cropped view at the headset's own sharpness
    periphery,  // the cropped view at the periphery's resolution, without a focus view (a test)
    analysis    // QVFR off: the game as without the mod
};

inline Mode parse_mode(const std::string& s) {
    return s == "quad" ? Mode::quad : s == "analysis" ? Mode::analysis : s == "periphery" ? Mode::periphery : Mode::crop;
}

// SqvfrMod::qvfr_offer_scale: the core offers outer x crop x this of the native eye, so 1 / outer leaves the crop alone.
// The core takes answers inside (0, 16).
inline double offer_scale(Mode mode, double outer) {
    if (mode != Mode::crop || !(outer > 0))
        return 1.0;
    const double s = 1.0 / outer;
    return s < 15.9 ? s : 15.9;
}

}  // namespace dr2
