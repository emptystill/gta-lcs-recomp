#pragma once
// Liberty City Stories: vehicle physics that acts a fixed amount every frame, put on the game's time step (docs/LCS.md
// "Cars coasting above 30 fps"). VCS's twin is game/vcs_physics_timing.h; on LCS the wheels' rolling resistance so far.
class PS2Runtime;
namespace lcs::physics
{
    // applyLcs: hooks CVehicle::ProcessWheel for cars (0x327C40) and bikes (0x3285A8). With neither gas nor brake a wheel
    // is braked by the handling manager's wheel friction (0.9) / mass once a frame, without the time step: the friction
    // is written scaled by the frame's step over the PS2's before each call. Only while the frame is shorter than the
    // PS2's (independent timing, or original timing at 60). LCS_PHYSICS_TIMESTEP=0 turns it off.
    void install(PS2Runtime &runtime);
}
