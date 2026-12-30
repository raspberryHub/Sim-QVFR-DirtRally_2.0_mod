#include "focus_tone.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>

namespace dr2 {
namespace {

constexpr UINT kBins = 48;

const char kTone[] = R"(
static const int N = 48;
static const float kLow = -6, kHigh = 12;  // the scene's range in stops
cbuffer K : register(b0) {
    float4 box;    // eye pixels
    int4 crop;     // the kept part in eye pixels
    int4 sizes;    // the focus view; the eye's place in `after`; the grid's cell
    int4 how;      // the grid's size; every how-many-th pixel is counted; the blur's direction, 1 down
    float4 blend;  // how much of the new curve is taken
};
static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float3 place(float3 scene) { return clamp((log2(max(scene, 0) + 1e-3) - kLow) / (kHigh - kLow), 0, 0.99999) * (N - 1); }

#ifdef COUNT
Texture2D<float4> before : register(t0);
Texture2D<float4> after : register(t1);
RWByteAddressBuffer sums : register(u0);  // a channel, a bin: the weight, the finished picture's log times it
// Pixels of even surroundings count most: at edges and in leaves the two pictures hold different mixtures.
[numthreads(8, 8, 1)] void Count(uint3 id : SV_DispatchThreadID) {
    int2 p = id.xy * how.z;
    if (any(p >= crop.zw))
        return;
    float m = 0, mm = 0;
    [unroll] for (int j = -1; j <= 1; ++j)
        [unroll] for (int i = -1; i <= 1; ++i) {
            float l = dot(log2(max(before.Load(int3(clamp(p + int2(i, j), 0, crop.zw - 1), 0)).rgb, 0) + 1e-3), kLuma);
            m += l; mm += l * l;
        }
    float w = 0.02 / (max(mm / 9 - m * m / 81, 0) + 0.02);
    float3 at = place(before.Load(int3(p, 0)).rgb);
    float3 done = log2(after.Load(int3(p + crop.xy + int2(sizes.z, 0), 0)).rgb + 1e-4) + 14;
    [unroll] for (int c = 0; c < 3; ++c) {
        int k = int(at[c]);
        float f = at[c] - k;
        uint a = uint(w * (1 - f) * 256 + 0.5), b = uint(w * f * 256 + 0.5);
        int o = 8 * (N * c + k);
        sums.InterlockedAdd(o, a);
        sums.InterlockedAdd(o + 4, uint(a * done[c] + 0.5));
        sums.InterlockedAdd(o + 8, b);
        sums.InterlockedAdd(o + 12, uint(b * done[c] + 0.5));
    }
}
#elif defined(SOLVE)
RWByteAddressBuffer sums : register(u0);
RWStructuredBuffer<float4> curve : register(u1);  // then, a bin, how sure each channel is: 1 measured, less since
groupshared float v[N];
[numthreads(1, 1, 1)] void Solve() {
    for (int c = 0; c < 3; ++c) {
        int first = -1, last = -1, k;
        for (k = 0; k < N; ++k) {
            uint2 s = sums.Load2(8 * (N * c + k));
            if (s.x < 128)
                continue;
            v[k] = float(s.y) / s.x - 14;
            for (int g = last + 1; g < k && last >= 0; ++g)  // the gap since the last one met
                v[g] = lerp(v[last], v[k], float(g - last) / (k - last));
            if (first < 0)
                first = k;
            last = k;
        }
        if (first < 0)
            continue;  // the last frame's stays
        // Past what the eye holds: on as it went there, at most as steep as the scene itself.
        const float stop = (kHigh - kLow) / (N - 1);
        int a = min(first + 2, last), b = max(last - 2, first);
        float down = a > first ? clamp((v[a] - v[first]) / (a - first), 0, stop) : stop;
        float up = b < last ? clamp((v[last] - v[b]) / (last - b), 0, stop) : stop;
        for (k = 0; k < N; ++k) {
            float x = k < first ? v[first] - down * (first - k) : k > last ? min(v[last] + up * (k - last), max(v[last], 0)) : v[k];
            // Slowly where it was measured, so that nothing pumps; at once where it was only guessed.
            float sure = blend.x < 1 ? curve[N + k][c] : 0;
            curve[k][c] = lerp(curve[k][c], x, max(blend.x, 1 - sure));
            curve[N + k][c] = sums.Load(8 * (N * c + k)) >= 128 ? 1 : sure * (1 - blend.x);
        }
    }
}
#else
StructuredBuffer<float4> curve : register(t2);
float3 finish(float3 scene) {
    float3 at = place(scene);
    int3 k = int3(at);
    float3 f = at - k;
    return float3(lerp(curve[k.x].r, curve[k.x + 1].r, f.x), lerp(curve[k.y].g, curve[k.y + 1].g, f.y),
                  lerp(curve[k.z].b, curve[k.z + 1].b, f.z));
}
#ifdef REST
Texture2D<float4> before : register(t0);
Texture2D<float4> after : register(t1);
RWTexture2D<float4> o : register(u0);
[numthreads(8, 8, 1)] void Rest(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= how.xy))
        return;
    float3 sum = 0;
    float n = 0;
    for (int j = 0; j < sizes.w; ++j)
        for (int i = 0; i < sizes.w; ++i) {
            int2 p = int2(id.xy) * sizes.w + int2(i, j);
            if (any(p >= crop.zw))
                continue;
            float3 want = after.Load(int3(p + crop.xy + int2(sizes.z, 0), 0)).rgb;
            float3 is = max(exp2(finish(before.Load(int3(p, 0)).rgb)) - 1e-4, 0);
            sum += clamp(log2(want + 1e-3) - log2(is + 1e-3), -3, 3);
            n += 1;
        }
    o[id.xy] = float4(sum / max(n, 1), 1);
}
#elif defined(BLUR)
Texture2D<float4> before : register(t0);
RWTexture2D<float4> o : register(u0);
[numthreads(8, 8, 1)] void Blur(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= how.xy))
        return;
    float4 sum = 0;
    [unroll] for (int i = -8; i <= 8; ++i) {
        int2 p = clamp(int2(id.xy) + (how.w ? int2(0, i) : int2(i, 0)), 0, how.xy - 1);
        sum += float4(before.Load(int3(p, 0)).rgb, 1) * exp(-i * i / 18.0);
    }
    o[id.xy] = sum / sum.a;
}
#else
float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
}
Texture2D<float4> focus : register(t0);
Texture2D<float4> rest : register(t1);
SamplerState smp : register(s0);
float4 Focus(float4 p : SV_Position) : SV_Target {
    float2 at = (box.xy + p.xy / sizes.xy * box.zw - crop.xy) / sizes.w, size;
    rest.GetDimensions(size.x, size.y);
    float3 more = rest.SampleLevel(smp, clamp(at, 0.5, how.xy - 0.5) / size, 0).rgb;
    float3 done = max(exp2(finish(focus.Load(int3(p.xy, 0)).rgb)) - 1e-4, 0);
    return float4(saturate(done * exp2(more)), 1);
}
#endif
#endif
)";

struct Constants {
    float box[4];
    int crop[4], sizes[4], how[4];
    float blend[4];
};

bool build(const char* part, const char* entry, const char* model, ID3DBlob** out, std::string& error) {
    Microsoft::WRL::ComPtr<ID3DBlob> messages;
    const D3D_SHADER_MACRO m[] = {{part, "1"}, {nullptr, nullptr}};
    if (SUCCEEDED(D3DCompile(kTone, sizeof kTone - 1, "dr2 tone", m, nullptr, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &messages)))
        return true;
    error = std::string(entry) + ": " + (messages ? static_cast<const char*>(messages->GetBufferPointer()) : "not compiled");
    return false;
}

}  // namespace

bool FocusTone::attach(ID3D11Device* device, unsigned eyeW, unsigned eyeH, std::string& error) {
    detach();
    Ptr<ID3DBlob> b;
    const struct { const char *part, *entry; Ptr<ID3D11ComputeShader>* to; } parts[] = {
        {"COUNT", "Count", &count_}, {"SOLVE", "Solve", &solve_}, {"REST", "Rest", &rest_}, {"BLUR", "Blur", &blur_}};
    for (const auto& p : parts) {
        b.Reset();
        if (!build(p.part, p.entry, "cs_5_0", &b, error))
            return false;
        if (FAILED(device->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, p.to->ReleaseAndGetAddressOf()))) {
            error = p.entry;
            return false;
        }
    }
    Ptr<ID3DBlob> v, f;
    if (!build("PICTURE", "VS", "vs_5_0", &v, error) || !build("PICTURE", "Focus", "ps_5_0", &f, error))
        return false;
    cell_ = std::max(2, static_cast<int>(eyeW / 330));
    const CD3D11_BUFFER_DESC k(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER),
        s(3 * kBins * 8 + 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS),
        c(2 * kBins * 16, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0,
          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    CD3D11_UNORDERED_ACCESS_VIEW_DESC raw(D3D11_UAV_DIMENSION_BUFFER, DXGI_FORMAT_R32_TYPELESS, 0, s.ByteWidth / 4);
    raw.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    CD3D11_SAMPLER_DESC smp(D3D11_DEFAULT);
    CD3D11_RASTERIZER_DESC raster(D3D11_DEFAULT);
    raster.CullMode = D3D11_CULL_NONE;
    bool ok = SUCCEEDED(device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs_)) &&
              SUCCEEDED(device->CreatePixelShader(f->GetBufferPointer(), f->GetBufferSize(), nullptr, &ps_)) &&
              SUCCEEDED(device->CreateBuffer(&k, nullptr, &constants_)) && SUCCEEDED(device->CreateBuffer(&s, nullptr, &sums_)) &&
              SUCCEEDED(device->CreateUnorderedAccessView(sums_.Get(), &raw, &sumsStore_)) &&
              SUCCEEDED(device->CreateSamplerState(&smp, &linear_)) && SUCCEEDED(device->CreateRasterizerState(&raster, &raster_));
    const D3D11_TEXTURE2D_DESC t = {eyeW / cell_ + 2, eyeH / cell_ + 2, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    for (int i = 0; i < 2 && ok; ++i)
        ok = SUCCEEDED(device->CreateBuffer(&c, nullptr, &curve_[i])) &&
             SUCCEEDED(device->CreateUnorderedAccessView(curve_[i].Get(), nullptr, &curveStore_[i])) &&
             SUCCEEDED(device->CreateShaderResourceView(curve_[i].Get(), nullptr, &curveView_[i])) &&
             SUCCEEDED(device->CreateTexture2D(&t, nullptr, &grid_[i].texture)) &&
             SUCCEEDED(device->CreateUnorderedAccessView(grid_[i].texture.Get(), nullptr, &grid_[i].store)) &&
             SUCCEEDED(device->CreateShaderResourceView(grid_[i].texture.Get(), nullptr, &grid_[i].view));
    if (!ok)
        error = "a texture or buffer of the focus view's tone couldn't be made";
    return ok;
}

void FocusTone::detach() {
    *this = FocusTone();
}

void FocusTone::compose(ID3D11DeviceContext* c, const In& in, int eye) {
    Constants k = {{in.box[0], in.box[1], in.box[2], in.box[3]},
                   {in.cropX, in.cropY, in.cropW, in.cropH},
                   {in.focusW, in.focusH, in.afterX, cell_},
                   {(in.cropW + cell_ - 1) / cell_, (in.cropH + cell_ - 1) / cell_, 1, 0},
                   {primed_[eye] ? 0.15f : 1.0f, 0, 0, 0}};
    // The sums are 32 bit: at most half a million pixels counted.
    k.how[2] = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(in.cropW) * in.cropH / 500000))));
    primed_[eye] = true;
    const auto groups = [](int n) { return static_cast<UINT>((n + 7) / 8); };
    ID3D11ShaderResourceView* const noIn[3] = {};
    ID3D11UnorderedAccessView* const noOut[2] = {};
    const auto run = [&](ID3D11ComputeShader* s, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, ID3D11ShaderResourceView* d,
                         ID3D11UnorderedAccessView* u, ID3D11UnorderedAccessView* w, int x, int y) {
        ID3D11ShaderResourceView* const from[3] = {a, b, d};
        ID3D11UnorderedAccessView* const to[2] = {u, w};
        c->CSSetShader(s, nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 2, to, nullptr);
        c->CSSetShaderResources(0, 3, from);
        c->Dispatch(groups(x), groups(y), 1);
        c->CSSetShaderResources(0, 3, noIn);
        c->CSSetUnorderedAccessViews(0, 2, noOut, nullptr);
    };
    c->OMSetRenderTargets(0, nullptr, nullptr);
    c->PSSetShaderResources(0, 3, noIn);
    c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
    c->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    const UINT zero[4] = {};
    c->ClearUnorderedAccessViewUint(sumsStore_.Get(), zero);
    run(count_.Get(), in.before, in.after, nullptr, sumsStore_.Get(), nullptr, (in.cropW + k.how[2] - 1) / k.how[2],
        (in.cropH + k.how[2] - 1) / k.how[2]);
    run(solve_.Get(), nullptr, nullptr, nullptr, sumsStore_.Get(), curveStore_[eye].Get(), 1, 1);
    run(rest_.Get(), in.before, in.after, curveView_[eye].Get(), grid_[0].store.Get(), nullptr, k.how[0], k.how[1]);
    run(blur_.Get(), grid_[0].view.Get(), nullptr, nullptr, grid_[1].store.Get(), nullptr, k.how[0], k.how[1]);
    k.how[3] = 1;
    c->UpdateSubresource(constants_.Get(), 0, nullptr, &k, 0, 0);
    run(blur_.Get(), grid_[1].view.Get(), nullptr, nullptr, grid_[0].store.Get(), nullptr, k.how[0], k.how[1]);

    const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(in.focusW), static_cast<float>(in.focusH), 0, 1};
    ID3D11ShaderResourceView* const from[3] = {in.focus, grid_[0].view.Get(), curveView_[eye].Get()};
    c->OMSetRenderTargets(1, &in.target, nullptr);
    c->RSSetViewports(1, &vp);
    c->RSSetState(raster_.Get());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    c->PSSetSamplers(0, 1, linear_.GetAddressOf());
    c->PSSetShaderResources(0, 3, from);
    c->Draw(3, 0);
    c->PSSetShaderResources(0, 3, noIn);
    c->OMSetRenderTargets(0, nullptr, nullptr);
}

}  // namespace dr2
