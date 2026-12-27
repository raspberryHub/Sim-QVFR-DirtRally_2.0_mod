// Records how the game builds single frames: passes with their targets, viewports, draws, shaders and inputs, and the
// copies, resolves and dispatches between them. It only reads state; nothing of the game's drawing is changed.
#pragma once
#include <d3d11.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>

#include "mod_api.h"

namespace dr2 {

class Census {
public:
    void begin(std::uint64_t frame);
    // The recorded frame's text; empty when none was recorded.
    std::string finish();
    bool recording() const { return on_; }

    void targets(ID3D11DeviceContext* c, std::uint32_t n, void* const* rtvs, void* dsv, bool uavs);
    void draw(ID3D11DeviceContext* c, const SqvfrDrawCall& d);
    void resolve(void* dst, std::uint32_t dstSub, void* src, std::uint32_t format);
    void copy(const SqvfrCopyCall& call);
    void dispatch(ID3D11DeviceContext* c, std::uint32_t x, std::uint32_t y, std::uint32_t z);
    void clear(void* view, bool depth, float value);
    void execute();

private:
    struct ShaderUse {
        std::string note;
        unsigned draws = 0;
    };
    std::string texture(void* resource);
    std::string view_texture(void* view);
    void constants(ID3D11DeviceContext* c);
    std::string inputs(ID3D11DeviceContext* c, bool compute);
    std::string vertex_shader(ID3D11DeviceContext* c, std::string& note);
    std::string pixel_shader(ID3D11DeviceContext* c, std::string& note);
    void open_pass(ID3D11DeviceContext* c);
    void close_pass();
    void line(const char* format, ...);

    bool on_ = false;
    std::string text_;
    std::uint64_t frame_ = 0;
    unsigned pass_ = 0;

    bool passOpen_ = false;  // a pass is described at its first draw: binds without draws are skipped
    unsigned passDraws_ = 0, passInstanced_ = 0, passIndirect_ = 0, passFull_ = 0, passLines_ = 0;
    std::uint64_t passVertices_ = 0;
    std::set<std::string> viewports_, inputs_;
    std::map<std::string, unsigned> passVs_, passPs_;
    std::set<unsigned> vsSlots_, psSlots_;

    std::map<std::string, ShaderUse> vs_, ps_;
    std::unordered_map<void*, int> ids_;
    std::map<int, std::string> described_;
};

}  // namespace dr2
