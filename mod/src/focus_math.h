// Where the focus box lies on the eye, and the map from the eye's pixels to the focus view's. The focus view has the
// eye's camera, so in the target it is the eye's own picture scaled and moved: a viewport does it, no shader.
#pragma once
#include <algorithm>
#include <cmath>

namespace dr2 {

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
};

// The box's edges as tangents (left, right, up, down) for an eye with edges `eye`, a box of `width` x `height`
// (tangents) around `cx`, `cy`, moved so that it stays inside the eye (and cut where the eye is smaller).
inline void focus_box(const float (&eye)[4], float width, float height, float cx, float cy, float (&out)[4]) {
    const float w = std::min(width, eye[1] - eye[0]), h = std::min(height, eye[2] - eye[3]);
    const float l = std::clamp(cx - w / 2, eye[0], eye[1] - w), d = std::clamp(cy - h / 2, eye[3], eye[2] - h);
    out[0] = l;
    out[1] = l + w;
    out[2] = d + h;
    out[3] = d;
}

// The same box in the pixels of an eye drawn `width` x `height`.
inline RectF box_on_eye(const float (&eye)[4], const float (&box)[4], float width, float height) {
    const float kx = width / (eye[1] - eye[0]), ky = height / (eye[2] - eye[3]);
    return {(box[0] - eye[0]) * kx, (eye[2] - box[2]) * ky, (box[1] - box[0]) * kx, (box[2] - box[3]) * ky};
}

// Eye pixels to target pixels: `box` on the eye is drawn into `room`.
struct Zoom {
    float kx = 1, ky = 1, ox = 0, oy = 0;
    static Zoom make(const RectF& box, const RectF& room) {
        Zoom z;
        z.kx = room.w / box.w;
        z.ky = room.h / box.h;
        z.ox = room.x - box.x * z.kx;
        z.oy = room.y - box.y * z.ky;
        return z;
    }
    RectF map(const RectF& r) const { return {r.x * kx + ox, r.y * ky + oy, r.w * kx, r.h * ky}; }
};

}  // namespace dr2
