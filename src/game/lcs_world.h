#pragma once
// Liberty City Stories: Enhancements > World - traffic density, pedestrian density and draw distance (docs/LCS.md
// "Density and draw distance"). 100% is the original game on all three.
#include <cstdint>

class PS2Runtime;
namespace lcs::world
{
    void registerSettings();            // main.cpp, with the other settings
    void install(PS2Runtime &runtime);  // applyLcs: the pedestrian spawner's hook and the `lcsworld` command
    void onFrameKick(uint8_t *rdram);   // the frame kick (game thread): the factors written, the ped density restored
}
