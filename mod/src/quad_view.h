// The focus views: every draw into the game's widened multisampled targets drawn a second time into the room beside
// the eye, zoomed to the focus box; at the eye's end both parts kept; at the frame's end the four views in one atlas for
// the core's compositor. The game's post-processing isn't run on the focus view: its picture takes the eye's finished
// one and adds the detail the focus view has over the eye.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>

#include "focus_math.h"
#include "mod.hpp"

namespace dr2 {

class QuadView {
public:
    explicit QuadView(const SqvfrHost* host) : host_(host) {}

    // The launch's sizes: the eye offered and the focus view's room beside it.
    void sizes(std::uint32_t eyeW, std::uint32_t eyeH, std::uint32_t focusW, std::uint32_t focusH);
    // The box as shares of the eye the game draws. The core hands them over with the crop already worked in.
    void box(double shareX, double shareY);
    void eye_edges(int view, const float (&tangents)[4]);  // left, right, up, down
    void gaze(int view, float x, float y);

    // The session's device; the textures are made when the game first draws into widened targets (OpenComposite's own
    // first session never does). When that fails, `error` says why and the eyes go out as the game drew them.
    void session(ID3D11Device* device);
    void detach();

    // The game's calls, on the thread that draws.
    void targets(std::uint32_t n, void* const* rtvs, void* dsv);
    void draw(ID3D11DeviceContext* c, const SqvfrDrawCall& d);
    void copied(ID3D11DeviceContext* c, void* dst, void* src);

    // xrEndFrame: the frame's record, then the atlas (null: no four views this frame).
    bool record(SqvfrViews4Frame& f) const;
    ID3D11Texture2D* atlas(ID3D11DeviceContext* c, void* const (&eyes)[2], float (&uv)[4][4]);
    void frame_end();  // xrEndFrame, before record() and atlas(): the frame is let go at the next one's first bind

    struct Stats {
        std::uint64_t frames = 0, composed = 0, redraws = 0, skipped = 0, captures = 0;
        double redrawMs = 0;
    };
    Stats take_stats();
    // Focus view pixels per eye pixel, across and down: 1 is no sharper than the periphery.
    void sharpness(double& x, double& y) const {
        const RectF& b = eyes_[0].box;
        x = b.w > 0 ? focusW_ / b.w : 0;
        y = b.h > 0 ? focusH_ / b.h : 0;
    }
    const std::string& last_miss() const { return miss_; }
    std::string error;

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Target {
        Ptr<ID3D11Texture2D> texture;
        Ptr<ID3D11RenderTargetView> target;
        Ptr<ID3D11ShaderResourceView> view;
    };
    struct Eye {  // in the order the game draws them
        bool started = false, captured = false, hasFinal = false;
        int view = 0;
        RectF box;
        int cropX = 0, cropY = 0;  // the top-left of the eye's kept part, in eye pixels
        ID3D11Resource* finalTexture = nullptr;  // compared, never used
        void* submitted = nullptr;               // the swapchain image it was copied to
    };
    struct Shaders;

    bool attach(ID3D11Device* device);
    bool make(Target& t, std::uint32_t w, std::uint32_t h, DXGI_FORMAT texture, DXGI_FORMAT view);
    void begin_eye(ID3D11DeviceContext* c);
    void capture(ID3D11DeviceContext* c, ID3D11ShaderResourceView* scene);
    void redraw(ID3D11DeviceContext* c, const SqvfrDrawCall& d);
    ID3D11RasterizerState* scissored(ID3D11RasterizerState* state, bool& hadScissor);
    ID3D11PixelShader* moved(ID3D11PixelShader* shader);
    void full_screen(ID3D11RenderTargetView* target, float w, float h, ID3D11PixelShader* ps, const float (&k)[12]);
    void run(ID3D11DeviceContext* c);

    const SqvfrHost* host_;
    std::uint32_t eyeW_ = 0, eyeH_ = 0, focusW_ = 0, focusH_ = 0;
    double shareX_ = 0.25, shareY_ = 0.25;
    float edges_[2][4] = {}, gaze_[2][2] = {};
    bool on_ = false, ended_ = false;
    Ptr<ID3D11Device> waiting_;

    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> own_;  // deferred: the game's state comes back after each run
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> resolvePs_, focusPs_;
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11RasterizerState> plain_;
    Ptr<ID3D11Buffer> pixelRemap_, constants_;
    Target focusHdr_[2], eyeHdr_[2], focusFinal_;
    Target atlas_;

    bool room_ = false;           // the bound targets are widened ones
    bool newPass_ = false;        // no draw since the last bind
    bool remapBound_ = false;
    Ptr<ID3D11Resource> bound_;   // the bound first colour target
    int eye_ = 0;
    Eye eyes_[2];
    int order_[2] = {0, 1};       // the view each drawn eye is, as the last frame's copies showed
    Zoom zoom_;
    RectF roomRect_;
    SqvfrViews4Frame record_ = {};

    struct Raster {
        Ptr<ID3D11RasterizerState> key, on;
        bool scissor = false;
    };
    std::unordered_map<ID3D11RasterizerState*, Raster> rasters_;
    std::unordered_map<ID3D11PixelShader*, std::pair<Ptr<ID3D11PixelShader>, Ptr<ID3D11PixelShader>>> moved_;
    Stats stats_;
    std::string miss_;
};

}  // namespace dr2
