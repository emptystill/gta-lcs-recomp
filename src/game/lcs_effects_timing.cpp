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
#include "game/lcs_effects_timing.h"

#include "game/vcs_framerate.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lcs::effects
{
    namespace
    {
        constexpr uint32_t kRand = 0x0034FCE0u;
        constexpr uint32_t kRainRoll = 0x00326B28u;     // RenderRainStreaks' start roll: (rand & 0xF00) == 0 starts one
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

        PS2_GUEST_CC void randHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == kRainRoll && active() && !tick(rdram))
            {
                SET_GPR_U64(ctx, 2, 0xF00); // & 0xF00 != 0: no streak starts (the seed is left alone)
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            g_rand(rdram, ctx, runtime);
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("LCS_EFFECTS_TIMING"); e && e[0] == '0')
            g_on = false;
        g_rand = runtime.lookupFunction(kRand);
        if (!g_rand)
        {
            std::fprintf(stderr, "[effects] rand 0x%x not found: the rain's roll stays per frame\n", kRand);
            return;
        }
        runtime.replaceFunction(kRand, &randHook);
    }
}
