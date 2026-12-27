// The GPU's time per frame by timestamp queries, read back without waiting. All calls on the thread that draws.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

namespace dr2 {

class GpuClock {
public:
    void begin(ID3D11DeviceContext* c);  // the frame's first call; again in the same frame: nothing
    void end(ID3D11DeviceContext* c);
    void reset();
    // The mean since the last call and how many frames it covers (0: none).
    int take(double& meanMs, double& maxMs);

private:
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint, start, stop;
        bool pending = false;
    };
    void poll(ID3D11DeviceContext* c);
    static constexpr int kSlots = 8;
    Slot slots_[kSlots];
    int open_ = -1;
    double sum_ = 0, max_ = 0;
    int count_ = 0;
};

}  // namespace dr2
