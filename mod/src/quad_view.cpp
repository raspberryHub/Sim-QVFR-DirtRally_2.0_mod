#include "quad_view.h"

#include <d3dcompiler.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>

#include "mask_readers.h"
#include "mod_multi_view.hpp"

namespace dr2 {
namespace {

constexpr int kMargin = 4;  // eye pixels kept around the box, for the filters below

const char kShaders[] = R"(
cbuffer K : register(b0) {
    float4 box;    // the focus box in eye pixels: x, y, width, height
    float4 sizes;  // the focus view's size; the eye's size in the atlas
    float4 place;  // the source offset (Resolve); the room's corner (Mask)
};
float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
}

// The part of the focus view outside its shape, at the nearest depth.
Buffer<float2> points : register(t0);
float4 Cover(uint id : SV_VertexID) : SV_Position { return float4(points[id], 0, 1); }

// The samples averaged so that one very bright one doesn't undo the edge smoothing.
Texture2DMS<float4> scene : register(t0);
float4 Resolve(float4 p : SV_Position) : SV_Target {
    uint w, h, n;
    scene.GetDimensions(w, h, n);
    int2 at = clamp(int2(p.xy) + int2(place.xy), 0, int2(w, h) - 1);
    float3 sum = 0;
    float weight = 0;
    for (uint s = 0; s < n; ++s) {
        float3 c = max(scene.Load(at, s).rgb, 0);
        float k = 1 / (1 + max(c.r, max(c.g, c.b)));
        sum += c * k;
        weight += k;
    }
    return float4(sum / weight, 1);
}

// The game's mask of the eye, brought to the focus view's pixels: the eye's four nearest, those at the focus pixel's own
// distance foremost, so that a shadow stays on the thing it falls on. Where none of them is at that distance (leaves,
// the road far off), all four as they are: picking one there would show the eye's coarse pixels as squares.
Texture2D<float4> eyeMask : register(t0);
Texture2DMS<float> depth : register(t1);
float4 Mask(float4 p : SV_Position) : SV_Target {
    float2 at = box.xy + (p.xy - place.xy) / sizes.xy * box.zw - 0.5;
    int2 base = int2(floor(at));
    float2 f = at - base;
    float here = 1 - depth.Load(int2(p.xy), 0);  // goes as 1 / distance
    float4 sum = 0;
    float weight = 0;
    uint w, h, samples;
    depth.GetDimensions(w, h, samples);
    [unroll] for (int j = 0; j < 2; ++j)
        [unroll] for (int i = 0; i < 2; ++i) {
            int2 q = clamp(base + int2(i, j), 0, int2(sizes.zw) - 1);
            float off = 1e6;  // the nearest of the eye pixel's samples: it may hold several things
            [loop] for (uint s = 0; s < samples; ++s)
                off = min(off, abs(1 - depth.Load(q, s) - here));
            off = min(off / max(here, 1e-7) / 0.02, 1e4);
            float k = abs(1 - i - f.x) * abs(1 - j - f.y) * (1 / (1 + off * off * off * off) + 0.03) + 1e-6;
            sum += eyeMask.Load(int3(q, 0)) * k;
            weight += k;
        }
    return sum / weight;
}
)";

// The game's inverse projection (rows 4 to 7 of its camera buffer, clip x and y in the first two), taking the clip
// position on the wide mask instead of the eye's: x eye = move.x * x wide + move.z, y the same with .y and .w.
const char kCamera[] = R"(
cbuffer Camera : register(b0) { float4 rows[8]; };
cbuffer Move : register(b1) { float4 move; };
RWByteAddressBuffer o : register(u0);
[numthreads(1, 1, 1)] void Main() {
    for (uint i = 0; i < 4; ++i)
        o.Store4(16 * i, asuint(rows[i]));
    o.Store4(64, asuint(rows[4] * move.x));
    o.Store4(80, asuint(rows[5] * move.y));
    o.Store4(96, asuint(rows[6]));
    o.Store4(112, asuint(rows[7] + rows[4] * move.z + rows[5] * move.w));
}
)";

double now_ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return 1000.0 * static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

bool compile(const char* entry, const char* model, ID3DBlob** out, std::string& error) {
    Microsoft::WRL::ComPtr<ID3DBlob> messages;
    if (SUCCEEDED(D3DCompile(kShaders, sizeof kShaders - 1, "dr2", nullptr, nullptr, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3,
                             0, out, &messages)))
        return true;
    error = std::string(entry) + ": " + (messages ? static_cast<const char*>(messages->GetBufferPointer()) : "not compiled");
    return false;
}

struct Bypass {
    const SqvfrHost* h;
    explicit Bypass(const SqvfrHost* host) : h(host) { h->d3d11_hooks_bypass(1); }
    ~Bypass() { h->d3d11_hooks_bypass(0); }
    Bypass(const Bypass&) = delete;
    Bypass& operator=(const Bypass&) = delete;
};

}  // namespace

void QuadView::sizes(std::uint32_t eyeW, std::uint32_t eyeH, std::uint32_t focusW, std::uint32_t focusH) {
    eyeW_ = eyeW;
    eyeH_ = eyeH;
    focusW_ = focusW;
    focusH_ = focusH;
    roomRect_ = {static_cast<float>(eyeW), 0, static_cast<float>(focusW), static_cast<float>(focusH)};
}

void QuadView::box(double shareX, double shareY) {
    shareX_ = shareX;
    shareY_ = shareY > 0 ? shareY : shareX;
}

void QuadView::eye_edges(int view, const float (&t)[4]) {
    if (t[1] > t[0] && t[2] > t[3])
        std::memcpy(edges_[view], t, sizeof edges_[view]);
}

void QuadView::gaze(int view, float x, float y) {
    gaze_[view][0] = x;
    gaze_[view][1] = y;
}

void QuadView::shape(bool on, const SqvfrFocusArea& area, int margin) {
    if (on == areaOn_ && margin == areaMargin_ && std::memcmp(&area, &area_, sizeof area) == 0)
        return;
    areaOn_ = on;
    area_ = area;
    areaMargin_ = margin;
    cover_[0] = cover_[1] = Cover();
}

void QuadView::shape_visible(const float (&visible)[4]) {
    if (std::memcmp(visible, visible_, sizeof visible_) == 0)
        return;
    std::memcpy(visible_, visible, sizeof visible_);
    cover_[0] = cover_[1] = Cover();
}

// The core takes the focus view's pixels for square, the compositor rounds the corners in tangents: asked for a view of
// the box's true proportions, no finer than ours either way, so that the margin is never narrower than asked.
void QuadView::make_cover(int view, float aspect) {
    Cover& v = cover_[view];
    if (v.aspect > 0 && std::fabs(aspect / v.aspect - 1) < 0.002f)
        return;
    v = Cover();
    v.aspect = aspect;
    if (!areaOn_)
        return;
    SqvfrFocusArea area = area_;
    std::memcpy(area.visible, visible_, sizeof visible_);
    const float w = std::min(static_cast<float>(focusW_), static_cast<float>(focusH_) * aspect);
    std::vector<float> points;
    const UINT n = sqvfr::focus_mask_mesh(host_, area, areaMargin_, static_cast<UINT>(std::max(w, 1.0f)),
                                          static_cast<UINT>(std::max(w / aspect, 1.0f)), points, &v.saved);
    if (!n)
        return;
    const CD3D11_BUFFER_DESC d(n * 8, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
    const D3D11_SUBRESOURCE_DATA data = {points.data(), 0, 0};
    Ptr<ID3D11Buffer> b;
    if (FAILED(device_->CreateBuffer(&d, &data, &b)))
        return;
    const CD3D11_SHADER_RESOURCE_VIEW_DESC s(b.Get(), DXGI_FORMAT_R32G32_FLOAT, 0, n);
    if (SUCCEEDED(device_->CreateShaderResourceView(b.Get(), &s, &v.points)))
        v.count = n;
}

// Before the first draw after a depth clear: the world and the car's inside each get their own.
void QuadView::cover(ID3D11DeviceContext* c) {
    const Ptr<ID3D11DepthStencilView> depth = cleared_;
    cleared_.Reset();
    clearedOf_.Reset();
    const Cover& v = cover_[eyes_[eye_].view];
    if (!v.count)
        return;
    const D3D11_VIEWPORT vp = {roomRect_.x, roomRect_.y, roomRect_.w, roomRect_.h, 0, 1};
    own_->OMSetRenderTargets(0, nullptr, depth.Get());
    own_->OMSetDepthStencilState(nearest_.Get(), 0);
    own_->RSSetViewports(1, &vp);
    own_->RSSetState(plain_.Get());
    own_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    own_->VSSetShader(coverVs_.Get(), nullptr, 0);
    own_->VSSetShaderResources(0, 1, v.points.GetAddressOf());
    own_->Draw(v.count, 0);
    run(c);
    ++stats_.covers;
}

bool QuadView::make(Target& t, std::uint32_t w, std::uint32_t h, DXGI_FORMAT texture, DXGI_FORMAT view, UINT bind) {
    const D3D11_TEXTURE2D_DESC d = {w, h, 1, 1, texture, {1, 0}, D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | bind, 0, 0};
    const CD3D11_RENDER_TARGET_VIEW_DESC r(D3D11_RTV_DIMENSION_TEXTURE2D, view);
    const CD3D11_SHADER_RESOURCE_VIEW_DESC s(D3D11_SRV_DIMENSION_TEXTURE2D, view, 0, 1);
    return SUCCEEDED(device_->CreateTexture2D(&d, nullptr, &t.texture)) &&
           SUCCEEDED(device_->CreateRenderTargetView(t.texture.Get(), &r, &t.target)) &&
           SUCCEEDED(device_->CreateShaderResourceView(t.texture.Get(), &s, &t.view));
}

void QuadView::session(ID3D11Device* device) {
    detach();
    waiting_ = device;
}

bool QuadView::attach(ID3D11Device* device) {
    detach();
    error.clear();
    if (!eyeW_ || !focusW_ || !focusH_) {
        error = "no room beside the eye";
        return false;
    }
    const Bypass own(host_);
    device_ = device;
    Ptr<ID3DBlob> vs, resolve, mask, coverVs;
    if (!compile("VS", "vs_5_0", &vs, error) || !compile("Resolve", "ps_5_0", &resolve, error) ||
        !compile("Cover", "vs_5_0", &coverVs, error) ||
        !compile("Mask", "ps_5_0", &mask, error))
        return false;
    const CD3D11_BUFFER_DESC remap(sizeof(sqvfr::MultiViewPixelRemap), D3D11_BIND_CONSTANT_BUFFER);
    const CD3D11_BUFFER_DESC constants(48, D3D11_BIND_CONSTANT_BUFFER);
    Ptr<ID3DBlob> camera, errors;
    if (FAILED(D3DCompile(kCamera, sizeof kCamera - 1, nullptr, nullptr, nullptr, "Main", "cs_5_0", 0, 0, &camera, &errors))) {
        error = errors ? static_cast<const char*>(errors->GetBufferPointer()) : "the camera shader";
        return false;
    }
    const CD3D11_BUFFER_DESC cameraOut(128, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, 0,
                                       D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    const CD3D11_BUFFER_DESC block(128, D3D11_BIND_CONSTANT_BUFFER), move(16, D3D11_BIND_CONSTANT_BUFFER);
    CD3D11_UNORDERED_ACCESS_VIEW_DESC store(D3D11_UAV_DIMENSION_BUFFER, DXGI_FORMAT_R32_TYPELESS, 0, 32);
    store.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    CD3D11_SAMPLER_DESC smp(D3D11_DEFAULT);
    CD3D11_RASTERIZER_DESC raster(D3D11_DEFAULT);
    raster.CullMode = D3D11_CULL_NONE;
    CD3D11_DEPTH_STENCIL_DESC nearest(D3D11_DEFAULT);
    nearest.DepthFunc = D3D11_COMPARISON_ALWAYS;
    bool ok = SUCCEEDED(device->CreateDeferredContext(0, &own_)) &&
              SUCCEEDED(device->CreateVertexShader(coverVs->GetBufferPointer(), coverVs->GetBufferSize(), nullptr, &coverVs_)) &&
              SUCCEEDED(device->CreateDepthStencilState(&nearest, &nearest_)) &&
              SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_)) &&
              SUCCEEDED(device->CreatePixelShader(resolve->GetBufferPointer(), resolve->GetBufferSize(), nullptr, &resolvePs_)) &&
              SUCCEEDED(device->CreatePixelShader(mask->GetBufferPointer(), mask->GetBufferSize(), nullptr, &maskPs_)) &&
              SUCCEEDED(device->CreateBuffer(&remap, nullptr, &pixelRemap_)) &&
              SUCCEEDED(device->CreateBuffer(&constants, nullptr, &constants_)) &&
              SUCCEEDED(device->CreateSamplerState(&smp, &linear_)) && SUCCEEDED(device->CreateRasterizerState(&raster, &plain_)) &&
              SUCCEEDED(device->CreateComputeShader(camera->GetBufferPointer(), camera->GetBufferSize(), nullptr, &cameraCs_)) &&
              SUCCEEDED(device->CreateBuffer(&cameraOut, nullptr, &cameraOut_)) &&
              SUCCEEDED(device->CreateBuffer(&block, nullptr, &camera_)) &&
              SUCCEEDED(device->CreateBuffer(&block, nullptr, &screen_)) &&
              SUCCEEDED(device->CreateBuffer(&move, nullptr, &move_)) &&
              SUCCEEDED(device->CreateUnorderedAccessView(cameraOut_.Get(), &store, &cameraStore_));
    // The eye's kept part is as large as the whole eye at most (a large box, set live).
    for (int i = 0; i < 2 && ok; ++i)
        ok = make(focusHdr_[i], focusW_, focusH_, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT) &&
             make(eyeHdr_[i], eyeW_, eyeH_, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ok = ok && make(focusFinal_, focusW_, focusH_, DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) &&
         make(atlas_, 2 * std::max(eyeW_, focusW_), eyeH_ + focusH_, DXGI_FORMAT_R8G8B8A8_TYPELESS,
              DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    if (ok && !tone_.attach(device, eyeW_, eyeH_, error)) {
        const std::string why = error;
        detach();
        error = why;
        return false;
    }
    if (!ok) {
        error = "a texture or shader couldn't be made";
        detach();
        return false;
    }
    lookError.clear();
    look_.attach(host_, device, lookError);  // without it the boxes stay parallel, nothing more
    return on_ = true;
}

void QuadView::detach() {
    waiting_.Reset();
    ended_ = false;
    on_ = false;
    own_.Reset();
    vs_.Reset();
    coverVs_.Reset();
    nearest_.Reset();
    cover_[0] = cover_[1] = Cover();
    cleared_.Reset();
    clearedOf_.Reset();
    resolvePs_.Reset();
    tone_.detach();
    maskPs_.Reset();
    for (Mask& m : masks_)
        m = Mask();
    look_.detach();
    burst.reset();
    sceneDepth_.Reset();
    depth_.Reset();
    depthOf_.Reset();
    depthView_.Reset();
    linear_.Reset();
    plain_.Reset();
    pixelRemap_.Reset();
    constants_.Reset();
    cameraCs_.Reset();
    cameraOut_.Reset();
    camera_.Reset();
    screen_.Reset();
    move_.Reset();
    cameraStore_.Reset();
    for (Target* t : {&focusHdr_[0], &focusHdr_[1], &eyeHdr_[0], &eyeHdr_[1], &focusFinal_, &atlas_})
        *t = Target();
    rasters_.clear();
    pixelShaders_.clear();
    bound_.Reset();
    device_.Reset();
    room_ = false;
    eye_ = 0;
    eyes_[0] = eyes_[1] = Eye();
}

void QuadView::targets(std::uint32_t n, void* const* rtvs, void* dsv) {
    if (!on_ && !waiting_)
        return;
    if (ended_) {
        ended_ = false;
        eye_ = 0;
        eyes_[0] = eyes_[1] = Eye();
    }
    newPass_ = true;
    remapBound_ = false;
    bound_.Reset();
    auto* first = n && rtvs ? static_cast<ID3D11View*>(rtvs[0]) : nullptr;
    auto* depth = static_cast<ID3D11View*>(dsv);
    if (first)
        first->GetResource(&bound_);
    Ptr<ID3D11Resource> z;
    if (depth)
        depth->GetResource(&z);
    SqvfrTextureWidened w;
    // Every bound target has to have the room (D3D11 wants them one size anyway).
    room_ = (bound_ || z) && (!bound_ || sqvfr::texture_widened(host_, bound_.Get(), w)) &&
            (!z || sqvfr::texture_widened(host_, z.Get(), w));
    if (room_)
        depth_ = z;
    else
        depth_.Reset();
    if (room_ && !on_) {
        const Ptr<ID3D11Device> device = waiting_;
        const Ptr<ID3D11Resource> bound = bound_, deep = depth_;
        if (attach(device.Get())) {
            room_ = newPass_ = true;
            bound_ = bound;
            depth_ = deep;
        }
    }
}

void QuadView::begin_eye(ID3D11DeviceContext* c) {
    Eye& e = eyes_[eye_];
    e = Eye();
    e.started = true;
    e.view = order_[eye_];
    for (Mask& m : masks_)
        m.from = nullptr;
    const float(&edges)[4] = edges_[e.view];
    float(&box)[4] = record_.focusTan[e.view];
    std::memcpy(record_.outerTan[e.view], edges, sizeof edges);
    focus_box(edges, static_cast<float>((edges[1] - edges[0]) * shareX_),
              static_cast<float>((edges[2] - edges[3]) * shareY_), gaze_[e.view][0], gaze_[e.view][1], box);
    make_cover(e.view, (box[1] - box[0]) / (box[2] - box[3]));
    e.box = box_on_eye(edges, box, static_cast<float>(eyeW_), static_cast<float>(eyeH_));
    if (e.view == 0) {
        layer_ = 0;
        looked_ = false;
        cameraDue_ = true;
        for (int i = 0; i < 2; ++i) {
            const float centre = i ? (box[2] + box[3]) / 2 : (box[0] + box[1]) / 2;
            aimed_[i] = aimValid_ ? std::clamp(aim_[i], std::min(edges[2 * i], edges[2 * i + 1]), std::max(edges[2 * i], edges[2 * i + 1])) : centre;
        }
    }
    e.cropX = std::max(0, static_cast<int>(e.box.x) - kMargin);
    e.cropY = std::max(0, static_cast<int>(e.box.y) - kMargin);
    zoom_ = Zoom::make(e.box, roomRect_);
    sqvfr::MultiViewPixelRemap r;
    const float room[4] = {roomRect_.x, roomRect_.y, roomRect_.w, roomRect_.h};
    const float on[4] = {e.box.x, e.box.y, e.box.w, e.box.h};
    sqvfr::multi_view_pixel_remap(r, 0, room, on);
    c->UpdateSubresource(pixelRemap_.Get(), 0, nullptr, &r, 0, 0);
}

ID3D11RasterizerState* QuadView::scissored(ID3D11RasterizerState* state, bool& had) {
    Raster& r = rasters_[state];
    if (!r.on) {
        CD3D11_RASTERIZER_DESC d(D3D11_DEFAULT);
        if (state)
            state->GetDesc(&d);
        r.key = state;
        r.scissor = d.ScissorEnable != 0;
        d.ScissorEnable = TRUE;
        device_->CreateRasterizerState(&d, &r.on);
    }
    had = r.scissor;
    return r.on.Get();
}

const QuadView::PixelShader& QuadView::pixel_shader(ID3D11PixelShader* shader) {
    auto [it, fresh] = pixelShaders_.try_emplace(shader);
    PixelShader& p = it->second;
    if (!fresh)
        return p;
    p.game = shader;
    ++shadersMet;
    UINT size = sizeof(void*);
    ID3D11PixelShader* twin = nullptr;
    if (SUCCEEDED(shader->GetPrivateData(sqvfr::kMultiViewPixelPositionTwin, &size, &twin)) && twin)
        p.moved.Attach(twin);
    std::uint32_t sum[4] = {};
    size = sizeof sum;
    if (FAILED(shader->GetPrivateData(sqvfr::kShaderChecksum, &size, sum)) || size != sizeof sum)
        return p;
    ++shadersNamed;
    const auto* const end = std::end(kMaskReaders);
    const auto* const at = std::lower_bound(std::begin(kMaskReaders), end, sum, [](const MaskReader& r, const std::uint32_t* s) {
        return std::lexicographical_compare(r.checksum, r.checksum + 4, s, s + 4);
    });
    if (at != end && std::equal(sum, sum + 4, at->checksum)) {
        ++shadersListed;
        p.listed = true;
        p.slot[0] = at->shadow;
        p.slot[1] = at->occlusion;
        for (int i = 0; i < 3; ++i)
            p.slot[2 + i] = at->detail[i];
    }
    return p;
}

bool QuadView::wide_mask(Mask& m, DXGI_FORMAT format, bool store) {
    if (m.format == format)
        return true;
    m = Mask();
    if (!make(m.wide, eyeW_ + focusW_, std::max(eyeH_, focusH_), format, format, store ? D3D11_BIND_UNORDERED_ACCESS : 0) ||
        (store && FAILED(device_->CreateUnorderedAccessView(m.wide.texture.Get(), nullptr, &m.store)))) {
        m = Mask();
        maskMiss = "no wide mask texture";
        return false;
    }
    m.format = format;
    return true;
}

// The game's shadow mask pass, known by what it reads and writes: from the multisampled depth and the cascades to one
// R8 value a pixel. It works from the pixel's place, the depth there and the inverse projection alone, so the same
// shader over the room, with the inverse projection moved to match, gives the focus view's shadows at its own resolution.
void QuadView::dispatched(ID3D11DeviceContext* c) {
    if (!on_ || !fineMasks || !ownShadows || eye_ > 1 || !eyes_[eye_].started || eyes_[eye_].captured)
        return;
    Ptr<ID3D11ShaderResourceView> in[3];
    c->CSGetShaderResources(0, 1, &in[0]);
    if (!in[0])
        return;
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    in[0]->GetDesc(&v);
    if (v.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2DMS || v.Format != DXGI_FORMAT_R24_UNORM_X8_TYPELESS)
        return;
    Ptr<ID3D11UnorderedAccessView> out;
    c->CSGetUnorderedAccessViews(0, 1, &out);
    c->CSGetShaderResources(1, 1, &in[1]);
    c->CSGetShaderResources(2, 1, &in[2]);
    if (!out || !in[1])
        return;
    D3D11_UNORDERED_ACCESS_VIEW_DESC u;
    out->GetDesc(&u);
    in[1]->GetDesc(&v);
    if (u.Format != DXGI_FORMAT_R8_UNORM || u.ViewDimension != D3D11_UAV_DIMENSION_TEXTURE2D ||
        v.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2DARRAY || v.Format != DXGI_FORMAT_R32_FLOAT)
        return;
    Ptr<ID3D11Resource> depth, game;
    in[0]->GetResource(&depth);
    out->GetResource(&game);
    Ptr<ID3D11Texture2D> t;
    D3D11_TEXTURE2D_DESC td = {};
    if (SUCCEEDED(game.As(&t)))
        t->GetDesc(&td);
    SqvfrTextureWidened w;
    Ptr<ID3D11Buffer> screen, camera, cascades;
    c->CSGetConstantBuffers(0, 1, &screen);
    c->CSGetConstantBuffers(3, 1, &camera);
    c->CSGetConstantBuffers(5, 1, &cascades);
    if (td.Width != eyeW_ || td.Height != eyeH_ || !sqvfr::texture_widened(host_, depth.Get(), w) || !screen || !camera || !cascades)
        return;
    Mask& m = masks_[0];
    if (!wide_mask(m, DXGI_FORMAT_R8_UNORM, true))
        return;
    const Bypass own(host_);
    Ptr<ID3D11ComputeShader> shader;
    c->CSGetShader(&shader, nullptr, nullptr);
    Ptr<ID3D11Buffer> second;
    c->CSGetConstantBuffers(1, 1, &second);

    const RectF& b = eyes_[eye_].box;
    const float wide = static_cast<float>(eyeW_ + focusW_), high = static_cast<float>(std::max(eyeH_, focusH_));
    const float ew = static_cast<float>(eyeW_), eh = static_cast<float>(eyeH_);
    const float move[4] = {wide * b.w / (roomRect_.w * ew), high * b.h / (roomRect_.h * eh),
                           2 * (b.x + (wide / 2 - roomRect_.x) / roomRect_.w * b.w) / ew - 1,
                           1 - 2 * (b.y + (high / 2 - roomRect_.y) / roomRect_.h * b.h) / eh};
    c->UpdateSubresource(move_.Get(), 0, nullptr, move, 0, 0);
    // The pass's own globals: nothing but one over the size of the picture, the last two values.
    float size[32] = {};
    size[30] = 1 / wide;
    size[31] = 1 / high;
    c->UpdateSubresource(screen_.Get(), 0, nullptr, size, 0, 0);
    ID3D11Buffer* const from[2] = {camera.Get(), move_.Get()};
    c->CSSetShader(cameraCs_.Get(), nullptr, 0);
    c->CSSetConstantBuffers(0, 2, from);
    c->CSSetUnorderedAccessViews(0, 1, cameraStore_.GetAddressOf(), nullptr);
    c->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* const noStore = nullptr;
    c->CSSetUnorderedAccessViews(0, 1, &noStore, nullptr);
    c->CopyResource(camera_.Get(), cameraOut_.Get());

    // No edge mask (t2): the game's holds nothing, and none reads as nothing.
    ID3D11ShaderResourceView* const none = nullptr;
    ID3D11Buffer* const globals[2] = {screen_.Get(), second.Get()};
    c->CSSetShader(shader.Get(), nullptr, 0);
    c->CSSetConstantBuffers(0, 2, globals);
    c->CSSetConstantBuffers(3, 1, camera_.GetAddressOf());
    c->CSSetShaderResources(2, 1, &none);
    c->CSSetUnorderedAccessViews(0, 1, m.store.GetAddressOf(), nullptr);
    c->Dispatch((eyeW_ + focusW_ + 7) / 8, (focusH_ + 7) / 8, 1);

    c->CSSetConstantBuffers(0, 1, screen.GetAddressOf());
    c->CSSetConstantBuffers(3, 1, camera.GetAddressOf());
    c->CSSetShaderResources(2, 1, in[2].GetAddressOf());
    c->CSSetUnorderedAccessViews(0, 1, out.GetAddressOf(), nullptr);
    m.from = game.Get();
    ++stats_.shadows;
}

ID3D11ShaderResourceView* QuadView::depth_view(ID3D11Resource* depth) {
    if (!depth || depthOf_.Get() != depth) {
        depthView_.Reset();
        depthOf_.Reset();
        const CD3D11_SHADER_RESOURCE_VIEW_DESC d(D3D11_SRV_DIMENSION_TEXTURE2DMS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
        if (!depth || FAILED(device_->CreateShaderResourceView(depth, &d, &depthView_)))
            return nullptr;
        depthOf_ = depth;
    }
    return depthView_.Get();
}

void QuadView::aim(float x, float y, bool valid) {
    aim_[0] = x;
    aim_[1] = y;
    aimValid_ = valid;
}

// The depth of the layer just drawn, round where the left eye looks.
void QuadView::look(ID3D11DeviceContext* c) {
    looked_ = true;
    const Bypass own(host_);
    ID3D11ShaderResourceView* const depth = depth_view(sceneDepth_.Get());
    if (!depth)
        return;
    const float(&e)[4] = record_.outerTan[0];
    const float w = static_cast<float>(eyeW_), h = static_cast<float>(eyeH_);
    look_.read(own_.Get(), depth, static_cast<int>((aimed_[0] - e[0]) / (e[1] - e[0]) * w),
               static_cast<int>((e[2] - aimed_[1]) / (e[2] - e[3]) * h), static_cast<int>(eyeW_), static_cast<int>(eyeH_), layer_ == 0);
    run(c);
}

// The game clears the depth between the world and the car's inside: the world's is read before it goes.
void QuadView::clearing(ID3D11DeviceContext* c, void* dsv, std::uint32_t flags) {
    if ((!on_ && !waiting_) || !dsv || !(flags & D3D11_CLEAR_DEPTH))
        return;
    Ptr<ID3D11Resource> r;
    static_cast<ID3D11View*>(dsv)->GetResource(&r);
    SqvfrTextureWidened w;
    if (areaOn_ && sqvfr::texture_widened(host_, r.Get(), w)) {
        cleared_ = static_cast<ID3D11DepthStencilView*>(dsv);
        clearedOf_ = r;
    }
    if (!looking() || cameraDue_ || r != sceneDepth_)
        return;
    if (!looked_)
        look(c);
    ++layer_;
    looked_ = false;
    cameraDue_ = true;
}

// The car's inside is done and its glass comes next: read before that, lest the windscreen be what is looked at.
void QuadView::resolving(ID3D11DeviceContext* c, void* src) {
    SqvfrTextureWidened w;
    if (looking() && layer_ && !cameraDue_ && !looked_ && sqvfr::texture_widened(host_, src, w))
        look(c);
}

// What a mask may hold: the light in one or two values, the track surface's details in a colour's place.
bool mask_format(int kind, DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8_UNORM || f == DXGI_FORMAT_R8G8_UNORM ||
           (kind >= 2 && (f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_SNORM));
}

// The wide mask of kind `kind` made from what the game has bound, once an eye. False: not a mask as known.
bool QuadView::mask(ID3D11DeviceContext* c, int kind, ID3D11ShaderResourceView* game) {
    Mask& m = masks_[kind];
    if (!game || !depth_) {
        maskMiss = game ? "no depth bound" : "no mask bound";
        return false;
    }
    Ptr<ID3D11Resource> r;
    game->GetResource(&r);
    if (m.from && m.from == r.Get())
        return true;
    Ptr<ID3D11Texture2D> t, z;
    if (FAILED(r.As(&t)) || FAILED(depth_.As(&z)))
        return false;
    D3D11_TEXTURE2D_DESC td, zd;
    t->GetDesc(&td);
    z->GetDesc(&zd);
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    game->GetDesc(&v);
    if (td.Width != eyeW_ || td.Height != eyeH_ || td.SampleDesc.Count != 1 || zd.Format != DXGI_FORMAT_R24G8_TYPELESS ||
        zd.SampleDesc.Count < 2 || !mask_format(kind, v.Format)) {
        char b[160];
        std::snprintf(b, sizeof b, "mask %d: %ux%u x%u format %d, depth format %d x%u", kind, td.Width, td.Height, td.SampleDesc.Count,
                      static_cast<int>(v.Format), static_cast<int>(zd.Format), zd.SampleDesc.Count);
        maskMiss = b;
        return false;
    }
    if (!wide_mask(m, v.Format, kind == 0 && v.Format == DXGI_FORMAT_R8_UNORM))
        return false;
    if (!depth_view(depth_.Get())) {
        maskMiss = "no view of the depth";
        return false;
    }
    const Eye& e = eyes_[eye_];
    ID3D11ShaderResourceView* const in[2] = {game, depthView_.Get()};
    own_->PSSetShaderResources(0, 2, in);
    const float k[12] = {e.box.x, e.box.y, e.box.w, e.box.h, roomRect_.w, roomRect_.h, static_cast<float>(eyeW_),
                         static_cast<float>(eyeH_), roomRect_.x, roomRect_.y, 0, 0};
    full_screen(m.wide.target.Get(), roomRect_, maskPs_.Get(), k);
    run(c);
    m.from = r.Get();
    return true;
}

void QuadView::redraw(ID3D11DeviceContext* c, const SqvfrDrawCall& d) {
    UINT nv = 1, ns = 1;
    D3D11_VIEWPORT vp = {};
    c->RSGetViewports(&nv, &vp);
    Ptr<ID3D11RasterizerState> raster;
    c->RSGetState(&raster);
    bool hadScissor = false;
    ID3D11RasterizerState* const on = scissored(raster.Get(), hadScissor);
    if (!nv || !on) {
        ++stats_.skipped;
        return;
    }
    D3D11_RECT scissor = {};
    c->RSGetScissorRects(&ns, &scissor);
    const RectF v = zoom_.map({vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height});
    D3D11_RECT cut = {static_cast<LONG>(roomRect_.x), 0, static_cast<LONG>(roomRect_.x + roomRect_.w), static_cast<LONG>(roomRect_.h)};
    if (hadScissor && ns) {
        const RectF s = zoom_.map({static_cast<float>(scissor.left), static_cast<float>(scissor.top),
                                   static_cast<float>(scissor.right - scissor.left), static_cast<float>(scissor.bottom - scissor.top)});
        cut.left = std::max(cut.left, static_cast<LONG>(std::floor(s.x)));
        cut.top = std::max(cut.top, static_cast<LONG>(std::floor(s.y)));
        cut.right = std::min(cut.right, static_cast<LONG>(std::ceil(s.x + s.w)));
        cut.bottom = std::min(cut.bottom, static_cast<LONG>(std::ceil(s.y + s.h)));
    }
    constexpr float kBound = 32767;
    if (cut.left >= cut.right || cut.top >= cut.bottom || v.x < -kBound || v.y < -kBound || v.x + v.w > kBound ||
        v.y + v.h > kBound) {
        ++stats_.skipped;
        return;
    }
    Ptr<ID3D11PixelShader> ps;
    c->PSGetShader(&ps, nullptr, nullptr);
    const PixelShader* const shader = ps ? &pixel_shader(ps.Get()) : nullptr;
    // With all its masks at the focus view's own pixels the game's shader is right as it is; else its position twin reads
    // the eye's. One that only fades things in and out by a pattern of pixels is right as it is, too: its twin would make
    // the pattern of the eye's pixels, large squares here.
    Ptr<ID3D11ShaderResourceView> was[kMasks];
    const bool reads = shader && std::any_of(shader->slot, shader->slot + kMasks, [](int s) { return s >= 0; });
    bool fine = shader && shader->listed && (fineMasks || !reads);
    for (int k = 0; k < kMasks && fine; ++k)
        if (shader->slot[k] >= 0) {
            c->PSGetShaderResources(shader->slot[k], 1, &was[k]);
            fine = mask(c, k, was[k].Get());
        }
    ID3D11PixelShader* const twin = !fine && shader ? shader->moved.Get() : nullptr;
    if (fine) {
        stats_.masked += reads;
        for (int k = 0; k < kMasks; ++k)
            if (shader->slot[k] >= 0)
                c->PSSetShaderResources(shader->slot[k], 1, masks_[k].wide.view.GetAddressOf());
    }
    if (twin && !remapBound_) {
        c->PSSetConstantBuffers(sqvfr::kMultiViewPixelRemapSlot, 1, pixelRemap_.GetAddressOf());
        remapBound_ = true;
    }
    const D3D11_VIEWPORT focus = {v.x, v.y, v.w, v.h, vp.MinDepth, vp.MaxDepth};
    c->RSSetViewports(1, &focus);
    c->RSSetScissorRects(1, &cut);
    c->RSSetState(on);
    if (twin)
        c->PSSetShader(twin, nullptr, 0);
    auto* const indirect = static_cast<ID3D11Buffer*>(d.indirect);
    switch (d.entry) {
    case SQVFR_D3D11_DRAW: c->Draw(d.count, d.start); break;
    case SQVFR_D3D11_DRAW_INDEXED: c->DrawIndexed(d.count, d.start, d.baseVertex); break;
    case SQVFR_D3D11_DRAW_INSTANCED: c->DrawInstanced(d.count, d.instances, d.start, d.startInstance); break;
    case SQVFR_D3D11_DRAW_INDEXED_INSTANCED:
        c->DrawIndexedInstanced(d.count, d.instances, d.start, d.baseVertex, d.startInstance);
        break;
    case SQVFR_D3D11_DRAW_INSTANCED_INDIRECT: c->DrawInstancedIndirect(indirect, d.indirectOffset); break;
    case SQVFR_D3D11_DRAW_INDEXED_INSTANCED_INDIRECT: c->DrawIndexedInstancedIndirect(indirect, d.indirectOffset); break;
    case SQVFR_D3D11_DRAW_AUTO: c->DrawAuto(); break;
    default: ++stats_.skipped; break;
    }
    if (twin)
        c->PSSetShader(ps.Get(), nullptr, 0);
    if (fine)
        for (int k = 0; k < kMasks; ++k)
            if (shader->slot[k] >= 0)
                c->PSSetShaderResources(shader->slot[k], 1, was[k].GetAddressOf());
    c->RSSetState(raster.Get());
    c->RSSetViewports(nv, &vp);
    c->RSSetScissorRects(ns, ns ? &scissor : nullptr);
    ++stats_.redraws;
}

void QuadView::draw(ID3D11DeviceContext* c, const SqvfrDrawCall& d) {
    if (!on_ || eye_ > 2)
        return;
    const bool first = newPass_;
    newPass_ = false;
    if (room_) {
        if (eye_ > 1 || !(edges_[0][1] > edges_[0][0]))
            return;
        const Bypass own(host_);
        const double t = now_ms();
        if (!eyes_[eye_].started)
            begin_eye(c);
        if (cameraDue_ && looking() && depth_) {
            cameraDue_ = false;
            sceneDepth_ = depth_;
            look_.camera(c);
        }
        if (clearedOf_ && clearedOf_ == depth_)
            cover(c);
        redraw(c, d);
        stats_.redrawMs += now_ms() - t;
        return;
    }
    if (!first || !bound_)
        return;
    // The first draw of a pass elsewhere: the game reading its finished scene ends the eye; the eye's last picture after
    // that is the first sRGB image of the eye's size.
    if (eye_ < 2 && eyes_[eye_].started) {
        Ptr<ID3D11ShaderResourceView> in;
        c->PSGetShaderResources(0, 1, &in);
        Ptr<ID3D11Resource> r;
        if (in)
            in->GetResource(&r);
        SqvfrTextureWidened w;
        if (r && sqvfr::texture_widened(host_, r.Get(), w) && w.format == DXGI_FORMAT_R11G11B10_FLOAT) {
            if (looking()) {
                if (!looked_ && !cameraDue_)
                    look(c);
                const Bypass own(host_);
                look_.finish(c, aimed_[0], aimed_[1]);
            }
            capture(c, in.Get());
            eyes_[eye_++].captured = true;
            ++stats_.captures;
        }
        return;
    }
    if (eye_ > 0 && !eyes_[eye_ - 1].finalTexture) {
        Ptr<ID3D11Texture2D> t;
        D3D11_TEXTURE2D_DESC td = {};
        if (SUCCEEDED(bound_.As(&t)))
            t->GetDesc(&td);
        if (td.Width == eyeW_ && td.Height == eyeH_ && td.SampleDesc.Count == 1 && td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
            eyes_[eye_ - 1].finalTexture = bound_.Get();
    }
}

void QuadView::full_screen(ID3D11RenderTargetView* target, const RectF& at, ID3D11PixelShader* ps, const float (&k)[12]) {
    const D3D11_VIEWPORT vp = {at.x, at.y, at.w, at.h, 0, 1};
    own_->UpdateSubresource(constants_.Get(), 0, nullptr, k, 0, 0);
    own_->OMSetRenderTargets(1, &target, nullptr);
    own_->RSSetViewports(1, &vp);
    own_->RSSetState(plain_.Get());
    own_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    own_->VSSetShader(vs_.Get(), nullptr, 0);
    own_->PSSetShader(ps, nullptr, 0);
    own_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    own_->PSSetSamplers(0, 1, linear_.GetAddressOf());
    own_->Draw(3, 0);
}

void QuadView::run(ID3D11DeviceContext* c) {
    Ptr<ID3D11CommandList> list;
    if (SUCCEEDED(own_->FinishCommandList(FALSE, &list)))
        c->ExecuteCommandList(list.Get(), TRUE);
}

void QuadView::capture(ID3D11DeviceContext* c, ID3D11ShaderResourceView* scene) {
    const Bypass own(host_);
    const Eye& e = eyes_[eye_];
    own_->PSSetShaderResources(0, 1, &scene);
    const float room[12] = {0, 0, 0, 0, 0, 0, 0, 0, roomRect_.x, roomRect_.y, 0, 0};
    full_screen(focusHdr_[eye_].target.Get(), {0, 0, roomRect_.w, roomRect_.h}, resolvePs_.Get(), room);
    const float eye[12] = {0, 0, 0, 0, 0, 0, 0, 0, static_cast<float>(e.cropX), static_cast<float>(e.cropY), 0, 0};
    const float w = std::min(e.box.w + 2 * kMargin + 2, static_cast<float>(eyeW_ - e.cropX));
    const float h = std::min(e.box.h + 2 * kMargin + 2, static_cast<float>(eyeH_ - e.cropY));
    full_screen(eyeHdr_[eye_].target.Get(), {0, 0, std::ceil(w), std::ceil(h)}, resolvePs_.Get(), eye);
    run(c);
}

void QuadView::copied(ID3D11DeviceContext* c, void* dst, void* src) {
    if (!on_ || eye_ < 2)
        return;
    for (int i = 0; i < 2; ++i) {
        Eye& e = eyes_[i];
        if (e.hasFinal || !e.finalTexture || e.finalTexture != src)
            continue;
        const Bypass own(host_);
        // Kept now: the game clears its own image before the frame ends.
        const D3D11_BOX all = {0, 0, 0, eyeW_, eyeH_, 1};
        c->CopySubresourceRegion(atlas_.texture.Get(), 0, i * std::max(eyeW_, focusW_), 0, 0, e.finalTexture, 0, &all);
        e.hasFinal = true;
        e.submitted = dst;
        return;
    }
}

bool QuadView::record(SqvfrViews4Frame& f) const {
    if (!on_ || !eyes_[0].hasFinal || !eyes_[1].hasFinal)
        return false;
    const std::uint32_t size = f.size;
    f = record_;
    f.size = size;
    f.turn[0][3] = f.turn[1][3] = 1;
    return true;
}

ID3D11Texture2D* QuadView::atlas(ID3D11DeviceContext* c, void* const (&eyes)[2], float (&uv)[4][4]) {
    if (!on_)
        return nullptr;
    if (!eyes_[0].hasFinal || !eyes_[1].hasFinal) {
        tone_.forget();
        miss_ = !eyes_[0].started ? "no scene drawn"
                : !eyes_[1].captured ? "the scene's end wasn't found"
                : !eyes_[1].finalTexture ? "the finished eye wasn't found"
                                         : "the finished eye wasn't copied";
        return nullptr;
    }
    // Which of the two each submitted eye is; a surprise is drawn right from the next frame on.
    int of[2];
    for (int v = 0; v < 2; ++v)
        of[v] = eyes_[0].submitted == eyes[v] ? 0 : eyes_[1].submitted == eyes[v] ? 1 : -1;
    if (of[0] < 0 || of[1] < 0 || of[0] == of[1]) {
        miss_ = "the submitted images aren't the copied ones";
        return nullptr;
    }
    if (order_[of[0]] != 0) {
        order_[of[0]] = 0;
        order_[of[1]] = 1;
        miss_ = "the eyes' order learned";
        return nullptr;
    }
    const Bypass own(host_);
    const std::uint32_t cell = std::max(eyeW_, focusW_);
    const float aw = static_cast<float>(2 * cell), ah = static_cast<float>(eyeH_ + focusH_);
    const float ew = static_cast<float>(eyeW_), eh = static_cast<float>(eyeH_);
    for (int i = 0; i < 2; ++i) {
        const Eye& e = eyes_[i];
        const float x = static_cast<float>(i * cell);
        FocusTone::In t = {focusHdr_[i].view.Get(), eyeHdr_[i].view.Get(), atlas_.view.Get(), focusFinal_.target.Get(),
                           {e.box.x, e.box.y, e.box.w, e.box.h}, static_cast<int>(focusW_), static_cast<int>(focusH_), e.cropX, e.cropY,
                           std::min(static_cast<int>(eyeW_) - e.cropX, static_cast<int>(e.box.w) + 2 * kMargin + 1),
                           std::min(static_cast<int>(eyeH_) - e.cropY, static_cast<int>(e.box.h) + 2 * kMargin + 1),
                           static_cast<int>(i * cell)};
        tone_.compose(own_.Get(), t, i);
        own_->CopySubresourceRegion(atlas_.texture.Get(), 0, i * cell, eyeH_, 0, focusFinal_.texture.Get(), 0, nullptr);
        const float eyeUv[4] = {x / aw, 0, ew / aw, eh / ah};
        const float focusUv[4] = {x / aw, eh / ah, roomRect_.w / aw, roomRect_.h / ah};
        std::memcpy(uv[e.view], eyeUv, sizeof eyeUv);
        std::memcpy(uv[e.view + 2], focusUv, sizeof focusUv);
    }
    run(c);
    ++stats_.composed;
    if (burst.wanted()) {
        const int i = of[0];
        const Eye& e = eyes_[i];
        burst.keep(c, atlas_.texture.Get(), i * cell, 0, eyeW_, eyeH_, L"eye");
        burst.keep(c, atlas_.texture.Get(), i * cell, eyeH_, focusW_, focusH_, L"focus");
        burst.keep(c, focusHdr_[i].texture.Get(), 0, 0, focusW_, focusH_, L"focus-raw");
        const UINT w = std::min(eyeW_ - e.cropX, static_cast<UINT>(e.box.w) + 2 * kMargin + 2);
        const UINT h = std::min(eyeH_ - e.cropY, static_cast<UINT>(e.box.h) + 2 * kMargin + 2);
        burst.keep(c, eyeHdr_[i].texture.Get(), 0, 0, w, h, L"eye-raw");
        char b[200];
        std::snprintf(b, sizeof b, "box %.4f %.4f %.4f %.4f crop %d %d eye %u %u focus %u %u", e.box.x, e.box.y, e.box.w, e.box.h,
                      e.cropX, e.cropY, eyeW_, eyeH_, focusW_, focusH_);
        burst.note(b);
        burstDone = burst.next(c);
    }
    return atlas_.texture.Get();
}

void QuadView::frame_end() {
    ++stats_.frames;
    ended_ = true;
}

QuadView::Stats QuadView::take_stats() {
    const Stats s = stats_;
    stats_ = Stats();
    return s;
}

}  // namespace dr2
