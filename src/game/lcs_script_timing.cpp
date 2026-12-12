// Liberty City Stories: mission scripts that count per frame, put on the game's time step (docs/LCS.md "Mission meters
// above 30 fps").
//
// The script VM runs every script once a frame; a `WAIT 0` loop is one pass a frame. Most missions time things with
// TIMERA / TIMERB or the game timer, but some move a meter by a fixed amount every pass. On the PS2 a frame is always
// 1/30 s; at 120 fps those meters move four times as fast. Smash and Grab (VIC5) lowers its "Leone" bar by 1 every 6
// passes while one of Leone's attackers lives: 20 s at 30 fps, 5 s at 120 - too short to kill them all.
//
// LCS's VM is GTA3's: commands 0..99 are one function (0x10A9A0: a0 the script, a1 the command, the IP past the
// opcode) with the arithmetic inline, not VCS's handler per command. The hook looks at commands 0x08..0x0F only (add /
// subtract a constant: 08 / 0C a global int, 09 / 0D a global float, 0A / 0E a local int, 0B / 0F a local float); at a
// listed instruction it does the instruction itself with the amount scaled by ms_fTimeStep / (50/30) - the frame's
// length over the PS2's - and moves the IP on. Integer counters keep the fraction for the next pass. Each instruction
// is found by its offset in the loaded mission and checked against its opcode and operands; anything else runs the
// game's code. In original timing at 30 fps nothing is touched.
#include "game/lcs_script_timing.h"

#include "game/vcs_framerate.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lcs::scripttiming
{
    namespace
    {
        constexpr uint32_t kCommands0To99 = 0x0010A9A0u;  // ProcessOneCommand's first block (its jump table 0x3A6320)
        constexpr uint32_t kScriptSpace = 0x003CF0F4u;    // -> MAIN.SCM in memory; an IP is an offset from it
        constexpr uint32_t kMissionStart = 0x003D9C24u;   // IP of the loaded mission's first byte (LOAD_AND_LAUNCH 0x268084
                                                          // reads the mission to ScriptSpace + this; GOTO's negative
                                                          // targets are relative to it, 0x10AA54)
        constexpr uint32_t kMissionRunning = 0x003D9C29u; // u8
        constexpr uint32_t kTimeStep = 0x003D9B8Cu;       // CTimer::ms_fTimeStep (1.0 = 1/50 s)
        constexpr uint32_t kTimeMs = 0x003D9B70u;
        constexpr float kPs2Step = 50.0f / 30.0f;
        constexpr uint32_t kScriptIp = 0x18u, kScriptLocals = 0x60u, kScriptFrame = 0x208u; // CRunningScript

        struct Operand
        {
            enum Kind : uint8_t
            {
                None,
                Global,
                Local, // relative to the script's frame
                Float,
                Int,
            } kind = None;
            uint16_t index = 0;
            float f = 0.0f;
            int32_t i = 0;
            bool operator==(const Operand &o) const
            {
                if (kind != o.kind)
                    return false;
                switch (kind)
                {
                case Global:
                case Local: return index == o.index;
                case Float: return f == o.f;
                case Int: return i == o.i;
                default: return true;
                }
            }
        };
        constexpr Operand G(uint16_t index) { return {Operand::Global, index}; }
        constexpr Operand L(uint16_t index) { return {Operand::Local, index}; }
        constexpr Operand I(int32_t i) { return {Operand::Int, 0, 0.0f, i}; }

        struct Site
        {
            uint8_t mission;  // MAIN.SCM mission number (docs/LCS.md "The script VM")
            uint32_t offset;  // of the instruction from the mission's start
            uint16_t opcode;
            Operand dst, src;
            const char *what;
        };

        // docs/LCS.md "Mission meters above 30 fps": how they were found and what each does
        const Site kSites[] = {
            {51, 0x1595, 0x0008, G(0x0FA7), I(1), "VIC5 Smash and Grab: the Leone bar's frame count +1 (-1 every 6)"},
            {57, 0x1BD8, 0x0008, G(0x0F7F), I(1), "SAL4 Rollercoaster Ride: slow (< 14), fear's frame count +1 (-1 every 21)"},
            {57, 0x1BF1, 0x0008, G(0x0F7E), I(1), "SAL4 Rollercoaster Ride: fast (> 23), fear's frame count +1 (+1 every 16)"},
            {57, 0x1C80, 0x0008, G(0x0F7D), I(1), "SAL4 Rollercoaster Ride: in the air, fear +1"},
        };
        constexpr size_t kSiteCount = sizeof(kSites) / sizeof(kSites[0]);

        std::bitset<0x10000> g_isSite;
        float g_carry[kSiteCount] = {};
        bool g_logged[kSiteCount] = {};
        struct Stats
        {
            uint32_t runs = 0;
            double game = 0.0, scaled = 0.0;
        } g_stats[kSiteCount];
        PS2Runtime::RecompiledFunction g_orig = nullptr;

        uint32_t read32(const uint8_t *rdram, uint32_t address)
        {
            uint32_t v;
            std::memcpy(&v, rdram + (address & 0x01FFFFFFu), 4);
            return v;
        }
        float readF(const uint8_t *rdram, uint32_t address)
        {
            float v;
            std::memcpy(&v, rdram + (address & 0x01FFFFFFu), 4);
            return v;
        }
        void write32(uint8_t *rdram, uint32_t address, uint32_t v) { std::memcpy(rdram + (address & 0x01FFFFFFu), &v, 4); }
        void writeF(uint8_t *rdram, uint32_t address, float v) { std::memcpy(rdram + (address & 0x01FFFFFFu), &v, 4); }

        bool enabled()
        {
            static const bool on = [] {
                const char *v = std::getenv("LCS_SCRIPT_TIMESTEP");
                return !(v && v[0] == '0');
            }();
            return on;
        }
        bool active() { return enabled() && (vcs::timing() == vcs::Timing::Independent || vcs::frameCap() != 30); }

        // One argument at `ip` (the variable's address as 0x1098D8 computes it; 0 for a constant) and the IP after it.
        // Only the forms the sites use; arrays and anything else are Kind None.
        Operand decode(const uint8_t *rdram, uint32_t script, uint32_t &ip, uint32_t &address)
        {
            const uint32_t space = read32(rdram, kScriptSpace);
            const auto byte = [&](uint32_t at) { return rdram[(space + at) & 0x01FFFFFFu]; };
            Operand o;
            address = 0;
            const uint8_t t = byte(ip);
            if (t == 1 || t == 2)
            {
                o = I(0);
                ip += 1;
            }
            else if (t >= 3 && t <= 5)
            {
                const uint32_t n = t - 2u;
                uint32_t bits = 0;
                for (uint32_t k = 0; k < n; ++k)
                    bits |= static_cast<uint32_t>(byte(ip + 1u + k)) << (8u * (4u - n + k));
                std::memcpy(&o.f, &bits, 4);
                o.kind = Operand::Float;
                ip += 1u + n;
            }
            else if (t == 6 || t == 9)
            {
                uint32_t bits = 0;
                for (uint32_t k = 0; k < 4; ++k)
                    bits |= static_cast<uint32_t>(byte(ip + 1u + k)) << (8u * k);
                if (t == 6)
                    o = I(static_cast<int32_t>(bits));
                else
                {
                    std::memcpy(&o.f, &bits, 4);
                    o.kind = Operand::Float;
                }
                ip += 5;
            }
            else if (t == 7)
            {
                o = I(static_cast<int8_t>(byte(ip + 1u)));
                ip += 2;
            }
            else if (t == 8)
            {
                o = I(static_cast<int16_t>(byte(ip + 1u) | (byte(ip + 2u) << 8)));
                ip += 3;
            }
            else if (t >= 0x0C && t <= 0x6B)
            {
                o = L(static_cast<uint16_t>(t - 0x0Cu));
                address = script + kScriptLocals + 4u * (read32(rdram, script + kScriptFrame) + o.index);
                ip += 1;
            }
            else if (t >= 0xCC && t <= 0xE5)
            {
                o = G(static_cast<uint16_t>(((t - 0xCCu) << 8) | byte(ip + 1u)));
                address = space + 4u * o.index;
                ip += 2;
            }
            return o;
        }

        // LCS_SCRIPT_TIMESTEP_LOG=1: per site, every 2 s of game time, its runs and the amounts unscaled vs applied
        void logStats(const uint8_t *rdram)
        {
            static const bool log = std::getenv("LCS_SCRIPT_TIMESTEP_LOG") != nullptr;
            static uint32_t since = 0;
            if (!log)
                return;
            const uint32_t now = read32(rdram, kTimeMs);
            if (!since || now < since)
                since = now;
            if (now - since < 2000u)
                return;
            for (size_t n = 0; n < kSiteCount; ++n)
                if (g_stats[n].runs)
                {
                    std::fprintf(stderr, "[script-timing] %u ms: %s: %u runs, %.3f unscaled, %.3f applied\n", now - since,
                                 kSites[n].what, g_stats[n].runs, g_stats[n].game, g_stats[n].scaled);
                    g_stats[n] = {};
                }
            since = now;
        }

        bool scaled(uint8_t *rdram, R5900Context *ctx)
        {
            const uint32_t command = GPR_U32(ctx, 5);
            if (command < 0x08u || command > 0x0Fu || !rdram[kMissionRunning & 0x01FFFFFFu] || !active())
                return false;
            const uint32_t script = GPR_U32(ctx, 4);
            const uint32_t start = read32(rdram, script + kScriptIp) - 2u; // the opcode
            const uint32_t offset = start - read32(rdram, kMissionStart);
            if (offset >= g_isSite.size() || !g_isSite[offset])
                return false;
            const uint32_t space = read32(rdram, kScriptSpace);
            const uint16_t opcode = static_cast<uint16_t>(rdram[(space + start) & 0x01FFFFFFu] | (rdram[(space + start + 1u) & 0x01FFFFFFu] << 8));
            uint32_t ip = start + 2u, dstAt = 0, srcAt = 0;
            const Operand dst = decode(rdram, script, ip, dstAt);
            const Operand src = decode(rdram, script, ip, srcAt);
            for (size_t n = 0; n < kSiteCount; ++n)
            {
                const Site &site = kSites[n];
                if (site.offset != offset || site.opcode != opcode || !(site.dst == dst) || !(site.src == src) || !dstAt || srcAt)
                    continue;
                const float step = readF(rdram, kTimeStep);
                const float k = std::clamp(step / kPs2Step, 0.0f, 2.0f);
                const bool isFloat = opcode & 1u;            // 09 0B 0D 0F
                const bool subtract = (opcode & 0x04u) != 0; // 0C..0F
                Stats &stats = g_stats[n];
                ++stats.runs;
                if (!isFloat)
                {
                    const float amount = static_cast<float>(src.i) * k + g_carry[n];
                    const int32_t whole = static_cast<int32_t>(std::trunc(amount));
                    g_carry[n] = amount - static_cast<float>(whole);
                    const int32_t d = static_cast<int32_t>(read32(rdram, dstAt));
                    write32(rdram, dstAt, static_cast<uint32_t>(subtract ? d - whole : d + whole));
                    stats.game += src.i;
                    stats.scaled += whole;
                }
                else
                {
                    const float v = src.kind == Operand::Int ? static_cast<float>(src.i) : src.f, s = v * k;
                    const float d = readF(rdram, dstAt);
                    writeF(rdram, dstAt, subtract ? d - s : d + s);
                    stats.game += v;
                    stats.scaled += s;
                }
                if (!g_logged[n])
                {
                    g_logged[n] = true;
                    std::fprintf(stderr, "[script-timing] %s (mission %u +0x%X): on the time step (step %.3f, x%.3f)\n", site.what,
                                 site.mission, site.offset, step, k);
                }
                logStats(rdram);
                write32(rdram, script + kScriptIp, ip);
                SET_GPR_U64(ctx, 2, 0); // keep interpreting (the arithmetic cases return 0)
                ctx->pc = GPR_U32(ctx, 31);
                return true;
            }
            return false;
        }

        PS2_GUEST_CC void commandsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!scaled(rdram, ctx))
                g_orig(rdram, ctx, runtime);
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_orig = runtime.lookupFunction(kCommands0To99);
        if (!g_orig)
        {
            std::fprintf(stderr, "[script-timing] 0x%x not found: per-frame mission meters stay on the frame rate\n", kCommands0To99);
            return;
        }
        for (const Site &site : kSites)
            g_isSite.set(site.offset);
        runtime.replaceFunction(kCommands0To99, &commandsHook);
    }
}
