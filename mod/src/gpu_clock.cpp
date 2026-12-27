#include "gpu_clock.h"

#include <algorithm>

namespace dr2 {

void GpuClock::begin(ID3D11DeviceContext* c) {
    if (open_ >= 0)
        return;
    poll(c);
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (s.pending)
            continue;
        if (!s.stop) {
            Microsoft::WRL::ComPtr<ID3D11Device> d;
            c->GetDevice(&d);
            D3D11_QUERY_DESC q = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            if (FAILED(d->CreateQuery(&q, s.disjoint.ReleaseAndGetAddressOf())))
                return;
            q.Query = D3D11_QUERY_TIMESTAMP;
            if (FAILED(d->CreateQuery(&q, s.start.ReleaseAndGetAddressOf())) ||
                FAILED(d->CreateQuery(&q, s.stop.ReleaseAndGetAddressOf())))
                return;
        }
        c->Begin(s.disjoint.Get());
        c->End(s.start.Get());
        open_ = i;
        return;
    }
}

void GpuClock::end(ID3D11DeviceContext* c) {
    if (open_ < 0)
        return;
    Slot& s = slots_[open_];
    c->End(s.stop.Get());
    c->End(s.disjoint.Get());
    s.pending = true;
    open_ = -1;
}

void GpuClock::poll(ID3D11DeviceContext* c) {
    for (Slot& s : slots_) {
        if (!s.pending)
            continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
        UINT64 a = 0, b = 0;
        const UINT f = D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (c->GetData(s.disjoint.Get(), &dj, sizeof dj, f) != S_OK || c->GetData(s.start.Get(), &a, sizeof a, f) != S_OK ||
            c->GetData(s.stop.Get(), &b, sizeof b, f) != S_OK)
            continue;
        s.pending = false;
        if (dj.Disjoint || !dj.Frequency || b < a)
            continue;
        const double ms = 1000.0 * static_cast<double>(b - a) / static_cast<double>(dj.Frequency);
        sum_ += ms;
        max_ = std::max(max_, ms);
        ++count_;
    }
}

int GpuClock::take(double& meanMs, double& maxMs) {
    const int n = count_;
    meanMs = n ? sum_ / n : 0;
    maxMs = max_;
    sum_ = max_ = 0;
    count_ = 0;
    return n;
}

void GpuClock::reset() {
    for (Slot& s : slots_)
        s = {};
    open_ = -1;
    sum_ = max_ = 0;
    count_ = 0;
}

}  // namespace dr2
