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

#include "burst.h"
#include "focus_math.h"
#include "focus_tone.h"
#include "gaze_depth.h"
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
    // The shape the compositor shows of the focus view, as the core hands it over: the rest isn't drawn.
    void shape(bool on, const SqvfrFocusArea& area, int margin);
    void shape_visible(const float (&visible)[4]);
    double shape_saved() const { return cover_[0].count ? cover_[0].saved : 0; }  // the share of the focus view left out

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
        std::uint64_t frames = 0, composed = 0, redraws = 0, skipped = 0, captures = 0, masked = 0, shadows = 0, covers = 0;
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
    // Where to read how far away the player looks: the left eye's tangents, `valid` false for the box's centre.
    void aim(float x, float y, bool valid);
    double fixation_metres() const { return look_.metres(); }  // any thread
    // Before each depth clear, and before each resolve of a widened texture: the look at the depth they come after.
    void clearing(ID3D11DeviceContext* c, void* dsv, std::uint32_t flags);
    void resolving(ID3D11DeviceContext* c, void* src);
    GazeDepth& look() { return look_; }
    std::string lookError;
    Burst burst;
    bool burstDone = false;  // set when one was written
    // After each of the game's dispatches: its shadow mask pass is run again for the focus view.
    void dispatched(ID3D11DeviceContext* c);
    std::string error;
    // Pixel shaders met: all, those with a checksum (none: the core was not asked to name them), those of the list; and
    // why the last wide mask was not made.
    unsigned shadersMet = 0, shadersNamed = 0, shadersListed = 0;
    std::string maskMiss;
    bool ownShadows = true;  // the shadow mask computed for the focus view, not brought up from the eye's
    bool fineMasks = true;  // the shadow and occlusion masks at the focus view's own resolution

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
    // What lies outside the shape, drawn at the nearest depth after each depth clear, so that the scene's draws fail there.
    struct Cover {
        Ptr<ID3D11ShaderResourceView> points;
        UINT count = 0;
        double saved = 0;
        float aspect = 0;  // the box's, in tangents, it was made for; 0: to be made
    };
    static constexpr int kMasks = 5;  // the shadow mask, the occlusion mask, the track surface's details
    struct PixelShader {
        Ptr<ID3D11PixelShader> game, moved;  // the game's, held so its address stays its own; its position twin
        bool listed = false;  // right as it is in the focus view, given the masks it loads (mask_readers.h)
        int slot[kMasks] = {-1, -1, -1, -1, -1};  // where it loads each
    };
    struct Mask {
        Target wide;  // laid out as the scene target: the focus view's mask in the room
        Ptr<ID3D11UnorderedAccessView> store;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        ID3D11Resource* from = nullptr;  // the game's mask it was made of for this eye; compared, never used
    };

    bool attach(ID3D11Device* device);
    bool make(Target& t, std::uint32_t w, std::uint32_t h, DXGI_FORMAT texture, DXGI_FORMAT view, UINT bind = 0);
    bool wide_mask(Mask& m, DXGI_FORMAT format, bool store);
    void begin_eye(ID3D11DeviceContext* c);
    void make_cover(int view, float aspect);
    void cover(ID3D11DeviceContext* c);
    void capture(ID3D11DeviceContext* c, ID3D11ShaderResourceView* scene);
    void redraw(ID3D11DeviceContext* c, const SqvfrDrawCall& d);
    ID3D11RasterizerState* scissored(ID3D11RasterizerState* state, bool& hadScissor);
    const PixelShader& pixel_shader(ID3D11PixelShader* shader);
    bool mask(ID3D11DeviceContext* c, int kind, ID3D11ShaderResourceView* game);
    void full_screen(ID3D11RenderTargetView* target, const RectF& at, ID3D11PixelShader* ps, const float (&k)[12]);
    void run(ID3D11DeviceContext* c);
    ID3D11ShaderResourceView* depth_view(ID3D11Resource* depth);
    bool looking() const { return on_ && eye_ < 2 && eyes_[eye_].started && eyes_[eye_].view == 0; }
    void look(ID3D11DeviceContext* c);

    const SqvfrHost* host_;
    std::uint32_t eyeW_ = 0, eyeH_ = 0, focusW_ = 0, focusH_ = 0;
    double shareX_ = 0.25, shareY_ = 0.25;
    float edges_[2][4] = {}, gaze_[2][2] = {};
    bool on_ = false, ended_ = false;
    Ptr<ID3D11Device> waiting_;

    Ptr<ID3D11Device> device_;
    Ptr<ID3D11DeviceContext> own_;  // deferred: the game's state comes back after each run
    Ptr<ID3D11VertexShader> vs_, coverVs_;
    Ptr<ID3D11DepthStencilState> nearest_;
    SqvfrFocusArea area_ = {};
    int areaMargin_ = 0;
    bool areaOn_ = false;
    float visible_[4] = {0, 0, 1, 1};
    Cover cover_[2];                     // by view
    Ptr<ID3D11DepthStencilView> cleared_;  // the depth cleared since the last cover, and whose view it is
    Ptr<ID3D11Resource> clearedOf_;
    Ptr<ID3D11PixelShader> resolvePs_, maskPs_;
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11RasterizerState> plain_;
    Ptr<ID3D11Buffer> pixelRemap_, constants_;
    Ptr<ID3D11ComputeShader> cameraCs_;
    Ptr<ID3D11Buffer> cameraOut_, camera_, screen_, move_;  // the focus view's inverse projection for the shadow pass
    Ptr<ID3D11UnorderedAccessView> cameraStore_;
    Target focusHdr_[2], eyeHdr_[2], focusFinal_;
    Target atlas_;

    bool room_ = false;           // the bound targets are widened ones
    bool newPass_ = false;        // no draw since the last bind
    bool remapBound_ = false;
    Ptr<ID3D11Resource> bound_;   // the bound first colour target
    Ptr<ID3D11Resource> depth_;   // the bound depth, when it is a widened one
    Ptr<ID3D11Resource> depthOf_; // whose view the next is
    Ptr<ID3D11ShaderResourceView> depthView_;
    Mask masks_[kMasks];
    FocusTone tone_;
    GazeDepth look_;
    Ptr<ID3D11Resource> sceneDepth_;  // the depth the left eye is drawn with
    float aim_[2] = {}, aimed_[2] = {};
    bool aimValid_ = false;
    int layer_ = 0;                             // depth clears since the left eye began
    bool cameraDue_ = false, looked_ = false;   // nothing drawn in this layer yet; its depth already read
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
    std::unordered_map<ID3D11PixelShader*, PixelShader> pixelShaders_;
    Stats stats_;
    std::string miss_;
};

}  // namespace dr2
