#pragma once
// Liberty City Stories: mission scripts that count per frame, put on the game's time step (docs/LCS.md "Mission meters
// above 30 fps"). VCS's twin is game/vcs_script_timing.h; LCS's VM is GTA3's, its arithmetic inline in one function.
class PS2Runtime;
namespace lcs::scripttiming
{
    // applyLcs: hooks the script VM's commands 0..99 (0x10A9A0). At the listed instructions - a mission's meter, or the
    // frame counter that drives it, changed by a fixed amount every frame (Smash and Grab's "Leone" bar, Rollercoaster
    // Ride's fear meter) - the amount is scaled by the frame's time step over the PS2's 1/30 s. Only while the frame
    // isn't the PS2's (independent timing, or original timing at 60). LCS_SCRIPT_TIMESTEP=0 turns it off.
    void install(PS2Runtime &runtime);
}
