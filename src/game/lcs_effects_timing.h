#pragma once
// Liberty City Stories: effects that roll a chance every frame, held to the PS2's 30 rolls a second (docs/LCS.md
// "Rain above 30 fps"). VCS's twin is game/vcs_effects_timing.h; on LCS the rain, lightning, camera shake and rubbish.
class PS2Runtime;
namespace lcs::effects
{
    // applyLcs: hooks rand (0x34FCE0). The rain streaks' start roll (CWeather::RenderRainStreaks 0x326680) fails between
    // PS2 frames - frames where less than 1/30 s of game time has passed since the last one that rolled - so the 35
    // streak slots fill as spread out as on the PS2 and the rain no longer comes in bursts. Only while the frame isn't the
    // PS2's (independent timing, or original timing at 60). LCS_EFFECTS_TIMING=0 turns it off.
    void install(PS2Runtime &runtime);
}
