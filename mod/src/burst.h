// A few frames in a row of the left eye as the mod holds them, written to files: the game's own pictures before the mod
// puts them together and the result, to tell where something restless in the picture comes from.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <vector>

namespace dr2 {

class Burst {
public:
    void start(int frames, const std::wstring& stem) {
        if (left_ || !pictures_.empty())
            return;
        left_ = frames;
        frame_ = 0;
        stem_ = stem;
        notes_.clear();
    }
    bool wanted() const { return left_ > 0; }
    void reset() {
        left_ = 0;
        pictures_.clear();
    }
    // The part of `t` from (x, y), `w` x `h`, kept until the last frame is in.
    void keep(ID3D11DeviceContext* c, ID3D11Texture2D* t, UINT x, UINT y, UINT w, UINT h, const wchar_t* name) {
        Microsoft::WRL::ComPtr<ID3D11Device> d;
        c->GetDevice(&d);
        D3D11_TEXTURE2D_DESC td;
        t->GetDesc(&td);
        Picture p;
        p.bytes = td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
        p.w = w;
        p.h = h;
        p.name = std::to_wstring(frame_) + L"-" + name + L"-" + std::to_wstring(w) + L"x" + std::to_wstring(h) +
                 (p.bytes == 8 ? L".rgba16f" : L".rgba8");
        const D3D11_TEXTURE2D_DESC s = {w, h, 1, 1, td.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        if (FAILED(d->CreateTexture2D(&s, nullptr, &p.texture)))
            return;
        const D3D11_BOX b = {x, y, 0, x + w, y + h, 1};
        c->CopySubresourceRegion(p.texture.Get(), 0, 0, 0, 0, t, 0, &b);
        pictures_.push_back(p);
    }
    void note(const std::string& line) { notes_ += line + "\n"; }
    // True once the last frame is in and written (waits for the GPU and the disk).
    bool next(ID3D11DeviceContext* c) {
        ++frame_;
        if (--left_ > 0)
            return false;
        written = 0;
        for (const Picture& p : pictures_) {
            D3D11_MAPPED_SUBRESOURCE m;
            FILE* f = nullptr;
            if (FAILED(c->Map(p.texture.Get(), 0, D3D11_MAP_READ, 0, &m)))
                continue;
            if (!_wfopen_s(&f, (stem_ + p.name).c_str(), L"wb") && f) {
                bool ok = true;
                for (UINT y = 0; y < p.h; ++y)
                    ok = std::fwrite(static_cast<const char*>(m.pData) + y * m.RowPitch, p.bytes, p.w, f) == p.w && ok;
                written += std::fclose(f) == 0 && ok;
            }
            c->Unmap(p.texture.Get(), 0);
        }
        FILE* f = nullptr;
        if (!_wfopen_s(&f, (stem_ + L"notes.txt").c_str(), L"wb") && f) {
            std::fwrite(notes_.data(), 1, notes_.size(), f);
            std::fclose(f);
        }
        asked = static_cast<int>(pictures_.size());
        pictures_.clear();
        return true;
    }
    int written = 0, asked = 0;

private:
    struct Picture {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        UINT w = 0, h = 0, bytes = 4;
        std::wstring name;
    };
    std::vector<Picture> pictures_;
    std::wstring stem_;
    std::string notes_;
    int left_ = 0, frame_ = 0;
};

}  // namespace dr2
