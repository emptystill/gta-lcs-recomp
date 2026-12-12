// Liberty City Stories: effects that roll a chance every frame, held to the PS2's 30 rolls a second (docs/LCS.md "Rain
// above 30 fps").
//
// The falling rain (CWeather::RenderRainStreaks 0x326680, the same code as VCS's 0x3E52C8 - xmatch misses it on
// relocations, found by its `(rand & 0xF00) == 0`): 35 slots of 0x1C, each free one starts a streak - a sheet 8 m up that
// falls at 12 m/s and lives 4 s on the ms clock - when `(rand & 0xF00) == 0`, rolled every frame (rand 0x34FCE0, its
// return 0x326B28). At 30 fps the 1-in-16 waits (~0.5 s) spread the slots out; at 120 fps they refill within ~0.1 s of
// each other, so all 35 fall past the camera together and then none for ~3 s: the rain came in bursts and was mostly
// gone (the user's report, 2026-12-12; screenshots at 30 / 120 fps). As VCS's fix (vcs_effects_timing.cpp 13): the roll
// fails between PS2 frames, so the slots get the PS2's 30 rolls a second.
//
// Found with LCS_RAND_LOG (rand's calls a second by return address, 4x at 120 fps = once a frame) and fixed the same way:
// the lightning's start / end rolls (and the thunder's timing from the burst's length), the camera shake's offset, the
// rubbish's pick. Each as in VCS (vcs_effects_timing.cpp 1, 4, 9).
#include "game/lcs_effects_timing.h"

#include "game/vcs_framerate.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <string>
#include <vector>

namespace lcs::effects
{
    namespace
    {
        constexpr uint32_t kRand = 0x0034FCE0u;
        constexpr uint32_t kRainRoll = 0x00326B28u;     // RenderRainStreaks' start roll: (rand & 0xF00) == 0 starts one
        // CWeather::Update 0x324C50 (VCS 0x3E3720): outside a burst `(u16)rand < 200` starts one (start ms 0x3DA1D0,
        // start frame $gp + 0x32D8); in one `(u8)rand < 0x20` ends it, the thunder at ms + (20 - min(frames, 20)) x 150
        constexpr uint32_t kLightningStart = 0x00324EC0u, kLightningEnd = 0x00324E10u, kLightningStartMs = 0x003DA1D0u;
        // the camera's shake (0x28FAC8, VCS's CCamera::Process 0x37ACC8): a new offset from one rand every frame
        constexpr uint32_t kShakeRoll = 0x00291890u;
        // rubbish (0x1F1C60, VCS's CRubbish::Update): `rand & 31` picks one of 32 sheets of 72 bytes at 0x664478; one
        // lying ready (state +0x1C == 1) starts blowing
        constexpr uint32_t kRubbishPick = 0x001F21E0u, kRubbish = 0x00664478u;
        constexpr uint32_t kFrameCounter = 0x003D9B6Cu; // CTimer::m_FrameCounter
        constexpr uint32_t kTimeMs = 0x003D9B70u;       // CTimer::m_snTimeInMilliseconds
        constexpr uint32_t kPs2FrameMs = 33u;           // a PS2 frame (1/30 s, the 1/3 ms left over is within the 0.9)

        PS2Runtime::RecompiledFunction g_rand = nullptr;
        bool g_on = true;
        uint32_t g_lastFrame = ~0u, g_tickMs = 0;
        bool g_tick = true;

        uint32_t rd32(const uint8_t *rdram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, rdram + (a & 0x01FFFFFFu), 4);
            return v;
        }

        bool active() { return g_on && (vcs::timing() == vcs::Timing::Independent || vcs::frameCap() != 30); }

        // this frame is a PS2 frame: 1/30 s of the game clock has passed since the last one (decided once a frame, from
        // the clock, so frames where nothing rolled still count)
        bool tick(const uint8_t *rdram)
        {
            const uint32_t frame = rd32(rdram, kFrameCounter);
            if (frame != g_lastFrame)
            {
                g_lastFrame = frame;
                const uint32_t ms = rd32(rdram, kTimeMs);
                const uint32_t since = ms - g_tickMs;
                g_tick = since >= kPs2FrameMs * 9u / 10u;
                if (g_tick)
                    g_tickMs = since > 4u * kPs2FrameMs ? ms : g_tickMs + kPs2FrameMs; // (a pause or a load: start again)
            }
            return g_tick;
        }

        // LCS_RAND_LOG=1 (investigation): rand's calls a second by return address, every 10 s of game time - the sites
        // whose rate grows with the frame rate roll once a frame
        bool g_log = false;
        std::unordered_map<uint32_t, uint32_t> g_calls;
        uint32_t g_logMs = 0, g_logFrame = 0, g_lightningSeen = 0, g_bursts = 0, g_burstFrames = 0;
        void logCall(const uint8_t *rdram, uint32_t ra)
        {
            ++g_calls[ra];
            if (ra == kLightningEnd) // (once a frame while a burst is on)
                ++g_burstFrames;
            if (const uint32_t start = rd32(rdram, kLightningStartMs); start != g_lightningSeen)
            {
                g_lightningSeen = start;
                ++g_bursts;
            }
            const uint32_t ms = rd32(rdram, kTimeMs), frame = rd32(rdram, kFrameCounter);
            if (!g_logMs || ms < g_logMs)
            {
                g_logMs = ms;
                g_logFrame = frame;
                g_calls.clear();
                return;
            }
            if (ms - g_logMs < 10000u)
                return;
            const double secs = (ms - g_logMs) / 1000.0;
            std::vector<std::pair<uint32_t, uint32_t>> v(g_calls.begin(), g_calls.end());
            std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            std::string line;
            char buf[48];
            for (size_t i = 0; i < v.size() && i < 40; ++i)
            {
                std::snprintf(buf, sizeof(buf), " %x:%.1f", v[i].first, v[i].second / secs);
                line += buf;
            }
            std::fprintf(stderr, "[rand] %.1f s, %.1f frames/s, calls/s by return address:%s\n", secs, (frame - g_logFrame) / secs,
                         line.c_str());
            std::fprintf(stderr, "[rand] lightning: %u bursts, %u frames in bursts (%.1f s)\n", g_bursts, g_burstFrames,
                         g_burstFrames / ((frame - g_logFrame) / secs));
            g_bursts = g_burstFrames = 0;
            g_calls.clear();
            g_logMs = ms;
            g_logFrame = frame;
        }

        // rand itself (0x34FCE0: Park-Miller, the seed at $gp + 0x2288, Schrage's 127773 / 2836): the same numbers
        uint32_t nextRand(uint8_t *rdram, uint32_t gp)
        {
            const uint32_t at = gp + 0x2288u;
            const int32_t seed = static_cast<int32_t>(rd32(rdram, at));
            int32_t t = 16807 * (seed % 127773) - 2836 * (seed / 127773);
            if (t <= 0)
                t += 0x7FFFFFFF;
            std::memcpy(rdram + (at & 0x01FFFFFFu), &t, 4);
            return static_cast<uint32_t>(t);
        }

        // the value the shake roll gave on the last PS2 frame (repeated until the next)
        uint32_t g_shakeHeld = 0;
        bool g_shakeValid = false;

        // The listed sites' rolls, or false for rand as it is. Between PS2 frames: the rain's start and the lightning's
        // start / end fail, the shake keeps its last offset, the rubbish pick names a sheet that is not lying ready.
        bool rolled(uint8_t *rdram, R5900Context *ctx, uint32_t ra, uint32_t &out)
        {
            if (ra != kRainRoll && ra != kLightningStart && ra != kLightningEnd && ra != kShakeRoll && ra != kRubbishPick)
                return false;
            if (!active())
                return false;
            const bool t = tick(rdram);
            const uint32_t gp = GPR_U32(ctx, 28);
            switch (ra)
            {
            case kRainRoll:
                if (t)
                    return false;
                out = 0xF00; // & 0xF00 != 0: no streak starts (the seed is left alone)
                return true;
            case kLightningStart:
                if (t)
                    return false;
                out = 0xFFFF; // >= 200: no burst
                return true;
            case kLightningEnd:
                if (!t)
                {
                    out = 0xFF; // >= 0x20: the burst goes on
                    return true;
                }
                out = nextRand(rdram, gp);
                if ((out & 0xFFu) < 0x20u)
                {
                    // it ends now: the thunder's delay and loudness come from the burst's length in frames (frame counter
                    // - $gp + 0x32D8, at most 20) - make that its length in PS2 frames (its start ms is at 0x3DA1D0)
                    const uint32_t ps2Frames = (rd32(rdram, kTimeMs) - rd32(rdram, kLightningStartMs)) * 3u / 100u;
                    const uint32_t start = rd32(rdram, kFrameCounter) - std::min(ps2Frames, 20u);
                    std::memcpy(rdram + ((gp + 0x32D8u) & 0x01FFFFFFu), &start, 4);
                }
                return true;
            case kShakeRoll:
                if (t || !g_shakeValid)
                {
                    g_shakeHeld = nextRand(rdram, gp);
                    g_shakeValid = true;
                }
                out = g_shakeHeld;
                return true;
            case kRubbishPick:
                if (t)
                    return false;
                for (uint32_t i = 0; i < 32u; ++i) // a sheet whose state (+0x1C) is not 1: none starts blowing
                    if (rdram[(kRubbish + i * 72u + 0x1Cu) & 0x01FFFFFFu] != 1u)
                    {
                        out = i;
                        return true;
                    }
                return false;
            }
            return false;
        }

        PS2_GUEST_CC void randHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (g_log)
                logCall(rdram, ra);
            uint32_t v = 0;
            if (rolled(rdram, ctx, ra, v))
            {
                SET_GPR_U64(ctx, 2, v);
                ctx->pc = ra;
                return;
            }
            g_rand(rdram, ctx, runtime);
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("LCS_EFFECTS_TIMING"); e && e[0] == '0')
            g_on = false;
        g_log = std::getenv("LCS_RAND_LOG") != nullptr;
        g_rand = runtime.lookupFunction(kRand);
        if (!g_rand)
        {
            std::fprintf(stderr, "[effects] rand 0x%x not found: the rain's roll stays per frame\n", kRand);
            return;
        }
        runtime.replaceFunction(kRand, &randHook);
    }
}
