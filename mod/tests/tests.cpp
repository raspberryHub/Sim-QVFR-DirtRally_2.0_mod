// Runs without the game: the schedule, then the built DLL with a stand-in host table on a WARP device, its observers
// called as the core would for a small frame (MSAA scene, resolve, full-screen pass, copy).
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "../src/capture_schedule.h"
#include "../src/eye_size.h"
#include "../src/room.h"
#include "mod.hpp"

using Microsoft::WRL::ComPtr;
int failures = 0;
void test_quad_view();  // quad_tests.cpp
#define CHECK(x) \
    do { if (!(x)) { ++failures; std::printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static SqvfrD3D11Observers obs = {};
static bool quadMode = false;
static bool plain = false;  // View-Crop with the analysis at its default, off
static int installs = 0, uninstalls = 0, bypass = 0;
static std::string logText;
static wchar_t dir[MAX_PATH];

static void test_schedule() {
    dr2::CaptureSchedule s;
    s.everyMs = 1000;
    CHECK(!s.next(5000, 0));
    CHECK(s.next(5000, 10));
    CHECK(!s.next(5500, 2000));
    CHECK(s.next(6000, 2000));
    std::uint64_t t = 6000;
    int light = 1, stage = 1;
    for (int i = 0; i < 50; ++i)
        light += s.next(t += 1000, 10);
    CHECK(light == dr2::CaptureSchedule::kMaxLight);
    for (int i = 0; i < 50; ++i)
        stage += s.next(t += 1000, 2000);
    CHECK(stage == dr2::CaptureSchedule::kMax - dr2::CaptureSchedule::kMaxLight);
}

static void test_eye_size() {
    using dr2::Mode;
    CHECK(dr2::parse_mode("crop") == Mode::crop && dr2::parse_mode("") == Mode::quad);
    CHECK(dr2::parse_mode("quad") == Mode::quad && dr2::offer_scale(Mode::quad, 0.6) == 1.0);
    CHECK(dr2::parse_mode("periphery") == Mode::periphery && dr2::parse_mode("analysis") == Mode::analysis);
    const double s = dr2::offer_scale(Mode::crop, 0.23) * 0.23;
    CHECK(s > 0.9999 && s < 1.0001);
    CHECK(dr2::offer_scale(Mode::crop, 1.0) == 1.0);
    CHECK(dr2::offer_scale(Mode::crop, 0.0) == 1.0 && dr2::offer_scale(Mode::crop, 0.01) < 16);
    CHECK(dr2::offer_scale(Mode::periphery, 0.23) == 1.0);
}

static void* wideTexture = nullptr;  // the one the stand-in core calls widened
static SqvfrTextureWidenRule rule = {};

static void test_room_size() {
    // The recorded launch: 4412 x 2833 of a 4412 x 3542 eye, a focus view of 42.5% x 34% of it.
    dr2::RoomSize r = dr2::room_size(4412, 2833, 1.0, 0.8, 0.425, 0.34);
    CHECK(r.focusWidth == 1880 && r.focusHeight == 1208);
    CHECK(r.extraWidth == 1880 && r.extraHeight == 0);
    r = dr2::room_size(1000, 400, 1.0, 0.4, 0.5, 0.6);
    CHECK(r.focusHeight == 600 && r.extraHeight == 200);
    // Sides cropped to 80% and top and bottom to 50%, the periphery at 60%: a box of 25% x 20% of the whole 4000 x 3000 eye
    // at 150% has 1500 x 900 pixels, and lies over 600 x 360 of the drawn eye's (2.5 times: 150 / 60 each way).
    r = dr2::room_size(1920, 900, 0.6 * 0.8, 0.6 * 0.5, 1.5 * 0.25, 1.5 * 0.2);
    CHECK(r.focusWidth == 1504 && r.focusHeight == 904);
    CHECK(r.focusWidth / (1920 * 0.25 / 0.8) > 2.49 && r.focusWidth / (1920 * 0.25 / 0.8) < 2.52);
    CHECK(r.focusHeight / (900 * 0.2 / 0.5) > 2.49 && r.focusHeight / (900 * 0.2 / 0.5) < 2.52);
    r = dr2::room_size(16000, 1000, 1.0, 1.0, 1.0, 1.0);
    CHECK(16000 + r.extraWidth <= 16384);
    CHECK(dr2::room_size(0, 0, 1, 1, 1, 1).extraWidth == 0 && dr2::room_size(100, 100, 1, 1, 0, 0).extraWidth == 0);
}

// A 4x target of 96 x 40 the game asked as 64 x 40: the resolve brings the eye's part over, texel for texel.
static void test_room_resolve(const SqvfrHost* h) {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)));
    if (!d)
        return;
    ComPtr<ID3D11Texture2D> wide, eye, back;
    D3D11_TEXTURE2D_DESC t = {96, 40, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {4, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    CHECK(SUCCEEDED(d->CreateTexture2D(&t, nullptr, &wide)));
    t.Width = 64;
    t.SampleDesc.Count = 1;
    CHECK(SUCCEEDED(d->CreateTexture2D(&t, nullptr, &eye)));
    t.Usage = D3D11_USAGE_STAGING;
    t.BindFlags = 0;
    t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(d->CreateTexture2D(&t, nullptr, &back)));
    ComPtr<ID3D11RenderTargetView> v;
    CHECK(SUCCEEDED(d->CreateRenderTargetView(wide.Get(), nullptr, &v)));
    ComPtr<ID3D11DeviceContext1> c1;
    CHECK(SUCCEEDED(c.As(&c1)));
    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    const D3D11_RECT left = {0, 0, 32, 40}, right = {32, 0, 64, 40}, room = {64, 0, 96, 40};
    c1->ClearView(v.Get(), red, &left, 1);
    c1->ClearView(v.Get(), green, &right, 1);
    c1->ClearView(v.Get(), blue, &room, 1);
    dr2::Room r(h);
    CHECK(!r.resolve(c.Get(), eye.Get(), 0, wide.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM));  // not widened: the game's own
    wideTexture = wide.Get();
    CHECK(r.resolve(c.Get(), eye.Get(), 0, wide.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM) && r.resolves == 1);
    wideTexture = nullptr;
    c->CopyResource(back.Get(), eye.Get());
    D3D11_MAPPED_SUBRESOURCE m = {};
    CHECK(SUCCEEDED(c->Map(back.Get(), 0, D3D11_MAP_READ, 0, &m)));
    int wrong = 0;
    if (m.pData) {
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 64; ++x)
                wrong += reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(m.pData) + y * m.RowPitch)[x] !=
                         (x < 32 ? 0xFF0000FFu : 0xFF00FF00u);
        c->Unmap(back.Get(), 0);
    }
    CHECK(m.pData && wrong == 0);
}

static SqvfrHost make_host() {
    SqvfrHost h = {};
    h.size = sizeof h;
    h.abi = SQVFR_ABI_VERSION;
    h.gameId = "dr2";
    h.modId = "dirtrally2";
    h.log = [](int32_t, const char* m) { logText += m; logText += '\n'; };
    h.log_dir = []() -> const wchar_t* { return dir; };
    h.mod_setting = [](const SqvfrHost*, const char* key, char* out, uint32_t size) -> int32_t {
        if (!quadMode && std::strcmp(key, "mode") == 0) {  // unset: Quad-View, the default
            strcpy_s(out, size, "crop");
            return 4;
        }
        if (plain || (std::strcmp(key, "census") != 0 && std::strcmp(key, "census_every") != 0))
            return -1;
        strcpy_s(out, size, "1");
        return 1;
    };
    h.d3d11_hooks_install = [](void*, uint32_t, const SqvfrD3D11Observers* o) -> int32_t { obs = *o; ++installs; return 1; };
    h.d3d11_hooks_uninstall = []() { obs = {}; ++uninstalls; };
    h.d3d11_hooks_rescan = []() {};
    h.d3d11_hooks_bypass = [](int32_t on) { bypass += on ? 1 : -1; };
    h.multi_view_shaders_option = [](int32_t, int32_t) {};
    h.multi_view_shaders_install = [](const wchar_t*, int32_t, int32_t) -> int32_t { return 1; };
    h.multi_view_shaders_device = [](void*) {};
    h.multi_view_shaders_frame_end = []() {};
    h.multi_view_shaders_backend = []() -> int32_t { return SQVFR_MVS_BACKEND_NONE; };
    h.multi_view_shaders_count = [](int32_t) -> uint64_t { return 0; };
    h.nvapi_query = [](void*, SqvfrNvapiSupport*) {};
    h.gpu_load_latest = [](SqvfrGpuLoad*) -> int32_t { return 0; };
    h.texture_widen = [](const SqvfrTextureWidenRule* r) -> int32_t { rule = *r; return 1; };
    h.texture_widened = [](void* t, SqvfrTextureWidened* out) -> int32_t {
        if (!t || t != wideTexture)
            return 0;
        out->askedWidth = 64;
        out->askedHeight = out->height = 40;
        out->width = 96;
        out->format = DXGI_FORMAT_R8G8B8A8_UNORM;
        out->samples = 4;
        return 1;
    };
    return h;
}

struct Scene {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    ComPtr<ID3D11Texture2D> msaa, depth, eye, out;
    ComPtr<ID3D11RenderTargetView> msaaV, outV;
    ComPtr<ID3D11DepthStencilView> depthV;
    ComPtr<ID3D11ShaderResourceView> eyeV;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;

    bool make() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)))
            return false;
        D3D11_TEXTURE2D_DESC t = {256, 200, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {4, 0}, D3D11_USAGE_DEFAULT,
                                  D3D11_BIND_RENDER_TARGET, 0, 0};
        bool ok = SUCCEEDED(d->CreateTexture2D(&t, nullptr, &msaa));
        t.Format = DXGI_FORMAT_D32_FLOAT;
        t.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ok = ok && SUCCEEDED(d->CreateTexture2D(&t, nullptr, &depth));
        t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        t.SampleDesc.Count = 1;
        t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ok = ok && SUCCEEDED(d->CreateTexture2D(&t, nullptr, &eye)) && SUCCEEDED(d->CreateTexture2D(&t, nullptr, &out));
        ok = ok && SUCCEEDED(d->CreateRenderTargetView(msaa.Get(), nullptr, &msaaV)) &&
             SUCCEEDED(d->CreateRenderTargetView(out.Get(), nullptr, &outV)) &&
             SUCCEEDED(d->CreateDepthStencilView(depth.Get(), nullptr, &depthV)) &&
             SUCCEEDED(d->CreateShaderResourceView(eye.Get(), nullptr, &eyeV));
        const char src[] = "float4 v(uint i:SV_VertexID):SV_Position{return float4(i&1,i>>1,0,1);} float4 p():SV_Target{return 1;}";
        ComPtr<ID3DBlob> b;
        ok = ok && SUCCEEDED(D3DCompile(src, sizeof src - 1, nullptr, nullptr, nullptr, "v", "vs_5_0", 0, 0, &b, nullptr)) &&
             SUCCEEDED(d->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs));
        ok = ok && SUCCEEDED(D3DCompile(src, sizeof src - 1, nullptr, nullptr, nullptr, "p", "ps_5_0", 0, 0,
                                        b.ReleaseAndGetAddressOf(), nullptr)) &&
             SUCCEEDED(d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps));
        return ok;
    }
    void targets(ID3D11RenderTargetView* r, ID3D11DepthStencilView* z) {
        void* v[] = {r};
        obs.targets(c.Get(), 1, v, z);
        c->OMSetRenderTargets(1, &r, z);
    }
    void draw(UINT count) {
        c->Draw(count, 0);
        SqvfrDrawCall k = sqvfr::sized<SqvfrDrawCall>();
        k.count = count;
        k.instances = 1;
        k.entry = SQVFR_D3D11_DRAW;
        obs.draw_call_after(c.Get(), &k);
    }
    void frame() {
        const D3D11_VIEWPORT vp = {0, 0, 256, 200, 0, 1};
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->RSSetViewports(1, &vp);
        c->VSSetShader(vs.Get(), nullptr, 0);
        c->PSSetShader(ps.Get(), nullptr, 0);
        targets(msaaV.Get(), depthV.Get());
        obs.clear_depth(c.Get(), depthV.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        c->ClearDepthStencilView(depthV.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        for (int i = 0; i < 700; ++i)
            draw(9);
        obs.resolve(c.Get(), eye.Get(), 0, msaa.Get(), 0, 0);
        c->ResolveSubresource(eye.Get(), 0, msaa.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        targets(outV.Get(), nullptr);
        c->PSSetShaderResources(0, 1, eyeV.GetAddressOf());
        draw(3);
        ID3D11ShaderResourceView* none = nullptr;
        c->PSSetShaderResources(0, 1, &none);
        SqvfrCopyCall k = sqvfr::sized<SqvfrCopyCall>();
        k.entry = SQVFR_D3D11_COPY_RESOURCE;
        k.dst = eye.Get();
        k.src = out.Get();
        c->CopyResource(eye.Get(), out.Get());
        obs.copy_after(c.Get(), &k, 0);
    }
};

int main(int argc, char** argv) {
    test_schedule();
    test_eye_size();
    test_room_size();
    if (argc < 2)
        return 2;
    quadMode = argc > 2 && std::strcmp(argv[2], "quad") == 0;
    plain = argc > 2 && std::strcmp(argv[2], "plain") == 0;
    GetTempPathW(MAX_PATH, dir);
    wcscat_s(dir, quadMode ? L"dr2-tests-quad" : plain ? L"dr2-tests-plain" : L"dr2-tests");  // they run side by side
    CreateDirectoryW(dir, nullptr);
    const std::wstring pattern = std::wstring(dir) + L"\\dr2-census-*.txt";
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(pattern.c_str(), &f);
    for (BOOL more = h != INVALID_HANDLE_VALUE; more; more = FindNextFileW(h, &f))
        DeleteFileW((std::wstring(dir) + L"\\" + f.cFileName).c_str());
    if (h != INVALID_HANDLE_VALUE)
        FindClose(h);

    HMODULE dll = LoadLibraryA(argv[1]);
    CHECK(dll != nullptr);
    if (!dll)
        return 1;
    const auto entry = reinterpret_cast<SqvfrModEntry>(reinterpret_cast<void*>(GetProcAddress(dll, "sqvfr_mod_entry")));
    CHECK(entry != nullptr);
    SqvfrHost wrong = make_host();
    wrong.gameId = "lmu";
    CHECK(entry(&wrong) == nullptr);
    static SqvfrHost host = make_host();
    if (plain) {  // nothing hooked, nothing recorded
        const SqvfrMod* p = entry(&host);
        CHECK(p && p->observes_d3d11(p->self) == 0);
        if (!p)
            return 1;
        p->instance_created(p->self, L"", L"views4");
        Scene s;
        CHECK(s.make());
        p->d3d11_session(p->self, s.d.Get());
        p->frame_end(p->self);
        p->session_destroyed(p->self);
        CHECK(installs == 0 && uninstalls == 0);
        h = FindFirstFileW(pattern.c_str(), &f);
        CHECK(h == INVALID_HANDLE_VALUE);
        std::printf(failures ? "%d tests failed\n" : "all tests passed\n", failures);
        return failures ? 1 : 0;
    }
    test_room_resolve(&host);
    test_quad_view();
    const SqvfrMod* m = entry(&host);
    CHECK(m && std::strcmp(m->gameId, "dr2") == 0);
    CHECK(m->has_qvfr(m->self) == 1);
    CHECK(m->qvfr_composable(m->self) == 0 && m->qvfr_compose_d3d11(m->self) == 1);
    CHECK(m->qvfr_separate_views(m->self) == 1 && m->qvfr_focus_own_targets(m->self) == 1);
    CHECK(m->observes_d3d11(m->self) == 1);
    CHECK(m->shows_overlay(m->self) == 0);
    m->instance_created(m->self, L"", L"views4");
    SqvfrLayout layout = sqvfr::sized<SqvfrLayout>();
    layout.outer = 0.23;
    layout.focus = 0.425;
    layout.focusHeight = 0.34;
    layout.cropWidth = 1;
    layout.cropHeight = 0.8;
    SqvfrQvfrStart start = sqvfr::sized<SqvfrQvfrStart>();
    start.layout = &layout;
    CHECK(m->qvfr_start(m->self, &start) == 1);
    const double offered = m->qvfr_offer_scale(m->self, &layout) * layout.outer;
    CHECK(quadMode ? offered > 0.2299 && offered < 0.2301 : offered > 0.9999 && offered < 1.0001);
    m->views_offered(m->self, 4412, 2833);
    if (quadMode)
        CHECK(rule.width == 4412 && rule.height == 2833 && rule.extraWidth > 0 && rule.minSamples == 2 && obs.size == 0);
    else
        CHECK(rule.width == 0);  // View-Crop: the targets stay as the game asks
    SqvfrView views[2] = {sqvfr::sized<SqvfrView>(), sqvfr::sized<SqvfrView>()};
    views[0].fov[0] = -0.8f;
    m->qvfr_note_views(m->self, views, 2);
    m->qvfr_note_views(m->self, views, 2);

    Scene first, s;  // OpenComposite's own device, then the game's
    CHECK(first.make() && s.make());
    m->d3d11_session(m->self, first.d.Get());
    first.frame();
    m->frame_end(m->self);
    m->session_destroyed(m->self);
    m->d3d11_session(m->self, s.d.Get());
    CHECK(installs == 2 && uninstalls == 1);
    // The first session began a recording that its end dropped; the next one comes after the interval (1 s here).
    for (int i = 0; i < 20; ++i) {
        s.frame();
        m->frame_end(m->self);
        void* const eyes[2] = {s.eye.Get(), s.out.Get()};
        const int32_t rects[2][4] = {{0, 0, 256, 200}, {0, 0, 256, 200}};
        float uv[4][4] = {};
        CHECK(m->qvfr_views_atlas_rects(m->self, eyes, rects, uv) == nullptr);
    }
    if (quadMode) {
        // Every entry the core calls around a frame, with nothing widened: no four views, no hang.
        const float tan[2][2] = {};
        const int32_t valid[2] = {1, 1};
        m->qvfr_set_gaze(m->self, tan, valid, 1);
        m->qvfr_set_live(m->self, 0.3, 0.25, 1, 1);
        SqvfrViews4Frame record = sqvfr::sized<SqvfrViews4Frame>();
        CHECK(m->qvfr_take_frame(m->self, &record) == 0);
        CHECK(obs.resolve_replace && obs.resolve_replace(s.c.Get(), s.eye.Get(), 0, s.msaa.Get(), 0, 10) == 0);
    } else {
        CHECK(!obs.resolve_replace);
    }
    const size_t sizes = logText.find("eyes submitted: 256 x 200 (shown 256 x 200)");
    CHECK(sizes != std::string::npos && logText.find("eyes submitted", sizes + 1) == std::string::npos);
    const size_t fov = logText.find("view given to the game");
    CHECK(fov != std::string::npos && logText.find("view given to the game", fov + 1) == std::string::npos);
    Sleep(1100);
    for (int i = 0; i < 3; ++i) {
        s.frame();
        m->frame_end(m->self);
    }
    m->session_destroyed(m->self);
    CHECK(bypass == 0);
    CHECK(uninstalls == 2);

    h = FindFirstFileW(pattern.c_str(), &f);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        std::ifstream in(std::wstring(dir) + L"\\" + f.cFileName, std::ios::binary);
        const std::string t((std::istreambuf_iterator<char>(in)), {});
        FindClose(h);
        CHECK(t.find("(256x200 RGBA16F x4) ds=") != std::string::npos);
        CHECK(t.find("draws 700 ") != std::string::npos);
        CHECK(t.find("RESOLVE ") != std::string::npos);
        CHECK(t.find("t0=T") != std::string::npos);
        CHECK(t.find("COPY ") != std::string::npos);
        CHECK(t.find("draws 701 ") == std::string::npos);
        std::printf("---- recorded frame ----\n%.2200s\n", t.c_str());
    }
    std::printf("---- log ----\n%s", logText.c_str());
    std::printf("%s\n", failures ? "TESTS FAILED" : "all tests passed");
    return failures != 0;
}
