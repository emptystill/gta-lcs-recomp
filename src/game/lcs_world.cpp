// Liberty City Stories: Enhancements > World (docs/LCS.md "Density and draw distance"). VCS's module
// (game/vcs_world_detail.cpp) did not apply: none of its functions matched LCS's code, so LCS's were found from the
// script commands that set the densities.
//
// Traffic. SET_CAR_DENSITY_MULTIPLIER (0x01F0, the 0x195 block's handler 0x20C258) writes CarDensityMultiplier
// ($gp - 0x1850 = 0x3D56A0); its only reader is the car spawner 0x212A08, which multiplies it by the zone's density and by
// a constant of its own, 0.8 at 0x3D9214 (VCS: 0.7) - read nowhere else. Scaling that constant scales every script's
// density the same way (0 stays 0), and it is never saved.
//
// Pedestrians. SET_PED_DENSITY_MULTIPLIER (0x03E3, handler 0x22AA24) writes PedDensityMultiplier ($gp + 0xDEC =
// 0x3D7CDC); its only reader is the ped spawner 0x2ED880, whose other factors are constants in its code. So the
// multiplier itself is scaled - only while the spawner runs: written on its entry, the script's value put back at the
// frame kick, so missions and saves see their own value.
//
// Draw distance. CCamera::Process (0x28FAC8, at 0x291A8C..0x291C14) sets LODDistMultiplier (TheCamera + 0x170: 70 / FOV,
// more when high up, at most 2), copies it into GenerationDistMultiplier (+0x174: the spawn distances stay) and then
// multiplies it by 1.0 at 0x3D7578 - read nowhere else, VCS's 0x4887F8. Scaling that constant scales every model's LOD
// distances and the visibility test.
//
// Measured (Saint Mark's towards the centre, 1440p, no MSAA): traffic and pedestrians at 25% 86 -> 111 fps (44 cars in
// use against 54, 7 peds against 24); the draw distance at 50% or 200% changed neither the frame rate nor the draws,
// and from the Callahan Bridge only one far building more at 200%. So the draw distance goes 100% to 200% only.
//
// Above 100% traffic / pedestrians would need VCS's guards (the pools' free slots, cars removed in view): not yet, so
// those two go from 25% to 100%. LCS_WORLD=0: nothing written, nothing hooked.
#include "game/lcs_world.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace lcs::world
{
    namespace
    {
        constexpr uint32_t kCarFactor = 0x003D9214u;   // float 0.8: the car spawner's own factor
        constexpr uint32_t kPedDensity = 0x003D7CDCu;  // float: PedDensityMultiplier (scripts set it)
        constexpr uint32_t kLodScale = 0x003D7578u;    // float 1.0: LODDistMultiplier's last factor
        constexpr uint32_t kPedSpawner = 0x002ED880u;
        constexpr uint32_t kCamera = 0x0043BBF0u;      // TheCamera
        constexpr uint32_t kLodDist = kCamera + 0x170u; // LODDistMultiplier (after the scale)
        constexpr uint32_t kPedPool = 0x003D5AE8u;     // -> CPool {entries, flags, size}
        constexpr uint32_t kVehiclePool = 0x003D5AECu;

        bool g_enabled = false;
        uint8_t *g_ram = nullptr; // guest RAM, for the command
        std::atomic<int> g_traffic{100}, g_peds{100}, g_draw{100};

        // the executable's own values, read on the first frame
        bool g_haveOrig = false;
        float g_origCarFactor = 0.8f, g_origLodScale = 1.0f;

        // the ped density while the spawner's scaled value is in place (game thread)
        bool g_pedScaledNow = false;
        float g_pedBase = 1.0f, g_pedScaled = 1.0f;
        PS2Runtime::RecompiledFunction g_origPedSpawner = nullptr;

        uint32_t rd32(const uint8_t *ram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, ram + (a & 0x01FFFFFFu), 4);
            return v;
        }
        float rdf(const uint8_t *ram, uint32_t a)
        {
            float v;
            std::memcpy(&v, ram + (a & 0x01FFFFFFu), 4);
            return v;
        }
        void wrf(uint8_t *ram, uint32_t a, float f)
        {
            if (rdf(ram, a) != f)
                std::memcpy(ram + (a & 0x01FFFFFFu), &f, 4);
        }

        // entries of a CPool in use (their flags byte's top bit clear)
        int used(const uint8_t *ram, uint32_t poolPtr)
        {
            const uint32_t pool = rd32(ram, poolPtr) & 0x01FFFFFFu;
            if (!pool)
                return -1;
            const uint32_t flags = rd32(ram, pool + 4u) & 0x01FFFFFFu, size = rd32(ram, pool + 8u);
            if (!flags || size > 1024u)
                return -1;
            int n = 0;
            for (uint32_t i = 0; i < size; ++i)
                n += (ram[(flags + i) & 0x01FFFFFFu] & 0x80u) ? 0 : 1;
            return n;
        }

        PS2_GUEST_CC void pedSpawner(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int peds = g_peds.load(std::memory_order_relaxed);
            if (peds != 100)
            {
                const float now = rdf(rdram, kPedDensity);
                // the script's value: what is there, unless it is the value written for this frame already
                g_pedBase = (g_pedScaledNow && now == g_pedScaled) ? g_pedBase : now;
                g_pedScaled = g_pedBase * static_cast<float>(peds) / 100.0f;
                wrf(rdram, kPedDensity, g_pedScaled);
                g_pedScaledNow = true;
            }
            g_origPedSpawner(rdram, ctx, runtime);
        }

        settings::Spec percentSpec(const char *key, const char *label, const char *help, const char *env, int lo, int hi,
                                   std::atomic<int> &target)
        {
            settings::Spec s;
            s.key = key;
            s.page = "Enhancements";
            s.section = "World";
            s.label = label;
            s.help = help;
            s.type = settings::Type::Integer;
            s.min = lo;
            s.max = hi;
            s.format = "%d%%";
            s.defaultValue = 100;
            s.env = env;
            s.onChange = [&target](int v) { target.store(v, std::memory_order_relaxed); };
            return s;
        }
    }

    void registerSettings()
    {
        settings::add(percentSpec("enhance.traffic", "Traffic density",
                                  "How many cars drive around the city. 100% is the original game; missions that clear "
                                  "the streets still do. Fewer cars cost less CPU time.",
                                  "VCS_TRAFFIC", 25, 100, g_traffic));
        settings::add(percentSpec("enhance.peds", "Pedestrian density",
                                  "How many people walk the streets. 100% is the original game; missions that clear the "
                                  "streets still do. Fewer people cost less CPU time.",
                                  "VCS_PEDS", 25, 100, g_peds));
        // (below 100% it saved nothing measurable: the city's buildings are not scaled by it, and the fog bounds the
        // view - docs/LCS.md "Density and draw distance")
        settings::add(percentSpec("enhance.draw_distance", "Draw distance",
                                  "How far away detailed props, cars and people still show. 100% is the original game. "
                                  "The fog limits how much farther you see.",
                                  "VCS_DRAW_DISTANCE", 100, 200, g_draw));
    }

    void install(PS2Runtime &runtime)
    {
        const char *env = std::getenv("LCS_WORLD");
        g_enabled = !(env && env[0] == '0');
        if (!g_enabled)
        {
            std::fprintf(stderr, "[world] density and draw distance left alone (LCS_WORLD=0)\n");
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        if ((g_origPedSpawner = runtime.lookupFunction(kPedSpawner)))
            runtime.replaceFunction(kPedSpawner, &pedSpawner);
        else
            std::fprintf(stderr, "[world] the ped spawner (0x%06x) not found: pedestrian density left alone\n", kPedSpawner);
        // lcsworld -> ok traffic peds draw, the factors in memory, the pools in use (tests)
        ps2control::addCommand("lcsworld", [](const std::string &, ps2control::Reply reply) {
            const uint8_t *ram = g_ram;
            char text[320];
            std::snprintf(text, sizeof(text), "ok traffic=%d peds=%d draw=%d carfactor=%.3f peddensity=%.3f lodscale=%.3f lod=%.3f peds_used=%d vehicles_used=%d",
                          g_traffic.load(), g_peds.load(), g_draw.load(), ram ? rdf(ram, kCarFactor) : 0.0f,
                          ram ? rdf(ram, kPedDensity) : 0.0f, ram ? rdf(ram, kLodScale) : 0.0f, ram ? rdf(ram, kLodDist) : 0.0f,
                          ram ? used(ram, kPedPool) : -1, ram ? used(ram, kVehiclePool) : -1);
            reply(text);
        });
    }

    void onFrameKick(uint8_t *rdram)
    {
        if (!g_enabled || !rdram)
            return;
        if (!g_haveOrig)
        {
            const float car = rdf(rdram, kCarFactor), lod = rdf(rdram, kLodScale);
            if (!(car > 0.5f && car < 1.0f && lod > 0.9f && lod < 1.1f)) // not the executable's values: not this build
            {
                std::fprintf(stderr, "[world] unexpected factors (car %.3f, LOD %.3f): density and draw distance left alone\n",
                             car, lod);
                g_enabled = false;
                return;
            }
            g_origCarFactor = car;
            g_origLodScale = lod;
            g_haveOrig = true;
        }
        wrf(rdram, kCarFactor, g_origCarFactor * static_cast<float>(g_traffic.load(std::memory_order_relaxed)) / 100.0f);
        wrf(rdram, kLodScale, g_origLodScale * static_cast<float>(g_draw.load(std::memory_order_relaxed)) / 100.0f);
        // the script's ped density back, unless a script changed it since the spawner ran
        if (g_pedScaledNow)
        {
            if (rdf(rdram, kPedDensity) == g_pedScaled)
                wrf(rdram, kPedDensity, g_pedBase);
            g_pedScaledNow = false;
        }
    }
}
