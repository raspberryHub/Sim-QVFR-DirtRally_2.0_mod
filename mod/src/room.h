// Room for a focus view beside the eye in the game's own multisampled targets: their extra size, and the game's
// resolves out of them, which D3D11 drops once the two textures' sizes differ.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>

#include "mod.hpp"

namespace dr2 {

struct RoomSize {
    std::uint32_t extraWidth = 0, extraHeight = 0;
    std::uint32_t focusWidth = 0, focusHeight = 0;  // the focus view at the launch's settings, cut to what fits
};

// `width` x `height`: the eye the core offered, which is `eyeWidth` x `eyeHeight` of the headset's native eye; `focus` x
// `focusHeight` the focus view's share of it. The focus view goes to the right of the eye, at its top.
inline RoomSize room_size(std::uint32_t width, std::uint32_t height, double eyeWidth, double eyeHeight, double focus,
                          double focusHeight) {
    RoomSize r;
    if (!width || !height || width >= 16384 || height > 16384 || !(eyeWidth > 0) || !(eyeHeight > 0) || !(focus > 0) ||
        !(focusHeight > 0))
        return r;
    const auto up8 = [](double v) { return (static_cast<std::uint32_t>(std::min(v, 16384.0) + 7.999)) & ~7u; };
    r.focusWidth = std::min(up8(width / eyeWidth * focus), (16384u - width) & ~7u);
    r.focusHeight = std::min(up8(height / eyeHeight * focusHeight), 16384u);
    r.extraWidth = r.focusWidth;
    r.extraHeight = r.focusHeight > height ? r.focusHeight - height : 0;
    return r;
}

class Room {
public:
    explicit Room(const SqvfrHost* host) : host_(host) {}

    // A resolve of a widened texture into one of the asked size: the whole of it into a texture of ours (which then
    // holds the focus view too), the eye's part from there. False: not such a resolve, the game's own call is right.
    bool resolve(ID3D11DeviceContext* c, void* dstP, std::uint32_t dstSub, void* srcP, std::uint32_t srcSub,
                 std::uint32_t format) {
        SqvfrTextureWidened from, to;
        if (srcSub || !sqvfr::texture_widened(host_, srcP, from) || sqvfr::texture_widened(host_, dstP, to))
            return false;
        auto* src = static_cast<ID3D11Resource*>(srcP);
        auto* dst = static_cast<ID3D11Resource*>(dstP);
        if (!ready(c, from, static_cast<DXGI_FORMAT>(format))) {
            ++failed;
            return false;
        }
        const D3D11_BOX eye = {0, 0, 0, from.askedWidth, from.askedHeight, 1};
        host_->d3d11_hooks_bypass(1);
        c->ResolveSubresource(resolved_.Get(), 0, src, 0, static_cast<DXGI_FORMAT>(format));
        c->CopySubresourceRegion(dst, dstSub, 0, 0, 0, resolved_.Get(), 0, &eye);
        host_->d3d11_hooks_bypass(0);
        ++resolves;
        return true;
    }
    void reset() { resolved_.Reset(); }

    std::uint64_t resolves = 0, failed = 0;

private:
    bool ready(ID3D11DeviceContext* c, const SqvfrTextureWidened& w, DXGI_FORMAT format) {
        if (resolved_) {
            D3D11_TEXTURE2D_DESC d;
            resolved_->GetDesc(&d);
            if (d.Width == w.width && d.Height == w.height && d.Format == format)
                return true;
            resolved_.Reset();
        }
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        c->GetDevice(&device);
        const D3D11_TEXTURE2D_DESC d = {w.width, w.height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT,
                                        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &resolved_));
    }

    const SqvfrHost* host_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> resolved_;
};

}  // namespace dr2
