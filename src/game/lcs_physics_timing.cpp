// Liberty City Stories: vehicle physics that acts a fixed amount every frame, put on the game's time step (docs/LCS.md
// "Cars coasting above 30 fps").
//
// CVehicle::ProcessWheel (cars 0x327C40, called 4 times from 0x13B810; bikes 0x3285A8): with the gas pedal under 0.01
// and no brake, the wheel's brake is the handling manager's wheel friction (`*(*0x3D0238 + 4)`, 0.9: GTA3's
// mod_HandlingManager.fWheelFriction) / mass - x 0.6 with mass + 200 for bikes, x 0.1 under 500 kg, x 0.2 for model 169
// (the RC car). It is applied once a frame and never multiplied by the time step, so at 120 fps a car coasted down three
// times as hard: from 30 m/s it stopped in 20 m instead of 52 (measured on the Callahan Bridge, 2026-12-12).
//
// In VCS the constant is in the instructions and needed a patch of the recompiled code (vcs_physics_timing.cpp 2); in
// LCS it is read from RAM, and nothing else reads that field (the other readers of 0x3D0238 index the handling
// records), so the hooks write it scaled - friction x the frame's step / the PS2's (50/30) - before every call. Longer
// frames keep the game's value, as the PS2 did below 30 fps.
#include "game/lcs_physics_timing.h"

#include "game/vcs_framerate.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lcs::physics
{
    namespace
    {
        constexpr uint32_t kProcessWheelCar = 0x00327C40u, kProcessWheelBike = 0x003285A8u;
        constexpr uint32_t kHandlingManager = 0x003D0238u; // -> mod_HandlingManager: +4 the wheel friction
        constexpr uint32_t kTimeStep = 0x003D9B8Cu;        // CTimer::ms_fTimeStep (1.0 = 1/50 s)
        constexpr float kPs2Step = 50.0f / 30.0f;

        PS2Runtime::RecompiledFunction g_origCar = nullptr, g_origBike = nullptr;
        bool g_on = true;
        float g_base = 0.0f, g_written = 0.0f; // the game's friction, and what was last written in its place

        float rdf(const uint8_t *rdram, uint32_t a)
        {
            float v;
            std::memcpy(&v, rdram + (a & 0x01FFFFFFu), 4);
            return v;
        }
        uint32_t rd32(const uint8_t *rdram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, rdram + (a & 0x01FFFFFFu), 4);
            return v;
        }

        void scaleFriction(uint8_t *rdram)
        {
            const uint32_t mgr = rd32(rdram, kHandlingManager);
            if (mgr < 0x00100000u || mgr >= 0x02000000u)
                return;
            const uint32_t at = mgr + 4u;
            const float now = rdf(rdram, at);
            if (g_base == 0.0f || (now != g_written && now != g_base)) // first time, or the game wrote it again
                g_base = now;
            const bool active = g_on && (vcs::timing() == vcs::Timing::Independent || vcs::frameCap() != 30);
            const float k = active ? std::clamp(rdf(rdram, kTimeStep) / kPs2Step, 0.0f, 1.0f) : 1.0f;
            g_written = g_base * k;
            std::memcpy(rdram + (at & 0x01FFFFFFu), &g_written, 4);
        }

        template <PS2Runtime::RecompiledFunction *Orig>
        PS2_GUEST_CC void processWheel(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            scaleFriction(rdram);
            (*Orig)(rdram, ctx, runtime);
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("LCS_PHYSICS_TIMESTEP"); e && e[0] == '0')
            g_on = false;
        g_origCar = runtime.lookupFunction(kProcessWheelCar);
        g_origBike = runtime.lookupFunction(kProcessWheelBike);
        if (!g_origCar || !g_origBike)
        {
            std::fprintf(stderr, "[physics-timing] ProcessWheel 0x%x / 0x%x not found: rolling resistance stays per frame\n",
                         kProcessWheelCar, kProcessWheelBike);
            return;
        }
        runtime.replaceFunction(kProcessWheelCar, &processWheel<&g_origCar>);
        runtime.replaceFunction(kProcessWheelBike, &processWheel<&g_origBike>);
    }
}
