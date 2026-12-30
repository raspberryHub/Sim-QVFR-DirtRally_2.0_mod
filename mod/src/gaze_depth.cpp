#include "gaze_depth.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>

namespace dr2 {
namespace {

constexpr int kSize = 8, kMiddle = 4, kStep = 2;  // the small texture; the core reads its middle and one step round it
constexpr double kNear = 0.05;                    // it holds kNear / distance: a reversed depth without a far plane
constexpr UINT kCameraSlot = 3;

// The game's projection is in the first four rows of its camera buffer: z' = z * rows[2].z + rows[3].z, w' = -z.
const char kLook[] = R"(
cbuffer Camera : register(b0) { float4 rows[8]; };
cbuffer Look : register(b1) { int4 at; int4 size; };  // the pixel, the spacing, 1 on the first layer; the eye's size
Texture2DMS<float> depth : register(t0);
RWTexture2D<float> nearest : register(u0);
RWByteAddressBuffer info : register(u1);
[numthreads(8, 8, 1)] void Main(uint3 id : SV_DispatchThreadID) {
    float a = -rows[2].z, b = rows[3].z;
    bool known = abs(rows[2].w + 1) < 1e-3 && rows[3].w == 0 && b < -1e-4 && b > -10 && abs(a - 1) < 0.1;
    if (!known) { a = 1.00002; b = -0.05; }
    int2 q = clamp(at.xy + (int2(id.xy) - 4) * at.z, 0, size.xy - 1);
    float z = depth.Load(q, 0);
    float one = z < 1 ? max((z - a) / b, 0) : 0;  // 1 / distance
    nearest[id.xy] = saturate(max(0.05 * one, at.w ? 0 : nearest[id.xy]));
    if (all(id.xy == 4)) {
        uint o = at.w ? 0 : 32;
        if (at.w)
            info.Store4(32, 0), info.Store4(48, 0);
        info.Store4(o, asuint(float4(a, b, one > 0 ? 1 / one : 0, known ? 1 : 0)));
        info.Store(o + 16, asuint(rows[0].x));
    }
}
)";

}  // namespace

bool GazeDepth::attach(const SqvfrHost* host, ID3D11Device* device, std::string& error) {
    detach();
    Ptr<ID3DBlob> code, messages;
    if (FAILED(D3DCompile(kLook, sizeof kLook - 1, "dr2 look", nullptr, nullptr, "Main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                          &code, &messages))) {
        error = messages ? static_cast<const char*>(messages->GetBufferPointer()) : "the gaze depth shader";
        return false;
    }
    const D3D11_TEXTURE2D_DESC t = {kSize, kSize, 1, 1, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const CD3D11_UNORDERED_ACCESS_VIEW_DESC u(D3D11_UAV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_FLOAT);
    const CD3D11_BUFFER_DESC k(32, D3D11_BIND_CONSTANT_BUFFER),
        i(64, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS),
        r(64, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
    CD3D11_UNORDERED_ACCESS_VIEW_DESC raw(D3D11_UAV_DIMENSION_BUFFER, DXGI_FORMAT_R32_TYPELESS, 0, 16);
    raw.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader_)) ||
        FAILED(device->CreateTexture2D(&t, nullptr, &near_)) || FAILED(device->CreateUnorderedAccessView(near_.Get(), &u, &store_)) ||
        FAILED(device->CreateBuffer(&k, nullptr, &constants_)) || FAILED(device->CreateBuffer(&i, nullptr, &info_)) ||
        FAILED(device->CreateBuffer(&r, nullptr, &infoRead_)) ||
        FAILED(device->CreateUnorderedAccessView(info_.Get(), &raw, &infoStore_))) {
        error = "the gaze depth's textures couldn't be made";
        detach();
        return false;
    }
    device_ = device;
    if (!fixation_.start(host, device, "dr2 fixation")) {
        error = "the core has no depth reader";
        detach();
        return false;
    }
    return true;
}

void GazeDepth::detach() {
    fixation_.stop();
    metres_ = 0;
    any_ = pending_ = false;
    cameraSize_ = 0;
    camera_.Reset();
    shader_.Reset();
    constants_.Reset();
    info_.Reset();
    infoRead_.Reset();
    infoStore_.Reset();
    store_.Reset();
    near_.Reset();
    device_.Reset();
}

void GazeDepth::camera(ID3D11DeviceContext* c) {
    if (!device_)
        return;
    Ptr<ID3D11Buffer> game;
    c->VSGetConstantBuffers(kCameraSlot, 1, &game);
    D3D11_BUFFER_DESC d = {};
    if (game)
        game->GetDesc(&d);
    if (d.ByteWidth < 128 || d.ByteWidth > 65536) {
        camera_.Reset();  // read() then assumes the usual projection
        cameraSize_ = 0;
        return;
    }
    if (d.ByteWidth != cameraSize_) {
        const CD3D11_BUFFER_DESC own(d.ByteWidth, D3D11_BIND_CONSTANT_BUFFER);
        camera_.Reset();
        cameraSize_ = SUCCEEDED(device_->CreateBuffer(&own, nullptr, &camera_)) ? d.ByteWidth : 0;
    }
    if (camera_)
        c->CopyResource(camera_.Get(), game.Get());
}

void GazeDepth::read(ID3D11DeviceContext* own, ID3D11ShaderResourceView* depth, int x, int y, int w, int h, bool first) {
    if (!device_ || !depth)
        return;
    const std::int32_t k[8] = {std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1), std::max(1, w / (150 * kStep)), first ? 1 : 0, w, h, 0, 0};
    own->UpdateSubresource(constants_.Get(), 0, nullptr, k, 0, 0);
    ID3D11Buffer* const b[2] = {camera_.Get(), constants_.Get()};
    ID3D11UnorderedAccessView* const u[2] = {store_.Get(), infoStore_.Get()};
    own->CSSetShader(shader_.Get(), nullptr, 0);
    own->CSSetConstantBuffers(0, 2, b);
    own->CSSetShaderResources(0, 1, &depth);
    own->CSSetUnorderedAccessViews(0, 2, u, nullptr);
    own->Dispatch(1, 1, 1);
    any_ = true;
}

void GazeDepth::finish(ID3D11DeviceContext* c, float tanX, float tanY) {
    if (!device_)
        return;
    if (any_) {
        const std::int32_t rect[4] = {0, 0, kSize, kSize};
        if (!fixation_.request(near_.Get(), rect, kMiddle, kMiddle, kStep, tanX, tanY, 0, kNear))
            ++refused;
        // For the log alone, whenever the last look has come back.
        D3D11_MAPPED_SUBRESOURCE m;
        if (pending_ && SUCCEEDED(c->Map(infoRead_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            std::memcpy(&world, m.pData, sizeof world);
            std::memcpy(&car, static_cast<const char*>(m.pData) + sizeof world, sizeof car);
            c->Unmap(infoRead_.Get(), 0);
            pending_ = false;
            ++looks;
            onCar += car.metres > 0 && (!(world.metres > 0) || car.metres < world.metres);
        }
        if (!pending_) {
            c->CopyResource(infoRead_.Get(), info_.Get());
            pending_ = true;
        }
    }
    any_ = false;
    fixation_.frame_end();
    metres_ = fixation_.metres();
}

}  // namespace dr2
