// A small game of its own on a WARP device: two eyes in one widened 4x scene target, read by a pass that tone-maps into
// an sRGB image, copied to the submitted ones and cleared. The focus views must come out as the game would have drawn
// that part of the eye at the focus view's resolution.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/compute_names.h"
#include "../src/mask_readers.h"
#include "../src/quad_view.h"
#include "mod_multi_view.hpp"

using Microsoft::WRL::ComPtr;
extern int failures;
#define CHECK(x) \
    do { if (!(x)) { ++failures; std::printf("FAILED quad line %d: %s\n", __LINE__, #x); } } while (0)

namespace {

constexpr UINT W = 200, H = 120, FW = 104, FH = 64;
void* widened[2] = {};

const char kScene[] = R"(
cbuffer C : register(b0) { float4 eye; };
struct V { float4 p : SV_Position; float2 uv : UV; };
V vs(uint id : SV_VertexID) {
    V o; float2 uv = float2((id << 1) & 2, id & 2);
    o.p = float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1); o.uv = uv; return o;
}
float3 pattern(float2 uv) {
    float a = 0.5 + 0.35 * sin(uv.x * 9 + eye.x) * cos(uv.y * 7) + 0.1 * sin(uv.x * 260);
    return float3(a, a * 0.6 + 0.2 * uv.y, 0.15 + 0.5 * uv.x) * 1.5;
}
float4 scene(V i) : SV_Target { return float4(pattern(i.uv), 1); }
// Two things at different distances, their border slanted; the shadow lies on the far one, and fades across the near one.
bool near_one(float2 uv) { return uv.x + 0.3 * uv.y < 0.72; }
float shadow(float2 uv) { return near_one(uv) ? 1 - 0.2 * uv.y : 0.25; }
float4 before(V i, out float z : SV_Depth) : SV_Target { z = near_one(i.uv) ? 0.98 : 0.995; return 0; }
float4 makeMask(V i) : SV_Target { return shadow(i.uv); }
// Leaves: the distance jumps from one fine cell to the next, the light runs smoothly over all of it.
float4 beforeLeaves(V i, out float z : SV_Depth) : SV_Target {
    float2 k = floor(i.uv * float2(900, 560));
    z = 0.98 + 0.019 * frac(sin(dot(k, float2(12.9898, 78.233))) * 43758.5453); return 0;
}
float4 makeLeavesMask(V i) : SV_Target { return 0.55 + 0.45 * sin(i.uv.x * 60) * cos(i.uv.y * 40); }
Texture2D<float4> TShadowMask : register(t0);
float4 shaded(V i) : SV_Target { return float4(pattern(i.uv) * TShadowMask.Load(int3(i.p.xy, 0)).r, 1); }
Texture2DMS<float4> ms : register(t0);
float4 resolve(V i) : SV_Target { return (ms.Load(int2(i.p.xy), 0) + ms.Load(int2(i.p.xy), 1) + ms.Load(int2(i.p.xy), 2) + ms.Load(int2(i.p.xy), 3)) / 4; }
Texture2D<float4> hdr : register(t0);
float3 tone(float3 c) { return c / (1 + c); }
float4 final(V i) : SV_Target { return float4(tone(hdr.Load(int3(i.p.xy, 0)).rgb), 1); }
)";

struct Game {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    ComPtr<ID3D11Texture2D> mask;
    ComPtr<ID3D11RenderTargetView> maskV;
    ComPtr<ID3D11ShaderResourceView> maskS;
    ComPtr<ID3D11PixelShader> beforePs, maskPs, shadedPs;
    ComPtr<ID3D11DepthStencilState> writeZ, noZ;
    bool shadows = false;
    ComPtr<ID3D11PixelShader> leavesPs, leavesMaskPs;
    bool leaves = false;
    ComPtr<ID3D11Texture2D> scene, depth, hdr, last[2], out[2];
    ComPtr<ID3D11RenderTargetView> sceneV, hdrV, lastV[2];
    ComPtr<ID3D11DepthStencilView> depthV;
    ComPtr<ID3D11ShaderResourceView> sceneS, hdrS;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> scenePs, resolvePs, finalPs;
    ComPtr<ID3D11Buffer> cb;
    dr2::QuadView* quad = nullptr;

    ComPtr<ID3DBlob> build(const char* e, const char* m) {
        ComPtr<ID3DBlob> b, x;
        if (FAILED(D3DCompile(kScene, sizeof kScene - 1, nullptr, nullptr, nullptr, e, m, 0, 0, &b, &x)))
            std::printf("%s\n", x ? static_cast<const char*>(x->GetBufferPointer()) : e);
        return b;
    }
    bool texture(UINT w, UINT samples, DXGI_FORMAT f, UINT bind, ComPtr<ID3D11Texture2D>& t) {
        const D3D11_TEXTURE2D_DESC td = {w, H, 1, 1, f, {samples, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
        return SUCCEEDED(d->CreateTexture2D(&td, nullptr, &t));
    }
    bool make() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)))
            return false;
        const UINT rs = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        bool ok = texture(W + FW, 4, DXGI_FORMAT_R11G11B10_FLOAT, rs, scene) &&
                  texture(W + FW, 4, DXGI_FORMAT_R24G8_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, depth) &&
                  texture(W, 1, DXGI_FORMAT_R8_UNORM, rs, mask) &&
                  texture(W, 1, DXGI_FORMAT_R11G11B10_FLOAT, rs, hdr);
        for (int i = 0; i < 2; ++i)
            ok = ok && texture(W, 1, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, rs, last[i]) &&
                 texture(W, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, rs, out[i]) &&
                 SUCCEEDED(d->CreateRenderTargetView(last[i].Get(), nullptr, &lastV[i]));
        const ComPtr<ID3DBlob> v = build("vs", "vs_5_0"), s = build("scene", "ps_5_0"), r = build("resolve", "ps_5_0"),
                               f = build("final", "ps_5_0");
        const ComPtr<ID3DBlob> bz = build("before", "ps_5_0"), bm = build("makeMask", "ps_5_0"), bs = build("shaded", "ps_5_0"),
                               bl = build("beforeLeaves", "ps_5_0"), bk = build("makeLeavesMask", "ps_5_0");
        if (!ok || !v || !s || !r || !f || !bz || !bm || !bs || !bl || !bk)
            return false;
        CD3D11_DEPTH_STENCIL_DESC zd(D3D11_DEFAULT);
        zd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        ok = SUCCEEDED(d->CreateDepthStencilState(&zd, &writeZ));
        zd.DepthEnable = FALSE;
        ok = ok && SUCCEEDED(d->CreateDepthStencilState(&zd, &noZ)) &&
             SUCCEEDED(d->CreateRenderTargetView(mask.Get(), nullptr, &maskV)) &&
             SUCCEEDED(d->CreateShaderResourceView(mask.Get(), nullptr, &maskS)) &&
             SUCCEEDED(d->CreatePixelShader(bz->GetBufferPointer(), bz->GetBufferSize(), nullptr, &beforePs)) &&
             SUCCEEDED(d->CreatePixelShader(bl->GetBufferPointer(), bl->GetBufferSize(), nullptr, &leavesPs)) &&
             SUCCEEDED(d->CreatePixelShader(bk->GetBufferPointer(), bk->GetBufferSize(), nullptr, &leavesMaskPs)) &&
             SUCCEEDED(d->CreatePixelShader(bm->GetBufferPointer(), bm->GetBufferSize(), nullptr, &maskPs)) &&
             SUCCEEDED(d->CreatePixelShader(bs->GetBufferPointer(), bs->GetBufferSize(), nullptr, &shadedPs));
        if (!ok)
            return false;
        // Named as one of the game's that reads the shadow mask at t0 and nothing else.
        for (const dr2::MaskReader& m : dr2::kMaskReaders)
            if (m.shadow == 0 && m.occlusion < 0) {
                shadedPs->SetPrivateData(sqvfr::kShaderChecksum, sizeof m.checksum, m.checksum);
                break;
            }
        const CD3D11_DEPTH_STENCIL_VIEW_DESC dv(D3D11_DSV_DIMENSION_TEXTURE2DMS, DXGI_FORMAT_D24_UNORM_S8_UINT);
        const CD3D11_BUFFER_DESC b(16, D3D11_BIND_CONSTANT_BUFFER);
        widened[0] = scene.Get();
        widened[1] = depth.Get();
        return SUCCEEDED(d->CreateRenderTargetView(scene.Get(), nullptr, &sceneV)) &&
               SUCCEEDED(d->CreateRenderTargetView(hdr.Get(), nullptr, &hdrV)) &&
               SUCCEEDED(d->CreateDepthStencilView(depth.Get(), &dv, &depthV)) &&
               SUCCEEDED(d->CreateShaderResourceView(scene.Get(), nullptr, &sceneS)) &&
               SUCCEEDED(d->CreateShaderResourceView(hdr.Get(), nullptr, &hdrS)) &&
               SUCCEEDED(d->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs)) &&
               SUCCEEDED(d->CreatePixelShader(s->GetBufferPointer(), s->GetBufferSize(), nullptr, &scenePs)) &&
               SUCCEEDED(d->CreatePixelShader(r->GetBufferPointer(), r->GetBufferSize(), nullptr, &resolvePs)) &&
               SUCCEEDED(d->CreatePixelShader(f->GetBufferPointer(), f->GetBufferSize(), nullptr, &finalPs)) &&
               SUCCEEDED(d->CreateBuffer(&b, nullptr, &cb));
    }
    void pass(ID3D11RenderTargetView* r, ID3D11DepthStencilView* z, ID3D11ShaderResourceView* in, ID3D11PixelShader* ps) {
        ID3D11ShaderResourceView* none = nullptr;
        c->PSSetShaderResources(0, 1, &none);
        void* v[] = {r};
        c->OMSetRenderTargets(1, &r, z);
        quad->targets(1, v, z);
        c->PSSetShaderResources(0, 1, &in);
        c->PSSetShader(ps, nullptr, 0);
        c->Draw(3, 0);
        SqvfrDrawCall k = sqvfr::sized<SqvfrDrawCall>();
        k.count = 3;
        k.instances = 1;
        k.entry = SQVFR_D3D11_DRAW;
        quad->draw(c.Get(), k);
    }
    // One frame; `swapped`: the right eye first.
    void frame(bool swapped) {
        const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1};
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetViewports(1, &vp);
        c->VSSetShader(vs.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
        const float black[4] = {};
        for (int i = 0; i < 2; ++i) {
            const int view = swapped ? 1 - i : i;
            const float eye[4] = {static_cast<float>(view), 0, 0, 0};
            c->UpdateSubresource(cb.Get(), 0, nullptr, eye, 0, 0);
            c->ClearRenderTargetView(sceneV.Get(), black);
            c->ClearDepthStencilView(depthV.Get(), D3D11_CLEAR_DEPTH, 1, 0);
            if (shadows) {
                c->OMSetDepthStencilState(writeZ.Get(), 0);
                pass(sceneV.Get(), depthV.Get(), nullptr, leaves ? leavesPs.Get() : beforePs.Get());
                c->OMSetDepthStencilState(noZ.Get(), 0);
                pass(maskV.Get(), nullptr, nullptr, leaves ? leavesMaskPs.Get() : maskPs.Get());
                pass(sceneV.Get(), depthV.Get(), maskS.Get(), shadedPs.Get());
                ComPtr<ID3D11ShaderResourceView> in;
                c->PSGetShaderResources(0, 1, &in);
                CHECK(in == maskS);
                c->OMSetDepthStencilState(nullptr, 0);
            } else {
                pass(sceneV.Get(), depthV.Get(), nullptr, scenePs.Get());
            }
            pass(hdrV.Get(), nullptr, sceneS.Get(), resolvePs.Get());
            pass(lastV[i].Get(), nullptr, hdrS.Get(), finalPs.Get());
            // The game's own state must be as it left it.
            UINT n = 1;
            D3D11_VIEWPORT now = {};
            c->RSGetViewports(&n, &now);
            ComPtr<ID3D11PixelShader> ps;
            c->PSGetShader(&ps, nullptr, nullptr);
            CHECK(std::memcmp(&now, &vp, sizeof vp) == 0 && ps == finalPs);
        }
        for (int i = 0; i < 2; ++i) {
            const int view = swapped ? 1 - i : i;
            c->CopyResource(out[view].Get(), last[i].Get());
            quad->copied(c.Get(), out[view].Get(), last[i].Get());
            c->ClearRenderTargetView(lastV[i].Get(), black);
        }
        quad->frame_end();
    }
    std::vector<std::uint32_t> read(ID3D11Texture2D* t, UINT& w, UINT& h) {
        D3D11_TEXTURE2D_DESC td;
        t->GetDesc(&td);
        w = td.Width;
        h = td.Height;
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> s;
        std::vector<std::uint32_t> px(w * h);
        if (FAILED(d->CreateTexture2D(&td, nullptr, &s)))
            return px;
        c->CopyResource(s.Get(), t);
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(c->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m))) {
            for (UINT y = 0; y < h; ++y)
                std::memcpy(&px[y * w], static_cast<const char*>(m.pData) + y * m.RowPitch, w * 4);
            c->Unmap(s.Get(), 0);
        }
        return px;
    }
};

double srgb(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

// The game's finished picture at (u, v) of the eye, 0..255 per channel.
bool shadowed = false, leafy = false;
void expected(double u, double v, int view, double (&out)[3]) {
    const double lit = leafy ? 0.55 + 0.45 * std::sin(u * 60) * std::cos(v * 40) : !shadowed ? 1 : u + 0.3 * v < 0.72 ? 1 - 0.2 * v : 0.25;
    const double a = 0.5 + 0.35 * std::sin(u * 9 + view) * std::cos(v * 7) + 0.1 * std::sin(u * 260);
    const double c[3] = {a * 1.5, (a * 0.6 + 0.2 * v) * 1.5, (0.15 + 0.5 * u) * 1.5};
    for (int i = 0; i < 3; ++i)
        out[i] = 255 * srgb(c[i] * lit / (1 + c[i] * lit));
}

void check_views(Game& g, const float (&uv)[4][4], ID3D11Texture2D* atlas, const SqvfrViews4Frame& f) {
    UINT w = 0, h = 0;
    const std::vector<std::uint32_t> px = g.read(atlas, w, h);
    for (int e = 0; e < 2; ++e)
        for (int focus = 0; focus < 2; ++focus) {
            const float(&r)[4] = uv[e + 2 * focus];
            const int x0 = static_cast<int>(r[0] * w + 0.5f), y0 = static_cast<int>(r[1] * h + 0.5f);
            const int rw = static_cast<int>(r[2] * w + 0.5f), rh = static_cast<int>(r[3] * h + 0.5f);
            CHECK(rw == static_cast<int>(focus ? FW : W) && rh == static_cast<int>(focus ? FH : H));
            const float(&o)[4] = f.outerTan[e];
            const float(&t)[4] = focus ? f.focusTan[e] : f.outerTan[e];
            double sum = 0, worst = 0;
            for (int y = 0; y < rh; ++y)
                for (int x = 0; x < rw; ++x) {
                    const double tx = t[0] + (x + 0.5) / rw * (t[1] - t[0]), ty = t[2] + (y + 0.5) / rh * (t[3] - t[2]);
                    double want[3];
                    expected((tx - o[0]) / (o[1] - o[0]), (o[2] - ty) / (o[2] - o[3]), e, want);
                    const std::uint32_t p = px[(y0 + y) * w + x0 + x];
                    for (int k = 0; k < 3; ++k) {
                        const double off = std::fabs(((p >> (8 * k)) & 255) - want[k]);
                        sum += off;
                        worst = std::max(worst, off);
                    }
                }
            sum /= 3.0 * rw * rh;
            std::printf("quad: view %d off by %.2f of 255 on average, %.0f at worst\n", e + 2 * focus, sum, worst);
            CHECK(sum < 1.5 && worst < 12);
        }
}

// The share of the focus view's pixels that are clearly off (more than `limit` of 255 in a channel).
double clearly_off(Game& g, const float (&uv)[4][4], ID3D11Texture2D* atlas, const SqvfrViews4Frame& f, int limit = 24) {
    UINT w = 0, h = 0;
    const std::vector<std::uint32_t> px = g.read(atlas, w, h);
    int bad = 0, all = 0;
    for (int e = 0; e < 2; ++e) {
        const float(&r)[4] = uv[e + 2];
        const float(&o)[4] = f.outerTan[e];
        const float(&t)[4] = f.focusTan[e];
        const int x0 = static_cast<int>(r[0] * w + 0.5f), y0 = static_cast<int>(r[1] * h + 0.5f);
        for (UINT y = 0; y < FH; ++y)
            for (UINT x = 0; x < FW; ++x, ++all) {
                const double tx = t[0] + (x + 0.5) / FW * (t[1] - t[0]), ty = t[2] + (y + 0.5) / FH * (t[3] - t[2]);
                double want[3];
                expected((tx - o[0]) / (o[1] - o[0]), (o[2] - ty) / (o[2] - o[3]), e, want);
                const std::uint32_t p = px[(y0 + y) * w + x0 + x];
                bool off = false;
                for (int k = 0; k < 3; ++k)
                    off = off || std::fabs(((p >> (8 * k)) & 255) - want[k]) > limit;
                bad += off;
            }
    }
    return static_cast<double>(bad) / all;
}

}  // namespace

// A device made after the hook names its compute shaders and writes each once.
void test_compute_names() {
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    std::wstring folder = std::wstring(dir) + L"dr2-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::string how = dr2::ComputeNames::install(folder);
    std::printf("compute names: %s\n", how.c_str());
    CHECK(how == "on");
    ComPtr<ID3D11Device> d;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, nullptr)));
    ComPtr<ID3DBlob> b;
    const char code[] = "RWTexture2D<float> o : register(u0); [numthreads(8,8,1)] void m(uint3 i : SV_DispatchThreadID) { o[i.xy] = 1; }";
    CHECK(SUCCEEDED(D3DCompile(code, sizeof code - 1, nullptr, nullptr, nullptr, "m", "cs_5_0", 0, 0, &b, nullptr)));
    ComPtr<ID3D11ComputeShader> s;
    CHECK(d && b && SUCCEEDED(d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s)));
    std::uint64_t name = 0;
    UINT size = sizeof name;
    CHECK(s && SUCCEEDED(s->GetPrivateData(dr2::kComputeName, &size, &name)) && name);
    CHECK(dr2::ComputeNames::written == 1);
    wchar_t file[40];
    swprintf_s(file, L"\\cs-%016llx.dxbc", static_cast<unsigned long long>(name));
    CHECK(DeleteFileW((folder + file).c_str()));
    CHECK(RemoveDirectoryW(folder.c_str()));
}

void test_quad_view() {
    test_compute_names();
    const float eye[4] = {-1.4f, 1.0f, 0.5f, -0.5f};
    float box[4];
    dr2::focus_box(eye, 0.6f, 0.4f, 0.95f, 0, box);  // too far right: moved in
    CHECK(std::fabs(box[1] - 1.0f) < 1e-5f && std::fabs(box[0] - 0.4f) < 1e-5f);
    const dr2::RectF on = dr2::box_on_eye(eye, box, 240, 100);
    CHECK(std::fabs(on.x - 180) < 1e-3f && std::fabs(on.w - 60) < 1e-3f && std::fabs(on.y - 30) < 1e-3f);
    const dr2::RectF whole = dr2::Zoom::make(on, {240, 0, 120, 80}).map(on);
    CHECK(std::fabs(whole.x - 240) < 1e-3f && std::fabs(whole.w - 120) < 1e-3f && std::fabs(whole.h - 80) < 1e-3f);

    static SqvfrHost h = {};
    h.size = sizeof h;
    h.d3d11_hooks_bypass = [](int32_t) {};
    h.texture_widened = [](void* t, SqvfrTextureWidened* out) -> int32_t {
        if (!t || (t != widened[0] && t != widened[1]))
            return 0;
        out->askedWidth = W;
        out->width = W + FW;
        out->askedHeight = out->height = H;
        out->format = t == widened[0] ? DXGI_FORMAT_R11G11B10_FLOAT : DXGI_FORMAT_D24_UNORM_S8_UINT;
        out->samples = 4;
        return 1;
    };
    Game g;
    CHECK(g.make());
    if (!g.finalPs || !g.cb)
        return;
    for (const bool swapped : {false, true}) {
        dr2::QuadView q(&h);
        g.quad = &q;
        q.sizes(W, H, FW, FH);
        q.box(0.25, 0.3125);
        const float right[4] = {-1.0f, 1.4f, 0.5f, -0.5f};
        q.eye_edges(0, eye);
        q.eye_edges(1, right);
        q.gaze(0, 0.21f, 0.07f);
        q.gaze(1, -0.13f, -0.09f);
        q.session(g.d.Get());
        void* const eyes[2] = {g.out[0].Get(), g.out[1].Get()};
        float uv[4][4] = {};
        g.frame(swapped);
        CHECK(q.error.empty());
        SqvfrViews4Frame f = sqvfr::sized<SqvfrViews4Frame>();
        CHECK(q.record(f));
        // The box is exactly the share asked, so the focus view has the density it was sized for.
        const float kept = f.outerTan[0][2] - f.outerTan[0][3], tall = f.focusTan[0][2] - f.focusTan[0][3];
        CHECK(std::fabs(tall / kept - 0.3125f) < 1e-4f);
        double sx = 0, sy = 0;
        q.sharpness(sx, sy);
        CHECK(std::fabs(sx - FW / (0.25 * W)) < 1e-3 && std::fabs(sy - FH / (0.3125 * H)) < 1e-3);
        ID3D11Texture2D* atlas = q.atlas(g.c.Get(), eyes, uv);
        CHECK((atlas != nullptr) == !swapped);  // the other order is learned from the first frame
        if (!atlas) {
            g.frame(swapped);
            CHECK(q.record(f));
            atlas = q.atlas(g.c.Get(), eyes, uv);
        }
        CHECK(atlas != nullptr && f.size == sizeof f && f.turn[0][3] == 1);
        if (atlas)
            check_views(g, uv, atlas, f);
        else
            std::printf("quad: %s %s\n", q.last_miss().c_str(), q.error.c_str());
        // A frame without a scene has no four views.
        void* none[1] = {nullptr};
        q.targets(0, none, nullptr);
        q.frame_end();
        CHECK(!q.record(f) && q.atlas(g.c.Get(), eyes, uv) == nullptr);
    }

    // The shadow's edge lies on the border of two things: sharp in the focus view too, on the right thing.
    dr2::QuadView q(&h);
    g.quad = &q;
    g.shadows = shadowed = true;
    q.sizes(W, H, FW, FH);
    q.box(0.25, 0.3125);
    q.eye_edges(0, eye);
    q.eye_edges(1, eye);
    q.gaze(0, 0.1f, 0);
    q.gaze(1, 0.05f, 0.05f);
    q.session(g.d.Get());
    void* const eyes[2] = {g.out[0].Get(), g.out[1].Get()};
    float uv[4][4] = {};
    g.frame(false);
    SqvfrViews4Frame f = sqvfr::sized<SqvfrViews4Frame>();
    CHECK(q.record(f));
    ID3D11Texture2D* const atlas = q.atlas(g.c.Get(), eyes, uv);
    CHECK(atlas && q.take_stats().masked == 2);
    if (atlas) {
        const double off = clearly_off(g, uv, atlas, f);
        std::printf("quad: with a shadow edge %.2f%% of the focus pixels clearly off\n", 100 * off);
        CHECK(off < 0.01);
    }
    g.leaves = leafy = true;
    void* none[1] = {nullptr};
    q.targets(0, none, nullptr);
    q.frame_end();
    g.frame(false);
    CHECK(q.record(f));
    ID3D11Texture2D* const second = q.atlas(g.c.Get(), eyes, uv);
    CHECK(second != nullptr);
    if (second) {
        for (int limit : {4, 6, 12})
            std::printf("quad: with leaves %.2f%% clearly off by more than %d\n", 100 * clearly_off(g, uv, second, f, limit), limit);
        const double off = clearly_off(g, uv, second, f, 8);
        std::printf("quad: with leaves %.2f%% of the focus pixels clearly off\n", 100 * off);
        CHECK(off < 0.02);
    }
    leafy = shadowed = false;
}
