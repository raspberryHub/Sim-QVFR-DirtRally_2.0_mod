// DiRT Rally 2.0 for Sim-QVFR (SPDX-License-Identifier: MIT). Built on the Sim-QVFR mod SDK.
//
// Quad View and the view crop. The core narrows the view and offers the game a smaller image for each eye.
// With Quad View the game's multisampled targets are made wider (room.h), every draw into them is repeated there zoomed
// to the focus box, and the core composes the four views (quad_view.h).
// Beside it the analysis, off unless the player turns it on: the mod watches the game's D3D11 calls through the core's
// hooks and writes single frames to
// dr2-census-<start>.txt beside the session log.
// It works at the D3D11 level only: no code or memory of the game is read or changed.
#include <windows.h>
#include <bcrypt.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "capture_schedule.h"
#include "census.h"
#include "compute_names.h"
#include "eye_size.h"
#include "gpu_clock.h"
#include "mod.hpp"
#include "mod_multi_view.hpp"
#include "mod_status.hpp"
#include "quad_view.h"
#include "room.h"

namespace {

constexpr const char* kGameId = "dr2";
constexpr const char* kKnownExe = "c119f509fc315d8168aa7aaa5d0a1ee8e3570c7220bd6cbb2d337d6725d73442";

sqvfr::Status status;

std::string exe_sha256() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return "?";
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        static unsigned char buffer[1 << 16];
        DWORD read = 0;
        while (ReadFile(file, buffer, sizeof buffer, &read, nullptr) && read)
            BCryptHashData(hash, buffer, read, 0);
        BCryptFinishHash(hash, digest, sizeof digest, 0);
    }
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    char hex[65] = {};
    for (int i = 0; i < 32; ++i)
        std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    return hex;
}

class Dr2Mod final : public sqvfr::Mod {
public:
    static Dr2Mod* self;  // the observers are plain functions

    explicit Dr2Mod(const SqvfrHost* host) : host_(host), room_(host), quad_(host) {
        on_ = sqvfr::setting_on(host, "census", false);
        quad_.fineMasks = sqvfr::setting_on(host, "fine_shadows", true);
        dump_ = sqvfr::setting_on(host, "dump_shaders", false);
        mode_ = dr2::parse_mode(sqvfr::setting_choice(host, "mode", "quad"));
        schedule_.everyMs = static_cast<std::uint64_t>(sqvfr::setting_int(host, "census_every", 15)) * 1000;
    }

    // One image per eye, the focus views to be the mod's own: the core offers the game the outer view alone.
    int32_t has_qvfr() override { return qvfr() ? 1 : 0; }
    int32_t qvfr_composable() override { return 0; }
    int32_t qvfr_compose_d3d11() override { return qvfr() ? 1 : 0; }
    int32_t qvfr_separate_views() override { return 1; }
    int32_t qvfr_focus_own_targets() override { return 1; }
    int32_t qvfr_live_resolution() override { return 0; }  // the game makes its targets once
    double qvfr_offer_scale(const SqvfrLayout& l) override { return dr2::offer_scale(mode_, l.outer); }
    // OpenComposite may destroy a swapchain on another thread than the one that ends the frames.
    int32_t defer_swapchain_destroy() override { return 1; }
    int32_t wants_gaze() override { return 0; }
    // The overlay without QVFR too, so the two can be compared.
    int32_t shows_overlay() override { return qvfr() ? 0 : 1; }
    int32_t observes_d3d11() override { return hooks() ? 1 : 0; }

    void instance_created(const wchar_t* ini, const wchar_t*) override {
        const std::string sha = exe_sha256();
        log("dr2: 0.9.6, mode %s; game exe %s (%s)", mode_name(), sha.c_str(),
            sha == kKnownExe ? "known build" : "unknown build");
        status.set("state", "Started, waiting for the game's picture");
        if (!hooks())
            return;
        if (on_ && dump_) {  // before the core's own hooks, on a device they have not touched
            std::wstring logs = host_->log_dir();
            while (!logs.empty() && (logs.back() == L'\\' || logs.back() == L'/'))
                logs.pop_back();
            for (const wchar_t* sub : {L"\\captures", L"\\captures\\shaders"})
                CreateDirectoryW((logs + sub).c_str(), nullptr);
            log("dr2: naming the compute shaders: %s", dr2::ComputeNames::install(logs + L"\\captures\\shaders").c_str());
        }
        host_->multi_view_shaders_option(SQVFR_MVS_KEEP_DEVICE_HOOKS, 1);
        host_->multi_view_shaders_option(SQVFR_MVS_ADOPT_EXISTING_DEVICE, 1);
        host_->multi_view_shaders_option(SQVFR_MVS_PIXEL_POSITION_TWINS, 1);
        host_->multi_view_shaders_option(SQVFR_MVS_MARK_SEEN, 1);
        if (on_ && dump_)
            host_->multi_view_shaders_option(SQVFR_MVS_DUMP_SHADERS, 1);
        shaders_ = host_->multi_view_shaders_install(ini, 1, 1) != 0;
        log("dr2: shader service %s", shaders_ ? "on" : "unavailable (shaders stay unnamed)");
    }

    // Nothing here depends on the game's build: the crop works through the size and the view the game is given.
    bool qvfr_start(const SqvfrQvfrStart& start) override {
        const SqvfrLayout& l = *start.layout;
        layout_ = l;
        quad_.box(start.focusFraction, start.focusFractionY);
        log("dr2: QVFR start: outer %.3f, crop keeps %.3f x %.3f of the eye, offered at %.3f of the outer size", l.outer,
            l.cropWidth, l.cropHeight, dr2::offer_scale(mode_, l.outer));
        return true;
    }
    void qvfr_note_views(const SqvfrView* v, uint32_t n) override {
        if (n < 2)
            return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (int e = 0; e < 2; ++e) {
                const float t[4] = {std::tan(v[e].fov[0]), std::tan(v[e].fov[1]), std::tan(v[e].fov[2]), std::tan(v[e].fov[3])};
                quad_.eye_edges(e, t);
            }
        }
        float now[8];
        std::memcpy(now, v[0].fov, sizeof v[0].fov);
        std::memcpy(now + 4, v[1].fov, sizeof v[1].fov);
        bool same = true;
        for (int i = 0; i < 8; ++i)
            same = same && now[i] - fov_[i] < 1e-3f && fov_[i] - now[i] < 1e-3f;
        if (same || fovLogs_ >= 20)
            return;
        ++fovLogs_;
        std::memcpy(fov_, now, sizeof fov_);
        log("dr2: view given to the game (left/right/up/down, rad): %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f", now[0], now[1],
            now[2], now[3], now[4], now[5], now[6], now[7]);
    }
    void qvfr_set_gaze(const float (&tan)[2][2], const int32_t (&valid)[2], bool) override {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int e = 0; e < 2; ++e)
            quad_.gaze(e, valid[e] ? tan[e][0] : 0, valid[e] ? tan[e][1] : 0);
    }
    void qvfr_set_fixation_aim(const float (&tan)[2], bool valid) override {
        std::lock_guard<std::mutex> lock(mutex_);
        quad_.aim(tan[0], tan[1], valid);
    }
    double qvfr_fixation_m() override { return quad() ? quad_.fixation_metres() : 0; }
    void qvfr_set_live(double x, double y, double, bool) override {
        std::lock_guard<std::mutex> lock(mutex_);
        quad_.box(x, y);
    }
    void qvfr_set_focus_mask(bool on, const SqvfrFocusArea& area, int32_t margin) override {
        log("dr2: focus mask %s, %d points, corners %.0f%%, margin %d", on ? "on" : "off", area.points, 100.0 * area.radius, margin);
        std::lock_guard<std::mutex> lock(mutex_);
        quad_.shape(on, area, margin);
    }
    void qvfr_set_focus_visible(const float (&visible)[4]) override {
        std::lock_guard<std::mutex> lock(mutex_);
        quad_.shape_visible(visible);
    }
    bool qvfr_take_frame(SqvfrViews4Frame& f) override { return qvfr_latest_frame(f); }
    bool qvfr_latest_frame(SqvfrViews4Frame& f) override {
        std::lock_guard<std::mutex> lock(mutex_);
        return quad() && quad_.record(f);
    }
    // Null, and the core submits the game's eyes as they are: menus, and the modes without focus views.
    void* qvfr_views_atlas_rects(void* const (&eyes)[2], const int32_t (&rects)[2][4], float (&uv)[4][4]) override {
        std::int32_t now[8] = {};
        for (int e = 0; e < 2; ++e) {
            if (!eyes[e])
                return nullptr;
            D3D11_TEXTURE2D_DESC d;
            static_cast<ID3D11Texture2D*>(eyes[e])->GetDesc(&d);
            now[4 * e] = static_cast<std::int32_t>(d.Width);
            now[4 * e + 1] = static_cast<std::int32_t>(d.Height);
            now[4 * e + 2] = rects[e][2];
            now[4 * e + 3] = rects[e][3];
        }
        if (std::memcmp(now, eye_, sizeof eye_) != 0 && eyeLogs_ < 20) {
            ++eyeLogs_;
            std::memcpy(eye_, now, sizeof eye_);
            log("dr2: eyes submitted: %d x %d (shown %d x %d) | %d x %d (shown %d x %d)", now[0], now[1], now[2], now[3], now[4],
                now[5], now[6], now[7]);
        }
        if (!quad())
            return nullptr;
        std::lock_guard<std::mutex> lock(mutex_);
        // The immediate context belongs to the thread that draws.
        return context_ && drawThread_ == GetCurrentThreadId() ? quad_.atlas(context_.Get(), eyes, uv) : nullptr;
    }

    void views_offered(uint32_t w, uint32_t h) override {
        log("dr2: each eye offered %u x %u", w, h);
        if (!quad() || (w == offered_[0] && h == offered_[1]))
            return;
        offered_[0] = w;
        offered_[1] = h;
        // The game's targets come later, at this size: the rule stands before them.
        const double s = dr2::offer_scale(mode_, layout_.outer) * layout_.outer;
        const dr2::RoomSize size =
            dr2::room_size(w, h, s * layout_.cropWidth, s * layout_.cropHeight, layout_.focus, layout_.focusHeight);
        SqvfrTextureWidenRule rule = sqvfr::sized<SqvfrTextureWidenRule>();
        rule.minSamples = 2;
        rule.width = w;
        rule.height = h;
        rule.bindAny = D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL;
        rule.extraWidth = size.extraWidth;
        rule.extraHeight = size.extraHeight;
        rule.reportAskedDesc = 1;
        quad_.sizes(w, h, size.focusWidth, size.focusHeight);
        const bool taken = size.extraWidth && sqvfr::texture_widen(host_, &rule);
        log("dr2: room for a focus view of %u x %u: %u wider, %u taller: %s", size.focusWidth, size.focusHeight, size.extraWidth,
            size.extraHeight, taken ? "asked" : "refused, the targets stay as they are");
    }

    // OpenComposite makes a first session on a device of its own, then one on the game's.
    void d3d11_session(void* device) override {
        if (!hooks() && device)  // the core does the rest of these modes: nothing here to watch or to time
            status.set("state", (std::string(mode_name()) + ": active").c_str());
        if (!hooks() || hooked_ || !device)
            return;
        auto* d = static_cast<ID3D11Device*>(device);
        if (shaders_)
            host_->multi_view_shaders_device(device);
        SqvfrNvapiSupport nv = sqvfr::sized<SqvfrNvapiSupport>();
        host_->nvapi_query(device, &nv);
        log("dr2: session on device %p, feature level %x, multi-view backend %d, session device seen as %llu", device,
            static_cast<unsigned>(d->GetFeatureLevel()), shaders_ ? host_->multi_view_shaders_backend() : -1,
            count(SQVFR_MVS_COUNT_SESSION_DEVICE));

        Microsoft::WRL::ComPtr<ID3D11DeviceContext> c;
        d->GetImmediateContext(&c);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            gpu_.reset();
            room_.reset();
            if (quad())
                quad_.session(d);
            census_ = dr2::Census();
            draws_ = 0;
            context_ = c;
        }
        SqvfrD3D11Observers o = sqvfr::sized<SqvfrD3D11Observers>();
        o.targets = [](void* ctx, uint32_t n, void* const* rtvs, void* dsv) {
            self->observe(ctx, [&](auto* x) { self->census_.targets(x, n, rtvs, dsv, false);
                if (self->quad())
                    self->quad_.targets(n, rtvs, dsv);
            });
        };
        o.other_targets = [](void* ctx, uint32_t, void* const*, void*) { self->note_other_context(ctx); };
        o.draw_call_after = [](void* ctx, const SqvfrDrawCall* k) {
            self->observe(ctx, [&](auto* x) {
                ++self->draws_;
                self->census_.draw(x, *k);
                if (self->quad())
                    self->quad_.draw(x, *k);
            });
        };
        o.execute = [](void* ctx, void*) {
            self->observe(ctx, [&](auto*) {
                ++self->executes_;
                self->census_.execute();
            });
        };
        o.resolve = [](void* ctx, void* dst, uint32_t ds, void* src, uint32_t, uint32_t f) {
            self->observe(ctx, [&](auto*) { self->census_.resolve(dst, ds, src, f); });
        };
        if (quad())
            o.resolve_replace = [](void* ctx, void* dst, uint32_t ds, void* src, uint32_t ss, uint32_t f) -> int32_t {
                bool done = false;
                self->observe(ctx, [&](auto* x) { self->quad_.resolving(x, src); done = self->room_.resolve(x, dst, ds, src, ss, f); });
                return done ? 1 : 0;
            };
        o.dispatch = [](void* ctx, uint32_t x, uint32_t y, uint32_t z) {
            self->observe(ctx, [&](auto* k) { self->census_.dispatch(k, x, y, z); });
        };
        if (quad())
            o.dispatch_after = [](void* ctx) { self->observe(ctx, [&](auto* x) { self->quad_.dispatched(x); }); };
        o.clear_target = [](void* ctx, void* v, const float color[4]) {
            self->observe(ctx, [&](auto*) { self->census_.clear(v, false, color[0]); });
        };
        o.clear_depth = [](void* ctx, void* v, uint32_t flags, float z, uint32_t) {
            self->observe(ctx, [&](auto* x) {
                self->census_.clear(v, true, z);
                if (self->quad())
                    self->quad_.clearing(x, v, flags);
            });
        };
        o.copy_after = [](void* ctx, const SqvfrCopyCall* k, int32_t) {
            self->observe(ctx, [&](auto* x) {
                self->census_.copy(*k);
                if (self->quad())
                    self->quad_.copied(x, k->dst, k->src);
                SqvfrTextureWidened w;
                if (self->quad() && sqvfr::texture_widened(self->host_, k->dst, w) !=
                                        sqvfr::texture_widened(self->host_, k->src, w))
                    ++self->badCopies_;
            });
        };
        uint32_t wanted = 0;
        for (int e : {SQVFR_D3D11_OM_SET_RENDER_TARGETS, SQVFR_D3D11_OM_SET_RENDER_TARGETS_AND_UAVS, SQVFR_D3D11_DRAW_INDEXED,
                      SQVFR_D3D11_DRAW, SQVFR_D3D11_DRAW_INDEXED_INSTANCED, SQVFR_D3D11_DRAW_INSTANCED,
                      SQVFR_D3D11_DRAW_INDEXED_INSTANCED_INDIRECT, SQVFR_D3D11_DRAW_INSTANCED_INDIRECT, SQVFR_D3D11_DRAW_AUTO,
                      SQVFR_D3D11_EXECUTE_COMMAND_LIST, SQVFR_D3D11_RESOLVE_SUBRESOURCE, SQVFR_D3D11_DISPATCH,
                      SQVFR_D3D11_DISPATCH_INDIRECT, SQVFR_D3D11_CLEAR_RENDER_TARGET_VIEW,
                      SQVFR_D3D11_CLEAR_DEPTH_STENCIL_VIEW, SQVFR_D3D11_COPY_RESOURCE, SQVFR_D3D11_COPY_SUBRESOURCE_REGION})
            wanted |= 1u << e;
        hooked_ = host_->d3d11_hooks_install(c.Get(), wanted, &o) != 0;
        log("dr2: D3D11 hooks %s", hooked_ ? "on" : "unavailable: no analysis and no timings");
        if (!hooked_)
            status.set("state", quad() ? "Quad View unavailable: no D3D11 hooks (see the log)" : "Analysis unavailable: no D3D11 hooks (see the log)");
    }

    void frame_end() override {
        if (shaders_)
            host_->multi_view_shaders_frame_end();
        if (!hooked_)
            return;
        if (quad())
            burst_key();
        std::string text;
        bool logNow = false;
        double mean = 0, worst = 0, fps = 0;
        int timed = 0, captures = 0;
        std::uint64_t frame = 0;
        std::uint32_t draws = 0, executes = 0;
        const ULONGLONG now = GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            frame = ++frames_;
            draws = draws_;
            executes = executes_;
            // The immediate context belongs to the thread that draws: the timer is closed only when that is this one.
            if (drawThread_ == GetCurrentThreadId() && context_) {
                host_->d3d11_hooks_bypass(1);
                gpu_.end(context_.Get());
                host_->d3d11_hooks_bypass(0);
            } else if (drawThread_) {
                ++otherThread_;
            }
            quad_.frame_end();
            text = census_.finish();
            if (on_ && schedule_.next(now, draws_))
                census_.begin(frame + 1);
            captures = schedule_.total();
            draws_ = executes_ = 0;
            if (now - lastLog_ >= 10000) {
                logNow = lastLog_ != 0;
                fps = logNow ? 1000.0 * static_cast<double>(frame - lastFrames_) / static_cast<double>(now - lastLog_) : 0;
                timed = gpu_.take(mean, worst);
                lastLog_ = now;
                lastFrames_ = frame;
            }
        }
        host_->d3d11_hooks_rescan();
        if (!text.empty())
            write(text);
        if (logNow) {
            SqvfrGpuLoad load = sqvfr::sized<SqvfrGpuLoad>();
            host_->gpu_load_latest(&load);
            log("dr2: frame %llu, %.1f fps, GPU %.2f ms (max %.2f, %d timed), GPU load %.0f%%, last frame %u draws %u command "
                "lists, frames ended on another thread %llu, %d captures; shaders seen vs %llu ps %llu, dumped %llu",
                static_cast<unsigned long long>(frame), fps, mean, worst, timed, load.valid ? load.busy : -1.0, draws, executes,
                static_cast<unsigned long long>(otherThread_), captures, count(SQVFR_MVS_COUNT_SESSION_VERTEX_SHADERS),
                count(SQVFR_MVS_COUNT_SESSION_PIXEL_SHADERS), count(SQVFR_MVS_COUNT_SHADERS_DUMPED));
            if (quad())
                log("dr2: room: %llu textures widened (%.0f MB more), %llu resolves done for the game (%llu failed), %llu copies "
                    "between widened and unwidened textures",
                    count(SQVFR_MVS_COUNT_TEXTURES_WIDENED),
                    static_cast<double>(count(SQVFR_MVS_COUNT_WIDENED_EXTRA_BYTES)) / 1048576.0,
                    static_cast<unsigned long long>(room_.resolves), static_cast<unsigned long long>(room_.failed),
                    static_cast<unsigned long long>(badCopies_));
            if (quad()) {
                dr2::QuadView::Stats q;
                std::string miss, error;
                double sharpX = 0, sharpY = 0, saved = 0;
                dr2::GazeDepth::Layer world, car;
                unsigned looks = 0, onCar = 0, refused = 0;
                std::string lookError;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    q = quad_.take_stats();
                    miss = quad_.last_miss();
                    error = quad_.error;
                    quad_.sharpness(sharpX, sharpY);
                    saved = quad_.shape_saved();
                    dr2::GazeDepth& look = quad_.look();
                    world = look.world;
                    car = look.car;
                    looks = look.looks;
                    onCar = look.onCar;
                    refused = look.refused;
                    look.looks = look.onCar = look.refused = 0;
                    lookError = quad_.lookError;
                }
                const double n = q.frames ? static_cast<double>(q.frames) : 1.0;
                log("dr2: focus views: %llu of %llu frames composed, per frame %.0f draws repeated (%.0f with fine shadows, %.0f skipped, %.2f ms CPU), "
                    "%.2f scene ends; focus view at %.0f%% x %.0f%% of the native eye's density; last miss: %s%s%s",
                    static_cast<unsigned long long>(q.composed), static_cast<unsigned long long>(q.frames),
                    static_cast<double>(q.redraws) / n, static_cast<double>(q.masked) / n, static_cast<double>(q.skipped) / n, q.redrawMs / n,
                    static_cast<double>(q.captures) / n, 100 * sharpX * layout_.outer, 100 * sharpY * layout_.outer,
                    miss.empty() ? "none" : miss.c_str(), error.empty() ? "" : "; off: ",
                    error.c_str());
                log("dr2: focus mask: %.1f%% of the focus view left out, drawn %.2f times a frame", 100 * saved, static_cast<double>(q.covers) / n);
                log("dr2: gaze depth: %.2f m; %u looks, %u on the car's inside, %u refused; world %.2f m (near %.3f, camera %s, scale %.3f), "
                    "car %.2f m (near %.3f, camera %s, scale %.3f)%s%s",
                    quad_.fixation_metres(), looks, onCar, refused, world.metres, -world.b, world.known > 0 ? "read" : "assumed",
                    world.scale, car.metres, -car.b, car.known > 0 ? "read" : "assumed", car.scale,
                    lookError.empty() ? "" : "; off: ", lookError.c_str());
                if (dump_)
                    log("dr2: compute shaders: %u named, %u new files", dr2::ComputeNames::seen.load(), dr2::ComputeNames::written.load());
                log("dr2: fine shadows %s: %u pixel shaders met, %u named, %u of the list; %.2f shadow passes of its own a frame; last mask not made: %s",
                    quad_.fineMasks ? "on" : "off", quad_.shadersMet, quad_.shadersNamed, quad_.shadersListed,
                    static_cast<double>(q.shadows) / n,
                    quad_.maskMiss.empty() ? "none" : quad_.maskMiss.c_str());
            }
            char s[160];
            if (on_)
                std::snprintf(s, sizeof s, "%s: %.0f fps, %d frames recorded", mode_name(), fps, captures);
            else
                std::snprintf(s, sizeof s, "%s: %.0f fps", mode_name(), fps);
            status.set("state", s);
        }
    }

    void session_destroyed() override {
        if (hooked_)
            host_->d3d11_hooks_uninstall();
        hooked_ = false;
        std::lock_guard<std::mutex> lock(mutex_);
        gpu_.reset();
        room_.reset();
        quad_.detach();
        census_ = dr2::Census();
        context_.Reset();
        drawThread_ = 0;
    }

private:
    bool qvfr() const { return mode_ != dr2::Mode::analysis; }
    bool quad() const { return mode_ == dr2::Mode::quad; }
    bool hooks() const { return on_ || quad(); }
    const char* mode_name() const {
        return mode_ == dr2::Mode::quad ? "Quad View" : mode_ == dr2::Mode::crop ? "View crop" : mode_ == dr2::Mode::periphery ? "Periphery only" : "Original";
    }
    template <class F> void observe(void* ctx, F&& f) {
        auto* c = static_cast<ID3D11DeviceContext*>(ctx);
        std::lock_guard<std::mutex> lock(mutex_);
        drawThread_ = GetCurrentThreadId();
        gpu_.begin(c);
        f(c);
    }
    // Ctrl+Alt+B, on the thread of xrEndFrame.
    void burst_key() {
        const auto down = [](int k) { return (GetAsyncKeyState(k) & 0x8000) != 0; };
        const bool now = down(VK_CONTROL) && down(VK_MENU) && down('B');
        const bool pressed = now && !burstKey_;
        burstKey_ = now;
        std::lock_guard<std::mutex> lock(mutex_);
        if (quad_.burstDone) {
            quad_.burstDone = false;
            log("dr2: burst written: %d of %d pictures", quad_.burst.written, quad_.burst.asked);
            MessageBeep(MB_ICONASTERISK);
        }
        if (!pressed || quad_.burst.wanted())
            return;
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t name[64];
        swprintf_s(name, L"\\burst-%02u%02u-%02u%02u%02u", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        const std::wstring captures = std::wstring(host_->log_dir()) + L"\\captures";
        CreateDirectoryW(captures.c_str(), nullptr);
        CreateDirectoryW((captures + name).c_str(), nullptr);
        quad_.burst.start(6, captures + name + L"\\");
        log("dr2: burst asked");
        MessageBeep(MB_OK);
    }
    void note_other_context(void* ctx) {
        if (otherContexts_++ < 4)
            log("dr2: targets bound on another immediate context %p", ctx);
    }
    void write(const std::string& text) {
        if (file_.empty()) {
            SYSTEMTIME t;
            GetLocalTime(&t);
            wchar_t name[64];
            swprintf_s(name, L"\\dr2-census-%02u%02u-%02u%02u%02u.txt", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            file_ = std::wstring(host_->log_dir()) + name;
        }
        FILE* f = nullptr;
        if (_wfopen_s(&f, file_.c_str(), L"ab") || !f) {
            log("dr2: the analysis file can't be written");
            return;
        }
        std::fwrite(text.data(), 1, text.size(), f);
        std::fputs("\n========\n", f);
        std::fclose(f);
        log("dr2: frame recorded (%zu bytes)", text.size());
    }
    unsigned long long count(int32_t what) const { return host_->multi_view_shaders_count(what); }
    template <class... A> void log(const char* format, A... args) const {
        char line[512];
        std::snprintf(line, sizeof line, format, args...);
        host_->log(SQVFR_LOG_INFO, line);
    }

    const SqvfrHost* host_;
    dr2::Mode mode_ = dr2::Mode::quad;
    dr2::Room room_;
    dr2::QuadView quad_;
    SqvfrLayout layout_ = {};
    std::uint32_t offered_[2] = {};
    std::uint64_t badCopies_ = 0;
    float fov_[8] = {};         // the thread of xrLocateViews
    std::int32_t eye_[8] = {};  // the thread of xrEndFrame
    int fovLogs_ = 0, eyeLogs_ = 0;
    bool on_ = false, dump_ = false, shaders_ = false;
    std::atomic<bool> hooked_{false};
    std::mutex mutex_;  // the observers (the drawing thread) and frame_end (the thread of xrEndFrame)
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    dr2::Census census_;
    dr2::GpuClock gpu_;
    dr2::CaptureSchedule schedule_;
    bool burstKey_ = false;
    DWORD drawThread_ = 0;
    std::uint64_t frames_ = 0, lastFrames_ = 0, otherThread_ = 0;
    std::uint32_t draws_ = 0, executes_ = 0;
    std::atomic<int> otherContexts_{0};
    ULONGLONG lastLog_ = 0;
    std::wstring file_;
};

Dr2Mod* Dr2Mod::self = nullptr;

}  // namespace

extern "C" __declspec(dllexport) const SqvfrMod* sqvfr_mod_entry(const SqvfrHost* host) {
    if (!host || host->abi != SQVFR_ABI_VERSION || !host->gameId || std::strcmp(host->gameId, kGameId) != 0)
        return nullptr;
    static Dr2Mod mod(host);
    Dr2Mod::self = &mod;
    static const SqvfrMod table = sqvfr::mod_table(mod, kGameId);
    return &table;
}
