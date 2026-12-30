// How far away the player looks, for the core's convergence. The game draws the world, clears the depth and draws the
// car's inside over it: the scene's depth at the end holds the car alone. So the depth round the gaze is read from both,
// each through its own projection, into a small texture of the mod's, the nearer kept; the core's reader takes it there.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "mod.hpp"

namespace dr2 {

class GazeDepth {
public:
    bool attach(const SqvfrHost* host, ID3D11Device* device, std::string& error);
    void detach();
    // The camera of the layer being drawn: what the game has bound for its vertex shaders, kept for read().
    void camera(ID3D11DeviceContext* c);
    // Records on `own` the read of `depth` (multisampled) round the eye pixel (x, y) of an eye `w` x `h`; `first`: what
    // earlier layers held is dropped.
    void read(ID3D11DeviceContext* own, ID3D11ShaderResourceView* depth, int x, int y, int w, int h, bool first);
    // Once a frame after the last read went to the device, on the drawing thread: hands it to the core.
    void finish(ID3D11DeviceContext* c, float tanX, float tanY);
    double metres() const { return metres_; }  // any thread; 0: not known

    // A layer as the last look at it showed (a frame or more old): depth = a + b / distance.
    struct Layer {
        float a = 0, b = 0, metres = 0;  // 0 metres: nothing there (the sky, or past the car's edge)
        float known = 0;                 // 1: the game's camera was understood, 0: the usual one assumed
        float scale = 0, unused[3] = {};
    };
    Layer world, car;
    unsigned looks = 0, onCar = 0, refused = 0;  // looks taken, those where the car was the nearer; requests refused

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device_;
    Ptr<ID3D11ComputeShader> shader_;
    Ptr<ID3D11Buffer> camera_, constants_, info_, infoRead_;
    Ptr<ID3D11UnorderedAccessView> infoStore_, store_;
    Ptr<ID3D11Texture2D> near_;
    UINT cameraSize_ = 0;
    bool any_ = false, pending_ = false;
    sqvfr::Fixation fixation_;
    std::atomic<double> metres_{0};
};

}  // namespace dr2
