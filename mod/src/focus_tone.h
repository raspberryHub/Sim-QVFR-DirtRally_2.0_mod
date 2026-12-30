// The focus view as the game would have finished it. The game's exposure, tone curve and grading are learned from the
// eye, which exists before and after them: one curve a colour channel over the whole box, and what the curve doesn't
// hold (glow, haze, the lens) as a blurred correction. No single eye pixel shows in the focus view: tying each focus
// pixel to the eye's coarse one there made glowing blots in leaves.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <string>

namespace dr2 {

class FocusTone {
public:
    struct In {
        ID3D11ShaderResourceView *focus, *before, *after;  // scene-linear focus view, the eye's kept part, the finished eyes
        ID3D11RenderTargetView* target;
        float box[4];              // the focus box in eye pixels: x, y, width, height
        int focusW, focusH;
        int cropX, cropY, cropW, cropH;  // the kept part in eye pixels, at the corner of `before`
        int afterX;                      // where the eye starts in `after`
    };
    bool attach(ID3D11Device* device, unsigned eyeW, unsigned eyeH, std::string& error);
    void detach();
    void forget() { primed_[0] = primed_[1] = false; }  // the next frame isn't the last one's follower
    // Recorded on `c` (a deferred context of the mod's). `eye` 0 or 1: whose curve is carried from frame to frame.
    void compose(ID3D11DeviceContext* c, const In& in, int eye);

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Grid {
        Ptr<ID3D11Texture2D> texture;
        Ptr<ID3D11UnorderedAccessView> store;
        Ptr<ID3D11ShaderResourceView> view;
    };
    Ptr<ID3D11ComputeShader> count_, solve_, rest_, blur_;
    Ptr<ID3D11VertexShader> vs_;
    Ptr<ID3D11PixelShader> ps_;
    Ptr<ID3D11Buffer> constants_, sums_, curve_[2];
    Ptr<ID3D11UnorderedAccessView> sumsStore_, curveStore_[2];
    Ptr<ID3D11ShaderResourceView> curveView_[2];
    Ptr<ID3D11SamplerState> linear_;
    Ptr<ID3D11RasterizerState> raster_;
    Grid grid_[2];
    int cell_ = 4;
    bool primed_[2] = {};
};

}  // namespace dr2
