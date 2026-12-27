#include "census.h"

#include "compute_names.h"

#include <d3d11_1.h>
#include <wrl/client.h>

#include <cstdarg>
#include <cstdio>

#include "mod_multi_view.hpp"

namespace dr2 {
namespace {

using Microsoft::WRL::ComPtr;

const char* format_name(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "RGBA16T";
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "RGBA16F";
        case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10F";
        case DXGI_FORMAT_R10G10B10A2_UNORM: return "RGB10A2";
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "RGBA8T";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "RGBA8s";
        case DXGI_FORMAT_R32G8X24_TYPELESS: return "R32G8T";
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "D32S8";
        case DXGI_FORMAT_R32_TYPELESS: return "R32T";
        case DXGI_FORMAT_D32_FLOAT: return "D32";
        case DXGI_FORMAT_R32_FLOAT: return "R32F";
        case DXGI_FORMAT_R24G8_TYPELESS: return "R24G8T";
        case DXGI_FORMAT_D24_UNORM_S8_UINT: return "D24S8";
        case DXGI_FORMAT_R16_TYPELESS: return "R16T";
        case DXGI_FORMAT_D16_UNORM: return "D16";
        case DXGI_FORMAT_R16G16_FLOAT: return "RG16F";
        case DXGI_FORMAT_R16_FLOAT: return "R16F";
        case DXGI_FORMAT_R8_UNORM: return "R8";
        case DXGI_FORMAT_R8G8_UNORM: return "RG8";
        default: return nullptr;
    }
}

template <class Shader> bool has_twin(Shader* s, const GUID& id) {
    ComPtr<IUnknown> twin;
    UINT size = sizeof(IUnknown*);
    return SUCCEEDED(s->GetPrivateData(id, &size, twin.GetAddressOf())) && twin;
}

// The shader's name (its checksum's first 8 bytes, as the core's dump files are named) and its bytecode facts.
template <class Shader> std::string shader_name(Shader* s, std::uint32_t& facts) {
    sqvfr::MultiViewShaderIdentity id;
    UINT size = sizeof id;
    char name[40];
    facts = 0;
    if (SUCCEEDED(s->GetPrivateData(sqvfr::kMultiViewShaderIdentity, &size, &id))) {
        facts = id.facts;
        std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(id.hash));
    } else {
        std::snprintf(name, sizeof name, "unseen-%p", static_cast<void*>(s));
    }
    return name;
}

std::string mask_text(const std::set<unsigned>& slots) {
    std::string t;
    for (unsigned s : slots)
        t += (t.empty() ? "" : ",") + std::to_string(s);
    return t.empty() ? "-" : t;
}

}  // namespace

void Census::line(const char* format, ...) {
    if (text_.size() > 8u << 20)
        return;  // a bound for a frame that goes wrong
    char b[1024];
    va_list a;
    va_start(a, format);
    std::vsnprintf(b, sizeof b, format, a);
    va_end(a);
    text_ += b;
    text_ += '\n';
}

void Census::begin(std::uint64_t frame) {
    *this = Census();
    on_ = true;
    frame_ = frame;
    text_.reserve(1u << 20);
}

std::string Census::finish() {
    if (!on_)
        return {};
    close_pass();
    line("");
    line("TEXTURES");
    for (const auto& [id, d] : described_)
        line("  T%d %s", id, d.c_str());
    line("VERTEX SHADERS (draws, name, notes)");
    for (const auto& [n, u] : vs_)
        line("  %5u %s%s", u.draws, n.c_str(), u.note.c_str());
    line("PIXEL SHADERS (draws, name, notes)");
    for (const auto& [n, u] : ps_)
        line("  %5u %s%s", u.draws, n.c_str(), u.note.c_str());
    on_ = false;
    return "FRAME " + std::to_string(frame_) + "\n" + std::move(text_);
}

std::string Census::texture(void* resource) {
    if (!resource)
        return "-";
    const auto [it, added] = ids_.try_emplace(resource, static_cast<int>(ids_.size()) + 1);
    const int id = it->second;
    if (added) {
        auto* r = static_cast<ID3D11Resource*>(resource);
        D3D11_RESOURCE_DIMENSION dim;
        r->GetType(&dim);
        char b[200];
        ComPtr<ID3D11Texture2D> t;
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&t)))) {
            D3D11_TEXTURE2D_DESC d;
            t->GetDesc(&d);
            const char* f = format_name(d.Format);
            char number[16];
            std::snprintf(number, sizeof number, "fmt%d", static_cast<int>(d.Format));
            std::snprintf(b, sizeof b, "%ux%u %s x%u mips%u layers%u bind0x%x misc0x%x", d.Width, d.Height, f ? f : number,
                          d.SampleDesc.Count, d.MipLevels, d.ArraySize, d.BindFlags, d.MiscFlags);
        } else {
            std::snprintf(b, sizeof b, "dimension %d", static_cast<int>(dim));
        }
        described_[id] = b;
    }
    return "T" + std::to_string(id) + "(" + described_[id].substr(0, described_[id].find(" mips")) + ")";
}

std::string Census::view_texture(void* view) {
    if (!view)
        return "-";
    ComPtr<ID3D11Resource> r;
    static_cast<ID3D11View*>(view)->GetResource(&r);
    return texture(r.Get());
}

// The textures bound to the pixel (or compute) stage that something renders to: a pass's real inputs.
std::string Census::inputs(ID3D11DeviceContext* c, bool compute) {
    constexpr UINT kCount = 32;
    ID3D11ShaderResourceView* v[kCount] = {};
    if (compute)
        c->CSGetShaderResources(0, kCount, v);
    else
        c->PSGetShaderResources(0, kCount, v);
    std::string out;
    for (UINT i = 0; i < kCount; ++i) {
        if (!v[i])
            continue;
        ComPtr<ID3D11Resource> r;
        v[i]->GetResource(&r);
        ComPtr<ID3D11Texture2D> t;
        if (SUCCEEDED(r.As(&t))) {
            D3D11_TEXTURE2D_DESC d;
            t->GetDesc(&d);
            if (d.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS))
                out += " t" + std::to_string(i) + "=" + texture(r.Get());
        }
        v[i]->Release();
    }
    return out;
}

std::string Census::vertex_shader(ID3D11DeviceContext* c, std::string& note) {
    ComPtr<ID3D11VertexShader> s;
    c->VSGetShader(&s, nullptr, nullptr);
    if (!s)
        return "none";
    std::uint32_t facts;
    std::string n = shader_name(s.Get(), facts);
    note = has_twin(s.Get(), sqvfr::kMultiViewTwin) ? " twin" : " NO-TWIN";
    note += has_twin(s.Get(), sqvfr::kMultiViewInstancedTwin) ? " itwin" : " no-itwin";
    return n;
}

std::string Census::pixel_shader(ID3D11DeviceContext* c, std::string& note) {
    ComPtr<ID3D11PixelShader> s;
    c->PSGetShader(&s, nullptr, nullptr);
    if (!s)
        return "none";
    std::uint32_t facts;
    std::string n = shader_name(s.Get(), facts);
    if (facts & sqvfr::kMultiViewFactPosition)
        note += has_twin(s.Get(), sqvfr::kMultiViewPixelPositionTwin) ? " SV_Position(twin)" : " SV_Position(NO-TWIN)";
    if (facts & sqvfr::kMultiViewFactLoadMs)
        note += " loadMS";
    if (facts & sqvfr::kMultiViewFactLoad)
        note += " load";
    if (facts & (sqvfr::kMultiViewFactResinfo | sqvfr::kMultiViewFactResinfoMs))
        note += " dims";
    return n;
}

void Census::targets(ID3D11DeviceContext*, std::uint32_t, void* const*, void*, bool) {
    if (on_)
        close_pass();
}

void Census::open_pass(ID3D11DeviceContext* c) {
    passOpen_ = true;
    ++pass_;
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(8, rtv, &dsv);
    std::string t;
    for (int i = 0; i < 8; ++i)
        if (rtv[i]) {
            D3D11_RENDER_TARGET_VIEW_DESC d;
            rtv[i]->GetDesc(&d);
            t += " rt" + std::to_string(i) + "=" + view_texture(rtv[i]);
            if (d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && d.Texture2D.MipSlice)
                t += "mip" + std::to_string(d.Texture2D.MipSlice);
            else if (d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY)
                t += "slice" + std::to_string(d.Texture2DArray.FirstArraySlice);
            rtv[i]->Release();
        }
    std::string depth = " ds=-";
    if (dsv) {
        depth = " ds=" + view_texture(dsv);
        dsv->Release();
    }
    line("PASS %u%s%s", pass_, t.c_str(), depth.c_str());
}

void Census::close_pass() {
    if (!passOpen_)
        return;
    std::string v, i;
    for (const auto& s : viewports_)
        v += " [" + s + "]";
    line("  draws %u (instanced %u, indirect %u, fullscreen-like %u), vertices %llu, vs %zu, ps %zu, viewports%s", passDraws_,
         passInstanced_, passIndirect_, passFull_, static_cast<unsigned long long>(passVertices_), passVs_.size(),
         passPs_.size(), v.c_str());
    line("  cb slots vs %s, ps %s", mask_text(vsSlots_).c_str(), mask_text(psSlots_).c_str());
    for (const auto& s : inputs_)
        line("  in%s", s.c_str());
    passOpen_ = false;
    passDraws_ = passInstanced_ = passIndirect_ = passFull_ = passLines_ = 0;
    passVertices_ = 0;
    viewports_.clear();
    inputs_.clear();
    passVs_.clear();
    passPs_.clear();
    vsSlots_.clear();
    psSlots_.clear();
}

void Census::draw(ID3D11DeviceContext* c, const SqvfrDrawCall& d) {
    if (!on_)
        return;
    if (!passOpen_)
        open_pass(c);
    ++passDraws_;
    passVertices_ += static_cast<std::uint64_t>(d.count) * (d.instances ? d.instances : 1);
    passInstanced_ += d.entry == SQVFR_D3D11_DRAW_INDEXED_INSTANCED || d.entry == SQVFR_D3D11_DRAW_INSTANCED;
    passIndirect_ += d.entry == SQVFR_D3D11_DRAW_INDEXED_INSTANCED_INDIRECT || d.entry == SQVFR_D3D11_DRAW_INSTANCED_INDIRECT;

    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetViewports(&n, vp);
    char b[96];
    std::snprintf(b, sizeof b, "%u: %.0f,%.0f %.0fx%.0f z%.2f-%.2f", n, vp[0].TopLeftX, vp[0].TopLeftY, vp[0].Width,
                  vp[0].Height, vp[0].MinDepth, vp[0].MaxDepth);
    viewports_.insert(b);

    std::string vsNote, psNote;
    const std::string vs = vertex_shader(c, vsNote), ps = pixel_shader(c, psNote);
    ++passVs_[vs];
    ++passPs_[ps];
    auto& vu = vs_[vs];
    vu.note = vsNote;
    ++vu.draws;
    auto& pu = ps_[ps];
    pu.note = psNote;
    ++pu.draws;

    ID3D11Buffer* cb[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    for (int stage = 0; stage < 2; ++stage) {
        if (stage)
            c->PSGetConstantBuffers(0, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, cb);
        else
            c->VSGetConstantBuffers(0, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, cb);
        for (unsigned i = 0; i < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT; ++i)
            if (cb[i]) {
                (stage ? psSlots_ : vsSlots_).insert(i);
                cb[i]->Release();
                cb[i] = nullptr;
            }
    }

    const std::string in = inputs(c, false);
    // 3, 4 or 6 vertices once: a post-processing pass (or a sprite). Each on its own line, the first of a pass.
    if (d.count <= 6 && d.instances <= 1) {
        ++passFull_;
        if (passLines_++ < 24)
            line("  quad vs %s ps %s%s vp %s%s", vs.c_str(), ps.c_str(), psNote.c_str(), b, in.c_str());
    } else if (!in.empty() && inputs_.size() < 12) {
        inputs_.insert(in);
    }
}

void Census::resolve(void* dst, std::uint32_t dstSub, void* src, std::uint32_t) {
    if (on_) {
        close_pass();
        line("RESOLVE %s -> %s sub%u", texture(src).c_str(), texture(dst).c_str(), dstSub);
    }
}

void Census::copy(const SqvfrCopyCall& k) {
    if (!on_)
        return;
    D3D11_RESOURCE_DIMENSION dim;
    static_cast<ID3D11Resource*>(k.dst)->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
        return;
    close_pass();
    const auto* x = static_cast<const D3D11_BOX*>(k.box);
    line("COPY %s sub%u -> %s sub%u at %u,%u box %u,%u-%u,%u", texture(k.src).c_str(), k.srcSub, texture(k.dst).c_str(),
         k.dstSub, k.dstX, k.dstY, x ? x->left : 0, x ? x->top : 0, x ? x->right : 0, x ? x->bottom : 0);
}

// What the compute stage's constant buffers and samplers hold, as hex words. Waits for the GPU: a few times a session.
void Census::constants(ID3D11DeviceContext* c) {
    static int left = 8;
    if (left-- <= 0)
        return;
    ComPtr<ID3D11Device> d;
    c->GetDevice(&d);
    for (UINT slot = 0; slot < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT; ++slot) {
        ComPtr<ID3D11Buffer> b, copy;
        c->CSGetConstantBuffers(slot, 1, &b);
        if (!b)
            continue;
        D3D11_BUFFER_DESC bd;
        b->GetDesc(&bd);
        const UINT words = std::min<UINT>(bd.ByteWidth, 2048) / 4;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.BindFlags = bd.MiscFlags = 0;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(d->CreateBuffer(&bd, nullptr, &copy)))
            continue;
        c->CopyResource(copy.Get(), b.Get());
        if (FAILED(c->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m)))
            continue;
        line("  cb%u %u bytes", slot, bd.ByteWidth);
        for (UINT i = 0; i < words; i += 16) {
            std::string t;
            char x[12];
            for (UINT k = i; k < std::min(words, i + 16); ++k) {
                std::snprintf(x, sizeof x, " %08x", static_cast<const std::uint32_t*>(m.pData)[k]);
                t += x;
            }
            line("   %4u%s", i / 4, t.c_str());
        }
        c->Unmap(copy.Get(), 0);
    }
    for (UINT slot = 0; slot < 4; ++slot) {
        ComPtr<ID3D11SamplerState> s;
        c->CSGetSamplers(slot, 1, &s);
        if (!s)
            continue;
        D3D11_SAMPLER_DESC sd;
        s->GetDesc(&sd);
        line("  s%u filter %x address %d,%d,%d compare %d border %g", slot, static_cast<unsigned>(sd.Filter), sd.AddressU,
             sd.AddressV, sd.AddressW, sd.ComparisonFunc, sd.BorderColor[0]);
    }
}

void Census::dispatch(ID3D11DeviceContext* c, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    if (!on_)
        return;
    close_pass();
    ID3D11UnorderedAccessView* u[8] = {};
    c->CSGetUnorderedAccessViews(0, 8, u);
    std::string out;
    for (int i = 0; i < 8; ++i)
        if (u[i]) {
            out += " u" + std::to_string(i) + "=" + view_texture(u[i]);
            u[i]->Release();
        }
    ComPtr<ID3D11ComputeShader> s;
    c->CSGetShader(&s, nullptr, nullptr);
    std::uint64_t name = 0;
    UINT size = sizeof name;
    if (!s || FAILED(s->GetPrivateData(kComputeName, &size, &name)))
        name = 0;
    line("DISPATCH %u,%u,%u cs %016llx%s in%s", x, y, z, static_cast<unsigned long long>(name), out.c_str(), inputs(c, true).c_str());
    // The shadow mask: one channel written from the multisampled depth.
    if (out.find(" R8 x1)") != std::string::npos && inputs(c, true).find("R24G8T x4") != std::string::npos)
        constants(c);
}

void Census::clear(void* view, bool depth, float value) {
    if (on_) {
        close_pass();
        line("CLEAR%s %s %.3f", depth ? " depth" : "", view_texture(view).c_str(), value);
    }
}

void Census::execute() {
    if (on_) {
        close_pass();
        line("EXECUTE command list");
    }
}

}  // namespace dr2
