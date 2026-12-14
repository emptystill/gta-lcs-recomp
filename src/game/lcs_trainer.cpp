// The trainer on Liberty City Stories (docs/LCS.md "Trainer"): game/vcs_trainer.h's interface, so the F5 menu
// (src/ui/trainer_menu.cpp) drives it. vcs_trainer.cpp (VCS's) is left out of the build: its addresses and script
// command numbers are VCS's.
//
// Two ways in, both from the frame boundary (the limiter hook, lcs_overrides.cpp), only while the game's clock runs:
//
// - **Weapons** are given the way the game's weapon cheats give them (FUN_0016C838 / 0016CA70 / 0016CC80): the
//   weapon's model requested (CStreaming::RequestModel 0x18B400, flags 1) and loaded (LoadAllRequestedModels
//   0x18F648), CPed::GiveWeapon (0x1E1180: ped, type, ammo, 1), then the model left to the streamer again
//   (SetModelIsDeletable 0x18FC38). One given alone is also put in his hand (CPed::SetCurrentWeapon(ped, type)
//   0x1E1470). Each is a guest call chained from the frame boundary, returning into the limiter, the next chained
//   then: a weapon set in one frame, as the cheats give it. Remove all weapons is CPed::ClearWeapons (0x1E16C8). The
//   vehicle repair's engine and tyres go the same way (the health cheat's calls, FUN_0016D0D8).
// - **Everything else** is a short script on the game's own script VM (CTheScripts, docs/LCS.md "The script VM"):
//   bytecode in the locals of an idle CRunningScript, started the way StartNewScript (0x10A210) starts one, run by
//   the game in its next frame, ending with TERMINATE_THIS_SCRIPT. The game applies the commands as its missions do
//   (proofs, vehicle creation, warps, the clock, the weather). A script still waiting when the game pauses is taken
//   back out, so none can end up in a save. Opcode numbers are LCS's (GTA3's, shifted by ~5 from 0xD6 on), each
//   checked against its handler.
//
// Values that must hold (health under god mode, ammo, the clip under no reload, the vehicle's health) are written into
// the player's ped / vehicle every frame while their toggle is on.
#include "game/lcs_trainer.h"
#include "ui/i18n.h"
#include "game/vcs_trainer.h"
#include "game/vcs_freecam.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    using vcs::trainer::Entry;
    using vcs::trainer::Toggle;
    namespace tr = vcs::trainer;

    constexpr uint32_t kRamMask = 0x01FFFFFFu;

    // ---- Game addresses (docs/LCS.md) ---------------------------------------------------------------------------
    constexpr uint32_t kPlayerInfo = 0x00408E40u;     // CWorld::Players[0]: +0 the ped, +0xBC money, +0x178 / +0x179 the
    constexpr uint32_t kPlayerPed = kPlayerInfo;      // most health / armour (bytes)
    constexpr uint32_t kMaxHealth = kPlayerInfo + 0x178u, kMaxArmour = kPlayerInfo + 0x179u;
    constexpr uint32_t kGameClock = 0x003D9B70u;      // CTimer::m_snTimeInMilliseconds: stands still while paused
    constexpr uint32_t kTimeScale = 0x003D9CE4u;      // CTimer::ms_fTimeScale (SET_TIME_SCALE's)
    constexpr uint32_t kClockHours = 0x003D9B74u;     // CClock (GET_TIME_OF_DAY's): hours, minutes
    constexpr uint32_t kClockMinutes = 0x003D9B80u;
    // CClock's last tick (ms): CClock::Update (0x1F88C0) adds a minute when the game clock is a game minute past it
    constexpr uint32_t kClockLastTick = 0x003D9DD4u;
    constexpr uint32_t kMissionRunning = 0x003D9C29u; // u8: cleared by TERMINATE_THIS_SCRIPT of the mission script
    constexpr uint32_t kMaxWanted = 0x003D829Cu;      // CWanted::MaximumWantedLevel: SetWantedLevel (0x2F4C48) caps at it
    constexpr uint32_t kWeaponInfoPtr = 0x003D9B48u;  // *(*(this) + 4) + type * 0x70: +0 fire type, +0x10 clip size,
    constexpr uint32_t kWeaponInfoSize = 0x70u;       // +0x60 / +0x64 the models (-1: none), +0x68 the slot
    constexpr uint32_t kPedPool = 0x003D5AE8u;        // -> CPool {entries, flags (u8 each), size}: peds 0xCD0 each
    constexpr uint32_t kVehiclePool = 0x003D5AECu;    // vehicles 0x780 each
    constexpr uint32_t kPedSize = 0xCD0u, kVehicleSize = 0x780u;
    constexpr uint32_t kModelInfos = 0x003D8720u;     // -> CModelInfo::ms_modelInfoPtrs; count at kModelCount
    constexpr uint32_t kModelCount = 0x003D9BA0u;
    constexpr uint32_t kStreamInfo = 0x003D0CC8u;     // -> the models' streaming info, 0x14 each: +0xC 1 = loaded
    constexpr uint32_t kCamera = 0x0043BBF0u;         // TheCamera: the active CCam at +0x220 + (byte +0x10C) * 0x2B0,
                                                      // its mode at +0x40 (4 on foot, 18 behind a vehicle)
    constexpr uint32_t kText = 0x003D89B8u;           // -> CText: +0 entries {u32 UTF-16 text, char key[8]}, +4 u16 count
    // ped fields
    constexpr uint32_t kPos = 0x30u;
    constexpr uint32_t kPedHealth = 0x4B8u, kPedArmour = 0x4BCu; // floats
    constexpr uint32_t kPedHeading = 0x4E0u;                     // radians (SET_CHAR_HEADING's)
    constexpr uint32_t kPedVehicle = 0x534u, kPedDriving = 0x538u;
    constexpr uint32_t kPedWeapons = 0x594u, kSlotSize = 0x1Cu;  // type, state, clip +8, total +0xC
    constexpr uint32_t kPedWanted = 0x810u;                      // CWanted (+0x7F0) level
    constexpr int kSlots = 10;
    constexpr uint32_t kMaxAmmo = 9999u; // GiveWeapon's own cap
    // vehicle fields
    constexpr uint32_t kVehForward = 0x10u; // the matrix: right +0, forward +0x10, up +0x20, position +0x30
    constexpr uint32_t kVehHealth = 0x268u; // float, 1000 undamaged (below 250 it burns)
    constexpr uint32_t kVehSpeed = 0x70u;   // CPhysical: move speed +0x70, turn speed +0x80 (SET_CAR_FORWARD_SPEED's)
    constexpr uint32_t kVehClass = 0x344u;  // 0 automobile, 1 boat, 5 bike (the model's class)
    constexpr uint32_t kCarFireTimer = 0x6E0u, kBikeFireTimer = 0x5D8u; // how long it has burned (the Pay 'n' Spray's)
    // model info fields
    constexpr uint32_t kMiType = 0x10u;  // u8, 6 = vehicle
    constexpr uint32_t kMiClass = 0x38u; // vehicle class (as kVehClass)

    // guest functions chained from the frame boundary (the weapon cheats' and the health cheat's)
    constexpr uint32_t kRequestModel = 0x0018B400u, kLoadRequested = 0x0018F648u, kModelDeletable = 0x0018FC38u;
    constexpr uint32_t kGiveWeapon = 0x001E1180u, kSetCurrentWeapon = 0x001E1470u, kClearWeapons = 0x001E16C8u;
    constexpr uint32_t kCarFix = 0x00138648u, kBikeFix = 0x001619F0u; // CAutomobile::Fix / CBike::Fix (vehicle)

    // ---- The script VM (docs/LCS.md "The script VM") -----------------------------------------------------------
    constexpr uint32_t kScriptSpacePtr = 0x003CF0F4u; // -> ScriptSpace (MAIN.SCM); an IP is an offset from it; 0 until
                                                      // the script engine runs
    constexpr uint32_t kActiveScripts = 0x003D9C00u;  // CRunningScript lists: +0 next, +4 prev, insert at the head
    constexpr uint32_t kIdleScripts = 0x003D9C04u;
    constexpr uint32_t kNextScriptId = 0x003CF100u;
    constexpr uint32_t kScriptSize = 0x21Cu;
    constexpr uint32_t kScriptId = 0x8u, kScriptName = 0x10u, kScriptIp = 0x18u, kScriptActive = 0x20Cu;
    constexpr uint32_t kScriptDeathArrest = 0x217u; // Init sets 1; SET_DEATHARREST_STATE (0x116)
    // the code lives in the script's own locals 16.. (+0xA0..+0x208): locals 0..15 stay free for outputs
    constexpr uint32_t kCodeOffset = 0x60u + 16u * 4u;
    constexpr uint32_t kCodeMax = 0x208u - kCodeOffset;

    // Script commands: LCS's numbers, each checked against its case in the handler blocks (docs/LCS.md).
    enum : uint16_t
    {
        SET_VAR_INT = 0x0004,               // global, value
        SET_VAR_FLOAT = 0x0005,             // global, value
        TERMINATE = 0x004E,
        SET_CHAR_COORDINATES = 0x00A1,      // char, x, y, z (z <= -100: the ground); moves the vehicle it drives
        CREATE_CAR = 0x00A5,                // model, x, y, z, out handle (cars, bikes, boats)
        SET_CAR_COORDINATES = 0x00AB,
        SET_TIME_OF_DAY = 0x00C0,
        ADD_SCORE = 0x010E,                 // player, amount
        ALTER_WANTED_LEVEL = 0x0112,        // player, level
        CLEAR_WANTED_LEVEL = 0x0115,        // player
        SET_TIME_SCALE = 0x0162,
        SET_CAR_HEADING = 0x017A,           // car, degrees (the matrix rebuilt upright)
        FORCE_WEATHER_NOW = 0x01BB,
        RELEASE_WEATHER = 0x01BC,
        MARK_CAR_AS_NO_LONGER_NEEDED = 0x01C8,
        SET_POLICE_IGNORE_PLAYER = 0x01FC,  // player, on
        SET_CAR_HEALTH = 0x0229,
        CHANGE_CAR_COLOUR = 0x022E,
        REQUEST_MODEL = 0x024C,
        MARK_MODEL_AS_NO_LONGER_NEEDED = 0x024E,
        SET_CHAR_PROOFS = 0x02B0,           // char, bullet, fire, explosion, collision, melee
        SET_CAR_PROOFS = 0x02B1,
        RESTORE_CAMERA_JUMPCUT = 0x02F0,
        SET_PLAYER_NEVER_GETS_TIRED = 0x0335,
        SET_PLAYER_FAST_RELOAD = 0x0336,
        WARP_CHAR_FROM_CAR_TO_COORD = 0x0367,
        WARP_CHAR_INTO_CAR = 0x036F,
        SET_EVERYONE_IGNORE_PLAYER = 0x03C4,
        LOAD_SCENE = 0x03D0,
        SET_UPSIDEDOWN_CAR_NOT_DAMAGED = 0x03F2,
        SET_CAR_FORWARD_SPEED = 0x04BF,
        SET_FADING_COLOUR = 0x016E,         // r, g, b
        DO_FADE = 0x016F,                   // ms, 0 out (to the colour) / 1 in
        SET_MISSION_RESTART = 0x0593,       // x, y, z, heading: where a failed mission restarts (0x42B160; MAIN.SCM's
                                            // givers set it before each launch)
        LOAD_AND_LAUNCH_MISSION_INTERNAL = 0x041C, // n: MAIN.SCM's mission n from the table at 0x65E170 (docs/LCS.md)
        // the safehouse wardrobe's three (MAIN.SCM 0x12295..0x12478: GTA3's 0x0352 / 0x038B / 0x0353 + 5)
        UNDRESS_CHAR = 0x0357,              // char, model name (8 bytes, no type byte)
        DRESS_CHAR = 0x0358,                // char: the model named before, put on
        LOAD_ALL_MODELS_NOW = 0x0390,       // without it DRESS_CHAR ran on a model not loaded: the game thread died
        ACTIVATE_SAVE_MENU = 0x03DD,        // a save point's menu, wherever the player is
        DISPLAY_RADAR = 0x0586,             // 0 hides it (0x3D9E08 = 1)
    };

    // Bytecode for one script: arguments carry a type byte (FUN_001094C8: 1 zero, 7 int8, 8 int16, 6 int32, 9 float;
    // a byte >= 0x0C a variable, 0x0C + n the local n). The same encoding as VCS's.
    class Scm
    {
    public:
        Scm &op(uint16_t code) { return put(code & 0xFF).put(code >> 8); }
        Scm &i(int32_t v)
        {
            if (v == 0)
                return put(0x01);
            if (v >= -128 && v < 128)
                return put(0x07).put(static_cast<uint8_t>(v));
            if (v >= -32768 && v < 32768)
                return put(0x08).put(v & 0xFF).put((v >> 8) & 0xFF);
            put(0x06);
            for (int k = 0; k < 4; ++k)
                put((static_cast<uint32_t>(v) >> (8 * k)) & 0xFF);
            return *this;
        }
        Scm &f(float v)
        {
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            put(0x09);
            for (int k = 0; k < 4; ++k)
                put((bits >> (8 * k)) & 0xFF);
            return *this;
        }
        Scm &b(bool v) { return i(v ? 1 : 0); }
        Scm &player() { return i(0); } // the player commands take the player's index
        Scm &local(int n) { return put(static_cast<uint8_t>(0x0C + n)); }
        Scm &global(int n) { return put(static_cast<uint8_t>(0xCC + (n >> 8))).put(n & 0xFF); } // (b - 0xCC) * 256 + next
        Scm &label(const char *name) // a text / model name: 8 bytes as they are, zero-padded
        {
            for (int k = 0; k < 8; ++k)
                put(static_cast<uint8_t>(name[std::min<size_t>(k, std::strlen(name))]));
            return *this;
        }
        Scm &raw(uint8_t byte) { return put(byte); }
        bool empty() const { return code.empty(); }
        std::vector<uint8_t> finished() const
        {
            std::vector<uint8_t> out = code;
            out.push_back(TERMINATE & 0xFF);
            out.push_back(TERMINATE >> 8);
            return out;
        }

    private:
        Scm &put(uint32_t byte)
        {
            code.push_back(static_cast<uint8_t>(byte));
            return *this;
        }
        std::vector<uint8_t> code;
    };

    // ---- Static tables ----------------------------------------------------------------------------------------------
    struct WeaponDef
    {
        int type;
        const char *name;
        int ammo;
    };
    // LCS's weapon types (the weapon table: 37 entries, 0 fists; 16 the rocket, 34 the detonator, 35 the helicopter's
    // gun are no weapon to carry). Names by model and the cheats' sets (docs/LCS.md "Trainer").
    constexpr WeaponDef kWeapons[] = {
        {1, "Brass Knuckles", 1},    {2, "Screwdriver", 1},       {3, "Golf Club", 1},        {4, "Nightstick", 1},
        {5, "Knife", 1},             {6, "Baseball Bat", 1},      {7, "Hammer", 1},           {8, "Meat Cleaver", 1},
        {9, "Machete", 1},           {10, "Katana", 1},           {11, "Chainsaw", 1},        {12, "Grenades", 25},
        {13, "Remote Grenades", 25}, {14, "Tear Gas", 25},        {15, "Molotovs", 25},       {17, "Pistol", 200},
        {18, ".357 Magnum", 100},    {19, "Shotgun", 100},        {20, "Combat Shotgun", 100}, {21, "Stubby Shotgun", 100},
        {22, "Tec-9", 500},          {23, "Micro SMG", 500},      {24, "Silenced MAC-10", 500}, {25, "SMG", 500},
        {26, "M4", 500},             {27, "AK-47", 500},          {28, "Sniper Rifle", 50},   {29, "Laser Sniper", 50},
        {30, "Rocket Launcher", 25}, {31, "Flamethrower", 500},   {32, "M60", 500},           {33, "Minigun", 1000},
        {36, "Camera", 50},
    };
    const WeaponDef *weaponDef(int type)
    {
        for (const WeaponDef &w : kWeapons)
            if (w.type == type)
                return &w;
        return nullptr;
    }

    struct LoadoutDef
    {
        const char *name;
        std::array<std::pair<int, int>, 9> weapons; // type, ammo (the cheat's); type 0 ends the list
    };
    // The game's three weapon cheats, weapon for weapon and with their ammunition.
    constexpr LoadoutDef kLoadouts[] = {
        {"Set 1", {{{1, 1}, {5, 1}, {15, 10}, {17, 100}, {19, 50}, {22, 150}, {27, 120}, {28, 25}, {31, 250}}}},
        {"Set 2", {{{10, 1}, {13, 10}, {18, 40}, {21, 25}, {24, 100}, {26, 150}, {29, 21}, {30, 5}, {0, 0}}}},
        {"Set 3", {{{11, 1}, {12, 10}, {18, 40}, {20, 30}, {25, 100}, {26, 150}, {29, 21}, {33, 500}, {0, 0}}}},
    };

    struct LandmarkDef
    {
        const char *zoneKey; // the district's name in the game's text
        const char *fallback;
        float x, y, z;       // a street in it: a road node of the paths (z the road's)
    };
    // The districts of the zone table (CTheZones, *0x3D7750: 0x38 bytes each, the key first, then the box). Each spot is
    // the car path node nearest the district's centre, inside it and out of tunnels (the path nodes: *(*0x3D0314), 0x14
    // each, x / y / z int16 * 1/8 at +4; car nodes first, their count u16 at +0x18). The box centres put him on
    // rooftops, in the sea and in mid-air (docs/LCS.md "Trainer").
    constexpr LandmarkDef kLandmarks[] = {
        // Portland
        {"PORT_W", "Callahan Point", 904.4f, -1022.4f, 6.3f},     {"PORT_S", "Atlantic Quays", 1253.1f, -1098.6f, 10.6f},
        {"PORT_E", "Portland Harbor", 1528.6f, -823.1f, 10.8f},   {"PORT_I", "Trenton", 1197.8f, -879.0f, 13.8f},
        {"CHINA", "Chinatown", 900.8f, -686.3f, 13.8f},           {"REDLIGH", "Red Light District", 910.8f, -358.8f, 10.4f},
        {"TOWERS", "Hepburn Heights", 910.8f, -183.8f, 3.8f},     {"LITTLEI", "Saint Mark's", 1230.8f, -283.8f, 26.4f},
        {"HARWOOD", "Harwood", 1024.3f, 110.6f, 6.3f},            {"EASTBAY", "Portland Beach", 1426.3f, -183.6f, 49.9f},
        {"S_VIEW", "Portland View", 1225.0f, -619.4f, 18.8f},
        // Staunton Island
        {"CONSTRU", "Fort Staunton", 451.8f, -216.4f, 20.1f},     {"STADIUM", "Aspatria", -145.5f, 14.5f, 14.9f},
        {"YAKUSA", "Torrington", 406.8f, -1376.4f, 24.9f},        {"SHOPING", "Bedford Point", -3.1f, -1366.4f, 24.9f},
        {"COM_EAS", "Newport", 406.8f, -736.4f, 24.9f},           {"PARK", "Belleville Park", -8.1f, -691.3f, 25.0f},
        {"UNIVERS", "Liberty Campus", 179.5f, -207.0f, 16.6f},    {"HOSPI_2", "Rockford", 353.4f, 80.0f, 14.5f},
        // Shoreside Vale
        {"AIRPORT", "Francis International Airport", -1148.8f, -712.5f, 10.0f},
        {"PROJECT", "Wichita Gardens", -574.1f, -86.3f, 2.6f},    {"SWANKS", "Cedar Grove", -573.0f, 366.9f, 76.8f},
        {"SUB_IND", "Pike Creek", -1117.4f, -92.5f, 45.3f},       {"BIG_DAM", "Cochrane Dam", -1156.0f, 415.1f, 22.5f},
    };

    constexpr const char *kWeatherNames[] = {"Sunny", "Cloudy", "Rainy", "Foggy", "Extra sunny"};

    // ---- State ------------------------------------------------------------------------------------------------------
    uint8_t *g_rdram = nullptr;
    std::atomic<bool> g_toggles[tr::ToggleCount] = {};
    std::atomic<bool> g_ready{false}, g_inVehicle{false}, g_missionRunning{false};
    std::atomic<int> g_speed{100}, g_clockHour{12};
    uint32_t g_lastClock = 0;
    int g_stillFrames = 0;
    uint64_t g_runFrames = 0;

    std::mutex g_noticesMutex;
    std::vector<tr::Notice> g_notices;
    std::atomic<int> g_freeCameraSpeed{20}; // m/s (the trainer's Camera page)

    // the weapons' guest calls (game thread takes them at the frame boundary)
    struct Step
    {
        uint32_t fn = 0;
        bool ped = false; // a0 is the player's ped (taken when it runs)
        uint32_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        std::string notice; // posted when it runs
    };
    std::mutex g_stepsMutex;
    std::deque<Step> g_steps;

    // the scripted actions
    struct Action
    {
        // game thread: fill `code` (or do the work itself and leave it empty) and set the notice; false refuses,
        // with the reason in the notice
        std::function<bool(uint8_t *ram, Scm &code, std::string &notice)> build;
        ps2control::Reply reply; // the control channel's, or empty
        std::vector<int> models; // loaded before build() runs
    };
    std::mutex g_actionsMutex;
    std::deque<Action> g_actions;

    struct Running // a trainer script started (game thread)
    {
        uint32_t slot = 0, id = 0;
        bool active(const uint8_t *ram) const;
    };
    struct Pending
    {
        Running script;
        Action action;
        std::string notice;
    };
    std::vector<Pending> g_pending;
    Running g_tickScript;
    // An action waiting for its models: requested with REQUEST_MODEL, then polled each frame (a synchronous load can
    // hang when the streaming memory is full - VCS, 2026-10-26).
    struct Loading
    {
        bool active = false, requested = false;
        Action action;
        uint64_t deadline = 0;
        Running script;
    };
    Loading g_loading;
    constexpr uint64_t kLoadFrames = 600; // ~10 s at 60 fps
    uint32_t g_protectedCar = 0;           // the vehicle VehicleInvincible last set its proofs on
    int g_frozenHour = 12, g_frozenMinute = 0;

    std::mutex g_namesMutex;
    uint32_t g_namesFrom = 0; // the text entries the names were built from
    std::vector<Entry> g_vehicleNames, g_landmarkNames;
    std::vector<Entry> g_storyNames; // the story missions, titled from the game's text
    std::vector<Entry> g_outfitNames; // Toni's outfits, titled from the game's text

    // Toni's outfits, as the safehouse wardrobe has them (MAIN.SCM 0x12295..0x12466: its index n puts model n on him;
    // the names are the game's OUTF_nn texts). The wardrobe also keeps n in the global 0x215, and a loaded game dresses
    // him by it: with the model alone, a save made after a change came back in the Leone suit (docs/LCS.md "Outfits").
    struct OutfitDef
    {
        const char *model;
        const char *key;
        const char *fallback;
    };
    constexpr OutfitDef kOutfits[] = {
        {"PLR3", "OUTF_00", "Casual"},          {"PLR", "OUTF_01", "Leone suit"},
        {"PLR5", "OUTF_02", "Overalls"},        {"PLR7", "OUTF_03", "Avenging Angel"},
        {"PLR4", "OUTF_04", "Chauffeur"},       {"PLR2", "OUTF_05", "Lawyer"},
        {"PLR6", "OUTF_06", "Tuxedo"},          {"PLR8", "OUTF_07", "The King"},
        {"PLR9", "OUTF_08", "Cox mascot"},      {"PLR10", "OUTF_09", "Boxer shorts"},
        {"PLR11", "OUTF_10", "Superhero"},      {"PLR12", "OUTF_11", "Dragon"},
        {"PLR13", "OUTF_12", "Antonio"},        {"PLR14", "OUTF_13", "Tracksuit"},
        {"PLR16", "OUTF_14", "Goodfella"},      {"PLR15", "OUTF_15", "Wiseguy"},
    };
    constexpr int kOutfitGlobal = 0x215;  // the wardrobe's outfit index
    constexpr int kPlayerCharGlobal = 0x21C; // the player's char, as the main script keeps it (the wardrobe passes it)

    // Saving anywhere (docs/LCS.md "Outfits and saving anywhere"): a save point's script (MAIN.SCM 0x177A3) sets
    // global 6 to 1 and copies the safehouse's restart point (globals 0x219..0x21B) to globals 7..9 before its save menu;
    // after a load the main script (0x7155) copies 7..9 back to 0x219.. and puts the player there. The trainer's save
    // sets 7..9 to where the player stands, so the game loads there (from the street, the safehouse's point put him in
    // the empty shell of Toni's flat, whose inside only exists after its door's script swapped the buildings).
    constexpr int kSavedGlobal = 6, kRestartGlobal = 7; // 1 after a save point's save; the point x, y, z
    // After a load the script (0x48630) calls the safehouse's routine with global 0xD3 (the safehouse he is in, -1
    // outside one): it hides the radar, and only a safehouse's own part shows it again. It then sets 0x45C (in a
    // safehouse) to 1. A game saved from the trainer outside a safehouse comes back with 0xD3 -1, 0x45C 1 and the radar
    // hidden for good; the trainer shows the radar again and clears 0x45C - only in the first seconds after a load:
    // walking into Toni's flat passes through the same state (0x45C 1, the radar hidden, 0xD3 still -1 until the
    // flat's routine ends), and clearing 0x45C there broke the flat (no door out, no wardrobe, no save; 2026-12-13).
    constexpr int kSafehouseGlobal = 0xD3, kInSafehouseGlobal = 0x45C;
    constexpr uint32_t kRadarHidden = 0x003D9E08u;
    constexpr uint32_t kAfterLoadMs = 10000u; // the window after a load (game milliseconds)
    constexpr uint32_t kStuckMs = 2000u;      // how long the state must hold before the trainer acts
    constexpr int kFlatSwappedGlobal = 0x46B; // 1 while the flat's inside is swapped in (its door's script, 0xD860)
    uint32_t g_loadedAt = 0;  // the game clock when a load was seen
    bool g_afterLoad = false; // within kAfterLoadMs of it, the radar not yet seen to

    // Toni's flat in Saint Mark's is the only safehouse with an inside: its door's script (MAIN.SCM 0xD860) swaps two
    // buildings for the inside (0x03BB) and sets the area. Taken back there from the street he lands in the empty shell
    // below its floor; the door script's own steps (its enter routine 0xD795, the light 0xD7D1, the swaps, global
    // 0x46B) put him on the floor in area 1, but the rooms stayed dark and bare. A mission started in the flat brings
    // him back outside its door instead: the alley floor beside the row of outfit pickups MAIN.SCM 0x1704A.. places
    // at x 1148.87, y -247..-237 (z 16.96). Not on that row: landed on its first pickup he took it - a new player ped,
    // a 6 s stall and a trip back inside. Other spots nearby land on roofs (ground found at z 21..45).
    constexpr uint32_t kCurrArea = 0x003D8430u; // CGame::currArea (0 outdoors; saved at +0xC of the simple variables)
    constexpr float kFlatX = 1138.8f, kFlatY = -242.4f, kFlatDoorX = 1151.2f, kFlatDoorY = -247.0f;
    // TheCamera (docs/LCS.md "Mouse camera"): the active CCam's mode, 4 behind him on foot, 18 behind his vehicle
    constexpr uint32_t kTheCamera = 0x0043BBF0u, kActiveCam = 0x10Cu, kCam0 = 0x220u, kCamStride = 0x2B0u, kCamMode = 0x40u;
    constexpr uint32_t kCamFollowPed = 4u, kCamFollowCar = 18u;

    // The story missions: their index in the mission table (LOAD_AND_LAUNCH_MISSION_INTERNAL's n) and their text key,
    // found from MAIN.SCM's mission table and each mission's first key (docs/LCS.md "Missions"), in each giver's order:
    // Vincenzo, Salvatore (Portland), JD, Ma Cipriani, Maria, Salvatore (Staunton), Ray, Donald Love, Ned Burner,
    // Salvatore (Shoreside), Donald Love (Shoreside), Toshiko - the story's 70.
    // x, y, z: where a failed mission restarts - each giver's script sets it (0x0593) just before it launches the
    // mission (MAIN.SCM's dispatch block 0x268B5..0x28CDF; docs/LCS.md "Missions"). Where the player is put to start
    // it is kGiverMarkers below; a giver missing there starts it at this point.
    struct MissionDef
    {
        int index;
        const char *key;
        float x, y, z;
    };
    constexpr MissionDef kStoryMissions[] = {
        {9, "VIC1", 1030.6f, -650.2f, 15.1f},
        {48, "VIC2", 1142.0f, -1103.0f, 10.7f},
        {49, "VIC3", 1142.0f, -1103.0f, 10.7f},
        {50, "VIC4", 1142.0f, -1103.0f, 10.7f},
        {51, "VIC5", 1142.0f, -1103.0f, 10.7f},
        {52, "VIC6", 1142.0f, -1103.0f, 10.7f},
        {53, "VIC7", 1142.0f, -1103.0f, 10.7f},
        {54, "SAL1", 1379.0f, -301.0f, 48.5f},
        {55, "SAL2", 1379.0f, -301.0f, 48.5f},
        {56, "SAL3", 1379.0f, -301.0f, 48.5f},
        {57, "SAL4", 1379.0f, -301.0f, 48.5f},
        {58, "SAL5", 1379.0f, -301.0f, 48.5f},
        {59, "SAL6", 1379.0f, -301.0f, 48.5f},
        {60, "SAL7", 1379.0f, -301.0f, 48.5f},
        {61, "SAL8", 1379.0f, -301.0f, 48.5f},
        {63, "JDT1", 908.1f, -414.0f, 14.0f},
        {64, "JDT2", 908.1f, -414.0f, 14.0f},
        {65, "JDT3", 908.1f, -414.0f, 14.0f},
        {66, "JDT4", 908.1f, -414.0f, 14.0f},
        {67, "JDT5", 908.1f, -414.0f, 14.0f},
        {68, "JDT6", 908.1f, -414.0f, 14.0f},
        {69, "JDT7", 908.1f, -414.0f, 14.0f},
        {70, "JDT8", 908.1f, -414.0f, 14.0f},
        {71, "MAC1", 1199.0f, -344.0f, 24.0f},
        {72, "MAC2", 1199.0f, -344.0f, 24.0f},
        {73, "MAC3", 1199.0f, -344.0f, 24.0f},
        {74, "MAC4", 1199.0f, -344.0f, 24.0f},
        {75, "MAC5", 1199.0f, -344.0f, 24.0f},
        {76, "MAR1", 1128.8f, -475.7f, 19.8f},
        {77, "MAR2", 1128.8f, -475.7f, 19.8f},
        {78, "MAR3", 1128.8f, -475.7f, 19.8f},
        {79, "MAR4", 1128.8f, -475.7f, 19.8f},
        {80, "MAR5", 1128.8f, -475.7f, 19.8f},
        {81, "SALS2", 262.1f, -486.7f, 26.2f},
        {82, "SALS1", 50.3f, -973.3f, 25.0f},
        {83, "SALS3", 309.5f, 93.0f, 14.9f},
        {84, "SALS4", 195.3f, -1406.4f, 26.5f},
        {85, "SALS5", 241.7f, -123.4f, 21.2f},
        {86, "SALS6", -93.2f, -510.4f, 16.0f},
        {87, "RAYS1", -111.0f, -330.0f, 15.0f},
        {88, "RAYS2", -111.0f, -330.0f, 15.0f},
        {89, "RAYS3", -111.0f, -330.0f, 15.0f},
        {90, "RAYS4", -111.0f, -330.0f, 15.0f},
        {91, "RAYS5", -111.0f, -330.0f, 15.0f},
        {92, "DONS1", 200.0f, -1517.0f, 25.0f},
        {93, "DONS2", 200.0f, -1517.0f, 25.0f},
        {94, "DONS3", 200.0f, -1517.0f, 25.0f},
        {95, "DONS4", 200.0f, -1517.0f, 25.0f},
        {96, "DONS5", 200.0f, -1517.0f, 25.0f},
        {97, "DONS6", 200.0f, -1517.0f, 25.0f},
        {98, "DONS7", 200.0f, -1517.0f, 25.0f},
        {99, "NEDS1", 34.0f, -1140.0f, 25.0f},
        {100, "NEDS2", 34.0f, -1140.0f, 25.0f},
        {101, "NEDS3", 34.0f, -1140.0f, 25.0f},
        {102, "NEDS4", 34.0f, -1140.0f, 25.0f},
        {103, "SALH1", 1379.0f, -301.0f, 48.5f},
        {104, "SALH2", -1242.5f, -54.5f, 56.5f},
        {105, "SALH3", -1242.5f, -54.5f, 56.5f},
        {106, "SALH4", -1242.5f, -54.5f, 56.5f},
        {107, "SALH5", 1379.0f, -301.0f, 48.5f},
        {108, "DONH1", -972.1f, -187.0f, 33.0f},
        {109, "DONH2", -972.1f, -187.0f, 33.0f},
        {110, "DONH3", -972.1f, -187.0f, 33.0f},
        {111, "DONH4", -972.1f, -187.0f, 33.0f},
        {112, "DONH5", -972.1f, -187.0f, 33.0f},
        {113, "DONH6", -349.0f, 235.0f, 59.0f},
        {114, "TOSH1", 310.0f, -1373.0f, 25.0f},
        {115, "TOSH2", 310.0f, -1373.0f, 25.0f},
        {116, "TOSH3", 310.0f, -1373.0f, 25.0f},
        {117, "TOSH4", 310.0f, -1373.0f, 25.0f},
    };
    // Each giver's marker, where walking in starts the mission: the point its script (VICGOV, SALGOV, ...) waits for
    // the player at (the locals before its locate loop, MAIN.SCM 0x26811..0x28BFE). Salvatore's routine (0x83D1) puts
    // him there too, after the opening camera, facing 90 degrees. Started from the restart point instead, Driving Mr.
    // Leone began 140 m down the hill from Salvatore, who drove off to be caught. z -100: the ground.
    struct GiverMarker
    {
        int first, last; // the missions' indices
        float x, y, z;
    };
    constexpr GiverMarker kGiverMarkers[] = {
        {48, 53, 1127.2f, -1108.3f, -100.0f},  // Vincenzo
        {54, 61, 1455.7f, -187.3f, 55.3f},     // Salvatore (Portland)
        {62, 70, 895.1f, -425.6f, 13.9f},      // JD
        {71, 75, 1219.8f, -319.7f, 27.4f},     // Ma Cipriani
        {76, 80, 1116.4f, -481.2f, -100.0f},   // Maria
        {87, 91, -174.9f, -314.9f, -100.0f},   // Ray
        {99, 102, 18.1f, -1125.3f, 26.45f},    // Ned Burner
        {103, 103, 1455.7f, -187.3f, 55.3f},   // Salvatore's first Shoreside job, given in Portland
        {107, 107, 1455.7f, -187.3f, 55.3f},   // and his last
        {114, 117, 323.1f, -1360.8f, 27.43f},  // Toshiko
    };
    std::unordered_map<int, int> g_vehicleClass; // model -> class (0 car, 1 boat, 5 bike, ...)

    struct Saved
    {
        bool valid = false;
        float x = 0, y = 0, z = 0;
    };
    Saved g_saved; // game thread
    // where a mission started from the trainer took the player from, and its state: 0 none, 1 launched (waiting for
    // the mission-running byte), 2 running, 3 ended (going back after a moment), 4 fading out before the move - game
    // thread
    Saved g_missionReturn;
    int g_missionReturnState = 0;
    double g_missionFadeAt = 0.0; // state 4: when the fade out began
    bool g_missionFromFlat = false; // started inside Toni's flat: back outside its door
    constexpr int kReturnFadeOutMs = 700, kReturnFadeInMs = 800; // and half a second all black between
    double missionClock()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    double g_missionEndedAt = 0.0, g_missionAliveSince = 0.0;
    std::atomic<bool> g_hasSaved{false};

    std::string fmt(const char *format, ...)
    {
        char buffer[256];
        va_list args;
        va_start(args, format);
        std::vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
        return buffer;
    }

    uint32_t rd32(const uint8_t *ram, uint32_t a)
    {
        uint32_t v;
        std::memcpy(&v, ram + (a & kRamMask), 4);
        return v;
    }
    void wr32(uint8_t *ram, uint32_t a, uint32_t v) { std::memcpy(ram + (a & kRamMask), &v, 4); }
    float rdf(const uint8_t *ram, uint32_t a)
    {
        float v;
        std::memcpy(&v, ram + (a & kRamMask), 4);
        return v;
    }
    void wrf(uint8_t *ram, uint32_t a, float v) { std::memcpy(ram + (a & kRamMask), &v, 4); }
    bool inRam(uint32_t a) { return a >= 0x00100000u && a < 0x02000000u; }

    uint32_t player(const uint8_t *ram)
    {
        const uint32_t ped = ram ? rd32(ram, kPlayerPed) : 0u;
        return inRam(ped) ? ped : 0u;
    }
    uint32_t vehicleOf(const uint8_t *ram, uint32_t ped)
    {
        const uint32_t car = rd32(ram, ped + kPedVehicle);
        return ped && (rd32(ram, ped + kPedDriving) & 0xFFu) && inRam(car) ? car : 0u;
    }
    bool alive(const uint8_t *ram, uint32_t ped) { return ped && rdf(ram, ped + kPedHealth) > 0.0f; }

    // A pool object's script handle: its index << 8 | its flags byte (CPool::GetIndex; GetAt 0x112068 checks it).
    int32_t handleOf(const uint8_t *ram, uint32_t poolPtr, uint32_t size, uint32_t object)
    {
        const uint32_t pool = rd32(ram, poolPtr);
        const uint32_t base = rd32(ram, pool), flags = rd32(ram, pool + 4);
        const uint32_t index = (object - base) / size;
        return static_cast<int32_t>(index << 8 | ram[(flags + index) & kRamMask]);
    }
    int32_t charHandle(const uint8_t *ram, uint32_t ped) { return handleOf(ram, kPedPool, kPedSize, ped); }
    int32_t carHandle(const uint8_t *ram, uint32_t car) { return handleOf(ram, kVehiclePool, kVehicleSize, car); }

    bool modelLoaded(const uint8_t *ram, int model)
    {
        const uint32_t info = rd32(ram, kStreamInfo);
        return inRam(info) && ram[(info + static_cast<uint32_t>(model) * 0x14u + 0xCu) & kRamMask] == 1;
    }

    // A notice in the menus' language (ui/i18n.h): the whole text, or its English pattern with the name / number in it
    // put back. The control channel's answers stay English (the test tools read them); the log too.
    std::string shown(const std::string &text)
    {
        if (!ui::i18n::spanish())
            return text;
        if (const std::string &whole = ui::i18n::tr(text); &whole != &text && whole != text)
            return whole;
        auto starts = [&](const char *p) { return text.rfind(p, 0) == 0; };
        auto ends = [&](const char *p) {
            const size_t n = std::strlen(p);
            return text.size() >= n && text.compare(text.size() - n, n, p) == 0;
        };
        const auto T = [](const std::string &e) { return ui::i18n::tr(e); };
        if (const size_t at = text.find(" on at "); at != std::string::npos) // Freeze time on at 12:30
            return T(text.substr(0, at)) + ": " + T("on (notice)") + " " + T("at (time)") + " " + text.substr(at + 7);
        if (ends(" on"))
            return T(text.substr(0, text.size() - 3)) + ": " + T("on (notice)");
        if (ends(" off"))
            return T(text.substr(0, text.size() - 4)) + ": " + T("off (notice)");
        if (starts("$") && ends(" added"))
            return T("Added") + " " + text.substr(0, text.size() - 6);
        if (starts("Wanted level "))
        {
            std::string rest = text.substr(13);
            if (const size_t p = rest.find(" (this mission allows at most "); p != std::string::npos)
                rest = rest.substr(0, p) + " (" + T("this mission allows at most") + " " + rest.substr(p + 30);
            return T("Wanted level") + " " + rest;
        }
        if (starts("Weapon ") && ends(" given"))
            return T("Weapon") + " " + T(text.substr(7, text.size() - 13)) + " " + T("given (set)");
        if (ends(" given"))
            return T(text.substr(0, text.size() - 6)) + " " + T("given (weapon)");
        if (ends(" spawned"))
            return text.substr(0, text.size() - 8) + " " + T("spawned");
        if (starts("Teleported to "))
            return T("Teleported to") + " " + T(text.substr(14));
        if (starts("Position saved "))
            return T("Position saved") + " " + text.substr(15);
        if (starts("Time "))
            return T("Time") + " " + text.substr(5);
        if (starts("Outfit: ")) // the outfit's name is the game's own text, already in the player's language
            return T("Outfit") + ": " + text.substr(8);
        if (starts("Weather: "))
            return T("Weather") + ": " + T(text.substr(9));
        if (starts("Game speed "))
            return T("Game speed") + " " + text.substr(11);
        return text;
    }

    void post(const std::string &english)
    {
        const std::string text = shown(english);
        std::lock_guard<std::mutex> lock(g_noticesMutex);
        g_notices.push_back({text, tr::now(), false});
        if (g_notices.size() > 16)
            g_notices.erase(g_notices.begin());
        std::fprintf(stderr, "[trainer] %s\n", english.c_str());
    }

    void queue(std::function<bool(uint8_t *, Scm &, std::string &)> build, ps2control::Reply reply = {},
               std::vector<int> models = {})
    {
        std::lock_guard<std::mutex> lock(g_actionsMutex);
        g_actions.push_back({std::move(build), std::move(reply), std::move(models)});
    }

    void queueSteps(std::vector<Step> steps)
    {
        std::lock_guard<std::mutex> lock(g_stepsMutex);
        g_steps.insert(g_steps.end(), steps.begin(), steps.end());
    }

    // ---- Scripts on the game's VM -------------------------------------------------------------------------------
    bool Running::active(const uint8_t *ram) const
    {
        return slot && rd32(ram, slot + kScriptId) == id && ram[(slot + kScriptActive) & kRamMask] != 0;
    }

    void unlink(uint8_t *ram, uint32_t s, uint32_t head) // FUN_0010A1B8
    {
        const uint32_t next = rd32(ram, s), prev = rd32(ram, s + 4);
        if (prev)
            wr32(ram, prev, next);
        else
            wr32(ram, head, next);
        if (next)
            wr32(ram, next + 4, prev);
    }
    void linkAtHead(uint8_t *ram, uint32_t s, uint32_t head) // FUN_0010A1F0
    {
        const uint32_t first = rd32(ram, head);
        wr32(ram, s + 4, 0);
        wr32(ram, s, first);
        if (first)
            wr32(ram, first + 4, s);
        wr32(ram, head, s);
    }

    // CTheScripts::StartNewScript (0x10A210) done from the host, with the code in the script's own locals: take an
    // idle script, Init it (0x109A88: every field it sets is 0 but the death / arrest check), point its IP at the code
    // and put it at the head of the active list. Game thread, between frames only.
    Running startScript(uint8_t *ram, const std::vector<uint8_t> &code)
    {
        const uint32_t space = rd32(ram, kScriptSpacePtr);
        const uint32_t s = rd32(ram, kIdleScripts);
        if (!space || !inRam(s) || code.size() > kCodeMax)
            return {};
        unlink(ram, s, kIdleScripts);
        const uint32_t id = rd32(ram, kNextScriptId);
        wr32(ram, kNextScriptId, id + 1);
        std::memset(ram + (s & kRamMask), 0, kScriptSize);
        wr32(ram, s + kScriptId, id);
        std::memcpy(ram + ((s + kScriptName) & kRamMask), "trainer", 8);
        ram[(s + kScriptDeathArrest) & kRamMask] = 0; // not a mission: no death / arrest handling
        std::memcpy(ram + ((s + kCodeOffset) & kRamMask), code.data(), code.size());
        wr32(ram, s + kScriptIp, s + kCodeOffset - space); // (an offset below ScriptSpace: 32-bit wrap-around)
        linkAtHead(ram, s, kActiveScripts);
        ram[(s + kScriptActive) & kRamMask] = 1;
        return {s, id};
    }

    // A trainer script that has not run yet back to the idle list (the game paused before running it).
    void cancelScript(uint8_t *ram, const Running &r)
    {
        if (!r.active(ram))
            return;
        unlink(ram, r.slot, kActiveScripts);
        linkAtHead(ram, r.slot, kIdleScripts);
        ram[(r.slot + kScriptActive) & kRamMask] = 0;
    }

    // ---- Names from the game's text -----------------------------------------------------------------------------
    std::string keyAt(const uint8_t *ram, uint32_t a)
    {
        std::string key;
        for (uint32_t k = 0; k < 8; ++k)
        {
            const char c = static_cast<char>(ram[(a + k) & kRamMask]);
            if (!c)
                break;
            key += c;
        }
        return key;
    }

    // The game's text to UTF-8; its ~x~ formatting tokens dropped. Accented letters are its own codes: Latin-1 less
    // 0x40 (0x80..0xBF: 0xB3 o acute, 0xB1 n tilde, 0x81 A acute - the Spanish text, 2026-11-16); other codes above
    // 0x7F are the font's own symbols, left out.
    std::string textAt(const uint8_t *ram, uint32_t a)
    {
        std::string out;
        bool token = false;
        for (int n = 0; n < 64; ++n, a += 2)
        {
            uint16_t c = static_cast<uint16_t>(ram[a & kRamMask] | (ram[(a + 1) & kRamMask] << 8));
            if (c >= 0x80 && c < 0xC0)
                c = static_cast<uint16_t>(c + 0x40);
            else if (c >= 0xC0 && c < 0x100)
                continue;
            if (!c)
                break;
            if (c == '~')
            {
                token = !token;
                continue;
            }
            if (token)
                continue;
            if (c < 0x80)
                out += static_cast<char>(c);
            else if (c < 0x800)
            {
                out += static_cast<char>(0xC0 | (c >> 6));
                out += static_cast<char>(0x80 | (c & 0x3F));
            }
            else
            {
                out += static_cast<char>(0xE0 | (c >> 12));
                out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (c & 0x3F));
            }
        }
        return out;
    }

    std::string capitalised(std::string key) // PONTOON -> Pontoon
    {
        std::transform(key.begin() + (key.empty() ? 0 : 1), key.end(), key.begin() + (key.empty() ? 0 : 1),
                       [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        return key;
    }

    constexpr uint32_t kMiGameName = 0x2Eu; // vehicle model info: the game name, a key of the text (8 chars)

    // Game thread: the name lists, once the game's text and models are in memory (again if the text is reloaded).
    void refreshNames(const uint8_t *ram)
    {
        const uint32_t text = rd32(ram, kText);
        if (!inRam(text))
            return;
        const uint32_t entries = rd32(ram, text);
        const uint32_t count = static_cast<uint16_t>(rd32(ram, text + 4));
        if (!inRam(entries) || !count || entries == g_namesFrom || g_runFrames % 60 != 0)
            return;
        const uint32_t infos = rd32(ram, kModelInfos), models = rd32(ram, kModelCount);
        if (!inRam(infos) || !models || models > 10000)
            return;
        std::unordered_map<std::string, std::string> names;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t e = entries + i * 12;
            names.emplace(keyAt(ram, e + 4), textAt(ram, rd32(ram, e)));
        }
        auto lookup = [&](const std::string &key, const std::string &fallback) {
            const auto it = names.find(key);
            return it != names.end() && !it->second.empty() ? it->second : fallback;
        };
        std::vector<Entry> vehicles;
        std::unordered_map<int, int> classes;
        for (uint32_t id = 0; id < models; ++id)
        {
            const uint32_t mi = rd32(ram, infos + id * 4);
            if (!inRam(mi) || ram[(mi + kMiType) & kRamMask] != 6)
                continue;
            const int cls = static_cast<int>(rd32(ram, mi + kMiClass));
            const std::string key = keyAt(ram, mi + kMiGameName);
            // CREATE_CAR makes cars, boats and bikes. Class 4 (planes: the airport's AEROPL and a second DODO, 200 / 201)
            // and 3 (helicopters, 198 / 199) stay out: a class-4 Dodo made this way carries the player standing on its
            // wing. (The car-class Dodo, 164, is in the list; LCS gives it no engine and no lift - docs/LCS.md "Dodo".)
            if (cls != 0 && cls != 1 && cls != 5)
                continue;
            // models 211..216 (RC planes, helicopters) are leftovers with no text: left out
            if (key.empty() || names.find(key) == names.end())
                continue;
            vehicles.push_back({lookup(key, capitalised(key)), static_cast<int>(id)});
            classes[static_cast<int>(id)] = cls;
        }
        std::sort(vehicles.begin(), vehicles.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
        for (size_t k = 0; k < vehicles.size(); ++k) // models sharing a name (police and taxi variants): numbered
        {
            size_t end = k + 1;
            while (end < vehicles.size() && vehicles[end].name == vehicles[k].name)
                ++end;
            if (end - k > 1)
                for (size_t n = k; n < end; ++n)
                    vehicles[n].name += fmt(" (%zu)", n - k + 1);
            k = end - 1;
        }
        std::vector<Entry> landmarks;
        for (size_t k = 0; k < std::size(kLandmarks); ++k)
            landmarks.push_back({lookup(kLandmarks[k].zoneKey, kLandmarks[k].fallback), static_cast<int>(k)});
        std::sort(landmarks.begin(), landmarks.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });

        std::vector<Entry> story;
        for (const MissionDef &m : kStoryMissions)
            story.push_back({lookup(m.key, m.key), m.index});
        std::vector<Entry> outfits;
        for (size_t k = 0; k < std::size(kOutfits); ++k)
            outfits.push_back({lookup(kOutfits[k].key, kOutfits[k].fallback), static_cast<int>(k)});

        std::lock_guard<std::mutex> lock(g_namesMutex);
        g_storyNames = std::move(story);
        g_outfitNames = std::move(outfits);
        g_vehicleNames = std::move(vehicles);
        g_vehicleClass = std::move(classes);
        g_landmarkNames = std::move(landmarks);
        if (!g_vehicleNames.empty()) // the text loads before the models register: until they do, again
            g_namesFrom = entries;
    }

    std::string nameOf(const std::vector<Entry> &list, int id, const std::string &fallback)
    {
        std::lock_guard<std::mutex> lock(g_namesMutex);
        for (const Entry &e : list)
            if (e.id == id)
                return e.name;
        return fallback;
    }

    // ---- Weapons (guest calls) ------------------------------------------------------------------------------------
    uint32_t weaponInfo(const uint8_t *ram, uint32_t type)
    {
        const uint32_t table = rd32(ram, kWeaponInfoPtr);
        if (!inRam(table) || !inRam(rd32(ram, table + 4)) || type > 36)
            return 0;
        return rd32(ram, table + 4) + type * kWeaponInfoSize;
    }

    // The weapons' models (one or two: the remote grenades' detonator, the minigun's second part), from the table.
    std::vector<uint32_t> weaponModels(int type)
    {
        std::vector<uint32_t> out;
        if (const uint32_t info = g_rdram ? weaponInfo(g_rdram, static_cast<uint32_t>(type)) : 0u)
            for (uint32_t off : {0x60u, 0x64u})
            {
                const int32_t m = static_cast<int32_t>(rd32(g_rdram, info + off));
                if (m > 0 && m < 0x4000)
                    out.push_back(static_cast<uint32_t>(m));
            }
        return out;
    }

    // Weapons given as the cheats give them: every model requested, one load, the weapons, the models released.
    void queueWeapons(const std::vector<std::pair<int, int>> &list, int select, const std::string &notice)
    {
        std::vector<uint32_t> all;
        for (const auto &[type, ammo] : list)
            for (uint32_t m : weaponModels(type))
                if (std::find(all.begin(), all.end(), m) == all.end())
                    all.push_back(m);
        std::vector<Step> steps;
        for (uint32_t m : all)
            steps.push_back({kRequestModel, false, m, 1u});
        steps.push_back({kLoadRequested, false, 0u});
        for (const auto &[type, ammo] : list)
            steps.push_back({kGiveWeapon, true, 0u, static_cast<uint32_t>(type), static_cast<uint32_t>(ammo), 1u});
        if (select > 0)
            steps.push_back({kSetCurrentWeapon, true, 0u, static_cast<uint32_t>(select)});
        for (uint32_t m : all)
            steps.push_back({kModelDeletable, false, m});
        steps.back().notice = notice;
        queueSteps(std::move(steps));
    }

    // ---- The held toggles ---------------------------------------------------------------------------------------
    // Every frame: values written directly. Every 10 running frames: one script for the commands that must be
    // repeated (a mission, death or arrest can reset them).
    void holdValues(uint8_t *ram, uint32_t ped)
    {
        if (tr::toggle(tr::GodMode))
        {
            const float most = static_cast<float>(ram[kMaxHealth]);
            if (rdf(ram, ped + kPedHealth) > 0.0f && rdf(ram, ped + kPedHealth) < most)
                wrf(ram, ped + kPedHealth, most);
        }
        const bool unlimited = tr::toggle(tr::UnlimitedAmmo), noReload = tr::toggle(tr::NoReload);
        if (unlimited || noReload)
            for (int s = 0; s < kSlots; ++s)
            {
                const uint32_t slot = ped + kPedWeapons + static_cast<uint32_t>(s) * kSlotSize;
                const uint32_t type = rd32(ram, slot);
                const uint32_t info = type ? weaponInfo(ram, type) : 0u;
                if (!info || rd32(ram, info) == 0u) // melee
                    continue;
                if (unlimited && rd32(ram, slot + 0xC) < kMaxAmmo)
                    wr32(ram, slot + 0xC, kMaxAmmo);
                const uint32_t clip = rd32(ram, info + 0x10), total = rd32(ram, slot + 0xC);
                if (noReload && clip > 1 && clip < 10000 && rd32(ram, slot + 8) < std::min(clip, total))
                    wr32(ram, slot + 8, std::min(clip, total));
            }
        // Freeze time: the clock's last tick kept at now, so no minute passes. (The first version set the time of day
        // again every 10 frames: the minutes went back each time, and CWeather::Update (0x324C50) takes the hour's
        // fraction going back for a new hour - the weather moved on to the next one each time, the user's report.)
        if (tr::toggle(tr::FreezeTime))
            wr32(ram, kClockLastTick, rd32(ram, kGameClock));
        if (tr::toggle(tr::VehicleInvincible))
            if (const uint32_t car = vehicleOf(ram, ped))
                if (rdf(ram, car + kVehHealth) < 1000.0f)
                    wrf(ram, car + kVehHealth, 1000.0f);
    }

    void tick(uint8_t *ram, uint32_t ped)
    {
        const bool refresh = g_runFrames % 120 == 0; // the commands that stick: every 2 s at 60 fps
        Scm code;
        if (tr::toggle(tr::GodMode) && refresh)
            code.op(SET_CHAR_PROOFS).i(charHandle(ram, ped)).b(true).b(true).b(true).b(true).b(true);
        if (tr::toggle(tr::NeverWanted) && rd32(ram, ped + kPedWanted) != 0)
            code.op(CLEAR_WANTED_LEVEL).player();
        if (refresh)
        {
            if (tr::toggle(tr::InfiniteSprint))
                code.op(SET_PLAYER_NEVER_GETS_TIRED).player().b(true);
            if (tr::toggle(tr::FastReload))
                code.op(SET_PLAYER_FAST_RELOAD).player().b(true);
            if (tr::toggle(tr::PoliceIgnore))
                code.op(SET_POLICE_IGNORE_PLAYER).player().b(true);
            if (tr::toggle(tr::EveryoneIgnores))
                code.op(SET_EVERYONE_IGNORE_PLAYER).player().b(true);
        }
        const uint32_t car = vehicleOf(ram, ped);
        if (tr::toggle(tr::VehicleInvincible) && car && (car != g_protectedCar || refresh))
        {
            const int32_t h = carHandle(ram, car);
            code.op(SET_CAR_PROOFS).i(h).b(true).b(true).b(true).b(true).b(true);
            code.op(SET_UPSIDEDOWN_CAR_NOT_DAMAGED).i(h).b(true);
            g_protectedCar = car;
        }
        if (!code.empty())
            g_tickScript = startScript(ram, code.finished());
    }

    // What turning a toggle on or off does at once.
    void applyToggle(Toggle t, bool on)
    {
        queue([t, on](uint8_t *ram, Scm &code, std::string &notice) {
            static const char *const names[tr::ToggleCount] = {
                "God mode", "Never wanted", "Unlimited ammo", "No reload", "Infinite sprint", "Fast reload",
                "Police ignore you", "Everyone ignores you", "Vehicle invincibility", "Get into spawned vehicles",
                "Freeze time", "Free camera", "Hide HUD"};
            notice = std::string(names[t]) + (on ? " on" : " off");
            const uint32_t ped = player(ram);
            switch (t)
            {
            case tr::GodMode:
                code.op(SET_CHAR_PROOFS).i(charHandle(ram, ped)).b(on).b(on).b(on).b(on).b(on);
                if (on)
                    wrf(ram, ped + kPedHealth, static_cast<float>(ram[kMaxHealth]));
                break;
            case tr::NeverWanted:
                if (on)
                    code.op(CLEAR_WANTED_LEVEL).player();
                break;
            case tr::InfiniteSprint: code.op(SET_PLAYER_NEVER_GETS_TIRED).player().b(on); break;
            case tr::FastReload: code.op(SET_PLAYER_FAST_RELOAD).player().b(on); break;
            case tr::PoliceIgnore: code.op(SET_POLICE_IGNORE_PLAYER).player().b(on); break;
            case tr::EveryoneIgnores: code.op(SET_EVERYONE_IGNORE_PLAYER).player().b(on); break;
            case tr::VehicleInvincible:
                g_protectedCar = 0;
                if (const uint32_t car = vehicleOf(ram, ped)) // the tick protects it; off gives it its damage back
                {
                    const int32_t h = carHandle(ram, car);
                    code.op(SET_CAR_PROOFS).i(h).b(on).b(on).b(on).b(on).b(on);
                    code.op(SET_UPSIDEDOWN_CAR_NOT_DAMAGED).i(h).b(on);
                }
                break;
            case tr::FreezeTime:
                g_frozenHour = static_cast<int>(rd32(ram, kClockHours) & 0xFF);
                g_frozenMinute = static_cast<int>(rd32(ram, kClockMinutes) & 0xFF);
                if (on)
                    notice += fmt(" at %02d:%02d", g_frozenHour, g_frozenMinute);
                break;
            default: break;
            }
            return true;
        });
    }

    // ---- The game thread's queue ----------------------------------------------------------------------------------
    void finish(Pending &p, bool ok, const std::string &why = {})
    {
        const std::string text = ok ? p.notice : why;
        if (!text.empty())
            post(text);
        if (p.action.reply)
            p.action.reply(ok ? "ok " + p.notice : "error " + why);
    }

    // In order, until one starts a script: the next waits until it has run (a frame), so an action sees what the ones
    // before it did and a control-channel answer queued last comes after all of them.
    void runActions(uint8_t *ram, uint32_t ped)
    {
        for (;;)
        {
            Action a;
            if (g_loading.active)
            {
                if (!g_loading.requested) // (again, after a pause took the request back out)
                {
                    Scm request;
                    for (int m : g_loading.action.models)
                        request.op(REQUEST_MODEL).i(m);
                    g_loading.script = startScript(ram, request.finished());
                    g_loading.requested = g_loading.script.slot != 0;
                    return;
                }
                const bool loaded = std::all_of(g_loading.action.models.begin(), g_loading.action.models.end(),
                                                [ram](int m) { return modelLoaded(ram, m); });
                if (!loaded && g_runFrames < g_loading.deadline)
                    return;
                a = std::move(g_loading.action);
                g_loading.active = false;
                if (!loaded)
                {
                    Scm release;
                    for (int m : a.models)
                        release.op(MARK_MODEL_AS_NO_LONGER_NEEDED).i(m);
                    startScript(ram, release.finished());
                    Pending p{{}, std::move(a), {}};
                    finish(p, false, "Could not load it: the game's memory for models is full here (leave the area or "
                                     "lose some spawned vehicles first)");
                    return;
                }
                a.models.clear();
            }
            else
            {
                std::lock_guard<std::mutex> lock(g_actionsMutex);
                if (g_actions.empty())
                    return;
                a = std::move(g_actions.front());
                g_actions.pop_front();
            }
            if (!a.models.empty())
            {
                g_loading = {true, false, std::move(a), g_runFrames + kLoadFrames, {}};
                continue;
            }
            Pending p{{}, std::move(a), {}};
            Scm code;
            std::string notice;
            if (!alive(ram, ped))
            {
                finish(p, false, "Not now: the player is down");
                continue;
            }
            if (!p.action.build(ram, code, notice))
            {
                finish(p, false, notice);
                continue;
            }
            p.notice = notice;
            if (code.empty())
            {
                finish(p, true);
                continue;
            }
            const std::vector<uint8_t> bytes = code.finished();
            p.script = startScript(ram, bytes);
            if (!p.script.slot)
            {
                finish(p, false, bytes.size() > kCodeMax ? "Internal error: script too long" : "The game's script slots are all in use");
                continue;
            }
            g_pending.push_back(std::move(p));
            return;
        }
    }

    // ---- Actions ----------------------------------------------------------------------------------------------------
    void notAvailable() { post("Not available in Liberty City Stories yet"); }

    // The vehicle commands need the player in one (a vehicle command on no vehicle stops the script for good).
    void vehicleAction(const char *done, std::function<void(uint8_t *, uint32_t, int32_t, Scm &)> body)
    {
        queue([done, body](uint8_t *ram, Scm &code, std::string &notice) {
            const uint32_t car = vehicleOf(ram, player(ram));
            if (!car)
                return (notice = "Not in a vehicle", false);
            body(ram, car, carHandle(ram, car), code);
            notice = done;
            return true;
        });
    }

    float headingDegrees(const uint8_t *ram, uint32_t car) // from the matrix's forward vector
    {
        const float fx = rdf(ram, car + kVehForward), fy = rdf(ram, car + kVehForward + 4);
        return std::atan2(-fx, fy) * 57.29578f;
    }

    // The scene loaded around the spot, then onto the ground there (z -100) or the height given. SET_CHAR_COORDINATES
    // moves the vehicle when the player drives one.
    void moveTo(uint8_t *ram, Scm &code, float x, float y, float z)
    {
        code.op(LOAD_SCENE).f(x).f(y).f(z < -99.0f ? 20.0f : z);
        code.op(SET_CHAR_COORDINATES).i(charHandle(ram, player(ram))).f(x).f(y).f(z);
    }

    std::vector<std::string> words(const std::string &args)
    {
        std::istringstream in(args);
        std::vector<std::string> out;
        for (std::string w; in >> w;)
            out.push_back(w);
        return out;
    }

    std::string listReply(const std::vector<Entry> &list)
    {
        std::string out = "ok";
        for (const Entry &e : list)
            out += fmt(" %d:", e.id) + e.name + ";";
        return out;
    }

    // Control channel: trainer <command> [arg]. Scripted actions answer once the game has run them.
    void command(const std::string &args, ps2control::Reply reply)
    {
        static const std::pair<const char *, Toggle> kToggleNames[] = {
            {"god", tr::GodMode},          {"wanted", tr::NeverWanted},      {"ammo", tr::UnlimitedAmmo},
            {"reload", tr::NoReload},      {"sprint", tr::InfiniteSprint},   {"fastreload", tr::FastReload},
            {"police", tr::PoliceIgnore},  {"ignore", tr::EveryoneIgnores},  {"vehicle", tr::VehicleInvincible},
            {"warp", tr::WarpIntoSpawned}, {"freeze", tr::FreezeTime},       {"hidehud", tr::HideHud},
            {"freecam", tr::FreeCamera},
        };
        const auto w = words(args);
        const std::string verb = w.empty() ? "" : w[0];
        const int arg = w.size() > 1 ? std::atoi(w[1].c_str()) : 0;
        auto answerWhenDone = [&reply] {
            queue([](uint8_t *, Scm &, std::string &) { return true; }, [reply](const std::string &) {
                const std::vector<tr::Notice> n = tr::notices(5.0);
                reply("ok " + (n.empty() ? std::string() : n.back().text));
            });
        };
        if (verb == "state")
        {
            size_t steps;
            {
                std::lock_guard<std::mutex> lock(g_stepsMutex);
                steps = g_steps.size();
            }
            std::string out = fmt("ok ready=%d vehicle=%d speed=%d mission=%d pending=%zu", tr::ready() ? 1 : 0,
                                  tr::inVehicle() ? 1 : 0, tr::gameSpeed(), tr::missionRunning() ? 1 : 0, steps);
            for (const auto &[name, t] : kToggleNames)
                out += fmt(" %s=%d", name, tr::toggle(t) ? 1 : 0);
            return reply(out);
        }
        if (verb == "toggle" && w.size() >= 3)
        {
            for (const auto &[name, t] : kToggleNames)
                if (w[1] == name)
                {
                    tr::setToggle(t, w[2] == "1" || w[2] == "on");
                    return answerWhenDone();
                }
            return reply("error unknown toggle");
        }
        if (verb == "ammo" || verb == "noreload") // (the first version's spelling)
        {
            tr::setToggle(verb == "ammo" ? tr::UnlimitedAmmo : tr::NoReload, arg != 0);
            return answerWhenDone();
        }
        if (verb == "list" && w.size() >= 2)
        {
            if (w[1] == "vehicles")
                return reply(listReply(tr::vehicles()));
            if (w[1] == "weapons")
                return reply(listReply(tr::weapons()));
            if (w[1] == "landmarks")
                return reply(listReply(tr::landmarks()));
            if (w[1] == "weathers")
                return reply(listReply(tr::weathers()));
            if (w[1] == "missions")
                return reply(listReply(tr::missions(true)));
            return reply("error usage: trainer list vehicles|weapons|landmarks|weathers|missions");
        }
        if (verb == "outfit" && w.size() >= 2) // outfit N: the menu's Outfit list (kOutfits' index)
        {
            tr::setOutfit(std::atoi(w[1].c_str()));
            return answerWhenDone();
        }
        if (verb == "scripts" && g_rdram) // the active scripts: name, IP, then the script's words +0x1C.. (its stacks)
        {
            const uint8_t *ram = g_rdram;
            std::string out = "ok";
            int n = 0;
            for (uint32_t s = rd32(ram, kActiveScripts); s && n < 200; s = rd32(ram, s), ++n)
            {
                char name[9] = {};
                std::memcpy(name, ram + s + kScriptName, 8);
                for (char &c : name)
                    if (c && (c < 33 || c > 126))
                        c = '?';
                out += fmt(" | %s ip=%x", name, rd32(ram, s + kScriptIp));
                const bool all = w.size() >= 2 && w[1] == name; // scripts NAME: all its words
                for (uint32_t o = all ? 0x0 : 0x1C; o < (all ? kScriptSize : 0x54); o += 4)
                    out += all ? fmt(" %x:%x", o, rd32(ram, s + o)) : fmt(" %x", rd32(ram, s + o));
            }
            return reply(out);
        }
        if (verb == "savegame") // the menu's Save game: the save menu opens
        {
            tr::openSaveMenu();
            return answerWhenDone();
        }
        if (verb == "mission" && w.size() >= 2) // mission N: what the menu's Missions page runs (the mission table's index)
        {
            tr::launchMission(std::atoi(w[1].c_str()));
            return reply("ok queued");
        }
        if (verb == "freecam") // the free camera as of its last update
        {
            const vcs::freecam::Pose p = vcs::freecam::pose();
            return reply(fmt("ok active=%d x=%.2f y=%.2f z=%.2f yaw=%.4f pitch=%.4f fov=%.1f speed=%d", p.active ? 1 : 0,
                             p.x, p.y, p.z, p.yaw, p.pitch, p.fov, tr::freeCameraSpeed()));
        }
        if (verb == "notices")
        {
            std::string out = "ok";
            for (const tr::Notice &n : tr::notices(1e9))
                out += " " + n.text + ";";
            return reply(out);
        }
        if (verb == "scm" && w.size() >= 2) // raw bytecode as a trainer script (tests): scm <hex>
        {
            std::vector<uint8_t> bytes;
            for (size_t k = 0; k + 1 < w[1].size(); k += 2)
                bytes.push_back(static_cast<uint8_t>(std::strtoul(w[1].substr(k, 2).c_str(), nullptr, 16)));
            queue([bytes](uint8_t *, Scm &code, std::string &notice) {
                for (uint8_t b : bytes)
                    code.raw(b);
                notice = "script ran";
                return true;
            });
            return answerWhenDone();
        }
        // weapons answer at once (their guest calls run at the next frame boundary)
        if (verb == "weapon" || verb == "loadout" || verb == "noweapons")
        {
            if (verb == "weapon")
                tr::giveWeapon(arg);
            else if (verb == "loadout")
                tr::giveLoadout(arg);
            else
                tr::removeWeapons();
            return reply(fmt("ok ready=%d", tr::ready() ? 1 : 0));
        }
        if (!tr::ready())
            return reply("error not in game");
        // tools/trailer.py: nearcars -> ok <the vehicles within 60 m of the player, nearest first, not his own (hex)>
        if (verb == "nearcars")
        {
            const uint8_t *ram = g_rdram;
            const uint32_t me = ram ? player(ram) : 0;
            if (!me)
                return reply("error not in game");
            const uint32_t mine = vehicleOf(ram, me);
            const float px = rdf(ram, me + kPos), py = rdf(ram, me + kPos + 4);
            const uint32_t pool = rd32(ram, kVehiclePool);
            const uint32_t base = rd32(ram, pool), flags = rd32(ram, pool + 4), size = rd32(ram, pool + 8);
            std::vector<std::pair<float, uint32_t>> cars;
            for (uint32_t i = 0; pool && i < size && i < 1024; ++i)
            {
                if (ram[(flags + i) & kRamMask] & 0x80u)
                    continue; // free
                const uint32_t car = base + i * kVehicleSize;
                if (car == mine)
                    continue;
                const float dx = rdf(ram, car + kPos) - px, dy = rdf(ram, car + kPos + 4) - py;
                const float d = dx * dx + dy * dy;
                if (d < 60.0f * 60.0f)
                    cars.push_back({d, car});
            }
            std::sort(cars.begin(), cars.end());
            std::string out = "ok";
            for (const auto &c : cars)
                out += fmt(" %08x", c.second);
            return reply(out);
        }
        // tools/trailer.py: roadcar -> ok <x y z heading-degrees speed> of a traffic car driving 15-120 m away (a road, its
        // direction), the fastest; error none
        if (verb == "roadcar")
        {
            const uint8_t *ram = g_rdram;
            const uint32_t me = ram ? player(ram) : 0;
            if (!me)
                return reply("error not in game");
            const uint32_t mine = vehicleOf(ram, me);
            const float px = rdf(ram, me + kPos), py = rdf(ram, me + kPos + 4), pz = rdf(ram, me + kPos + 8);
            const uint32_t pool = rd32(ram, kVehiclePool);
            const uint32_t base = rd32(ram, pool), flags = rd32(ram, pool + 4), size = rd32(ram, pool + 8);
            uint32_t best = 0;
            float bestSpeed = 0.15f; // units per 1/50 s: ~27 km/h at least
            for (uint32_t i = 0; pool && i < size && i < 1024; ++i)
            {
                if (ram[(flags + i) & kRamMask] & 0x80u)
                    continue;
                const uint32_t car = base + i * kVehicleSize;
                if (car == mine)
                    continue;
                const float dx = rdf(ram, car + kPos) - px, dy = rdf(ram, car + kPos + 4) - py;
                const float d = std::sqrt(dx * dx + dy * dy);
                const float vx = rdf(ram, car + kVehSpeed), vy = rdf(ram, car + kVehSpeed + 4);
                const float v = std::sqrt(vx * vx + vy * vy);
                // at the player's level (a car in the tunnel under Chinatown, 20 m down, put the player inside the rock)
                if (d > 15.0f && d < 120.0f && v > bestSpeed && std::fabs(rdf(ram, car + kVehForward + 8)) < 0.2f &&
                    std::fabs(rdf(ram, car + kPos + 8) - pz) < 6.0f)
                    best = car, bestSpeed = v;
            }
            if (!best)
                return reply("error none");
            return reply(fmt("ok %.2f %.2f %.2f %.1f %.3f", rdf(ram, best + kPos), rdf(ram, best + kPos + 4),
                             rdf(ram, best + kPos + 8), headingDegrees(ram, best), bestSpeed));
        }
        // tools/trailer.py: heading DEGREES | carspeed V | goto X Y Z (floats)
        if (verb == "heading" && w.size() >= 2)
        {
            tr::setVehicleHeading(std::strtof(w[1].c_str(), nullptr));
            return answerWhenDone();
        }
        if (verb == "carspeed" && w.size() >= 2)
        {
            tr::setVehicleSpeed(std::strtof(w[1].c_str(), nullptr));
            return answerWhenDone();
        }
        if (verb == "goto" && w.size() >= 4)
        {
            tr::goTo(std::strtof(w[1].c_str(), nullptr), std::strtof(w[2].c_str(), nullptr),
                     std::strtof(w[3].c_str(), nullptr));
            return answerWhenDone();
        }
        using Fn = std::function<void()>;
        const std::pair<const char *, Fn> kActions[] = {
            {"heal", [] { tr::heal(); }},
            {"money", [arg] { tr::addMoney(arg); }},
            {"setwanted", [arg] { tr::setWanted(arg); }},
            {"spawn", [arg] { tr::spawnVehicle(arg); }},
            {"repair", [] { tr::repairVehicle(); }},
            {"flip", [] { tr::flipVehicle(); }},
            {"boost", [] { tr::boostVehicle(); }},
            {"paint", [] { tr::paintVehicle(); }},
            {"teleport", [arg] { tr::teleport(arg); }},
            {"savepos", [] { tr::savePosition(); }},
            {"returnpos", [] { tr::returnToSaved(); }},
            {"time", [arg] { tr::setTime(arg); }},
            {"weather", [arg] { tr::setWeather(arg); }},
            {"speed", [arg] { tr::setGameSpeed(arg); }},
        };
        for (const auto &[name, fn] : kActions)
            if (verb == name)
            {
                fn();
                return answerWhenDone();
            }
        reply("error usage: trainer state | toggle <name> 0|1 | list <what> | notices | heal | money N | setwanted N | "
              "weapon T | loadout N | noweapons | spawn MODEL | repair | flip | boost | paint | teleport N | savepos | "
              "returnpos | time H | weather W | speed PERCENT");
    }
}

namespace lcs::trainer
{
    void install(PS2Runtime &runtime)
    {
        g_rdram = runtime.memory().getRDRAM();
        g_toggles[tr::WarpIntoSpawned] = true; // a spawned vehicle is to be driven
        ps2control::addCommand("trainer", command);
    }

    void onFrame(uint8_t *rdram)
    {
        g_rdram = rdram;
        const uint32_t ped = player(rdram);
        const uint32_t clock = rd32(rdram, kGameClock);
        // the clock stands still in the pause menu and on loading screens: nothing then
        g_stillFrames = clock == g_lastClock ? g_stillFrames + 1 : 0;
        const bool inGame = ped && rd32(rdram, kScriptSpacePtr) != 0u;
        {
            // a game loaded: the player is made again (MAIN.SCM 0x48600 creates him, then runs the post-load safehouse
            // part). Opens the radar check's window. Not a jump of the game clock: walking into Toni's flat loads its
            // scene, the clock jumped there too, and the check broke the flat again.
            static bool wasInGame = false;
            if (inGame && !wasInGame)
            {
                g_loadedAt = clock, g_afterLoad = true;
                std::fprintf(stderr, "[trainer] game loaded (clock %u)%c", clock, 10);
            }
            wasInGame = inGame;
        }
        g_lastClock = clock;
        const bool running = inGame && g_stillFrames < 3;
        g_ready.store(running, std::memory_order_relaxed);
        g_inVehicle.store(inGame && vehicleOf(rdram, ped) != 0, std::memory_order_relaxed);
        g_missionRunning.store(inGame && rdram[kMissionRunning] != 0, std::memory_order_relaxed);
        if (inGame && g_missionReturnState != 0) // a trainer-started mission: back where the player was when it ends
        {
            const bool on = rdram[kMissionRunning] != 0;
            static int lastLogged = -1;
            if (std::getenv("LCS_MISSION_RETURN_LOG") && lastLogged != g_missionReturnState * 2 + (on ? 1 : 0))
            {
                lastLogged = g_missionReturnState * 2 + (on ? 1 : 0);
                std::fprintf(stderr, "[trainer] mission return: state %d, mission %d, still %d, t %.2f%c", g_missionReturnState,
                             on ? 1 : 0, g_stillFrames, missionClock(), 10);
            }
            if (g_missionReturnState == 1 && on)
                g_missionReturnState = 2;
            else if (g_missionReturnState == 2 && !on)
            {
                g_missionReturnState = 3;
                g_missionEndedAt = missionClock();
            }
            else if (g_missionReturnState == 3 && on) // another mission started meanwhile: stay
                g_missionReturnState = 0;
            // after "Mission passed / failed" has shown, and with the player alive again for 2 s (after "Wasted" or
            // "Busted" the game puts him at a hospital / police station first; moved before that, he was put there
            // anyway)
            const uint32_t me = player(rdram);
            const bool alive = me && rdf(rdram, me + kPedHealth) > 0.0f;
            if (!alive)
                g_missionAliveSince = 0.0;
            else if (g_missionAliveSince == 0.0)
                g_missionAliveSince = missionClock();
            // and with the camera following him again: after "Wasted" the game's hints keep it on the hospital for a while
            // (the first death's tutorial: fixed shots, mode 15, for about 25 s; moved then, he was back but the picture
            // stayed there). A minute at most.
            const uint32_t active = std::min<uint32_t>(rdram[kTheCamera + kActiveCam], 2u);
            const uint32_t camMode = rd32(rdram, kTheCamera + kCam0 + active * kCamStride + kCamMode) & 0xFFFFu;
            static double followingSince = 0.0; // for 1.5 s: between the tutorial's shots it follows him for a moment
            if (camMode != kCamFollowPed && camMode != kCamFollowCar)
                followingSince = 0.0;
            else if (followingSince == 0.0)
                followingSince = missionClock();
            const bool following = followingSince != 0.0 && missionClock() - followingSince > 1.5;
            if (g_missionReturnState == 3 && missionClock() - g_missionEndedAt > 4.0 && alive && g_missionAliveSince != 0.0 &&
                missionClock() - g_missionAliveSince > 2.0 && g_stillFrames == 0 &&
                (following || missionClock() - g_missionEndedAt > 60.0))
            {
                // the move behind a fade to black, as the game's own scripts hide one (the save point's: 0x179xx)
                g_missionReturnState = 4;
                g_missionFadeAt = missionClock();
                queue([](uint8_t *, Scm &code, std::string &) {
                    code.op(SET_FADING_COLOUR).i(0).i(0).i(0);
                    code.op(DO_FADE).i(kReturnFadeOutMs).i(0);
                    return true;
                });
            }
            else if (g_missionReturnState == 4 && missionClock() - g_missionFadeAt > kReturnFadeOutMs / 1000.0 + 0.5 &&
                     g_stillFrames == 0)
            {
                g_missionReturnState = 0;
                const Saved back = g_missionReturn;
                const bool flat = g_missionFromFlat && rd32(rdram, kCurrArea) == 0;
                queue([back, flat](uint8_t *ram, Scm &code, std::string &notice) {
                    if (flat)
                        moveTo(ram, code, kFlatDoorX, kFlatDoorY, -100.0f);
                    else
                        moveTo(ram, code, back.x, back.y, back.z);
                    code.op(DO_FADE).i(kReturnFadeInMs).i(1);
                    notice = "Back where you started the mission";
                    return true;
                });
            }
        }
        g_clockHour.store(static_cast<int>(rd32(rdram, kClockHours) & 0xFF), std::memory_order_relaxed);
        if (inGame)
            refreshNames(rdram);

        // Scripts finish in the frame they start. One still waiting means the game paused before running it (its
        // menu, the save screen): take it back out so it cannot be saved, and run it once the game runs again.
        const bool clockRuns = g_stillFrames == 0;
        for (auto it = g_pending.begin(); it != g_pending.end();)
        {
            if (!it->script.active(rdram))
            {
                finish(*it, true);
                it = g_pending.erase(it);
            }
            else if (!clockRuns)
            {
                cancelScript(rdram, it->script);
                std::lock_guard<std::mutex> lock(g_actionsMutex);
                g_actions.push_front(std::move(it->action));
                it = g_pending.erase(it);
            }
            else
                ++it;
        }
        if (!clockRuns)
        {
            cancelScript(rdram, g_tickScript);
            if (g_loading.active && g_loading.script.active(rdram))
            {
                cancelScript(rdram, g_loading.script);
                g_loading.requested = false;
            }
        }
        if (!running || !clockRuns)
            return;
        ++g_runFrames;
        {
            static uint32_t stuckSince = 0;
            static bool wasStuck = false;
            const uint32_t space = rd32(rdram, kScriptSpacePtr);
            const uint32_t now = rd32(rdram, kGameClock);
            if (g_afterLoad && now - g_loadedAt > kAfterLoadMs)
                g_afterLoad = false;
            // outdoors only (area 0, the flat's inside not swapped in): inside Toni's flat after walking in, the
            // globals read the same for good (0x45C 1, 0xD3 -1, the radar hidden), and clearing 0x45C there took
            // its icons and its way out away (the user's report, 2026-12-13, seen in their running game's memory)
            const bool stuck = g_afterLoad && space && rdram[kMissionRunning] == 0 && rdram[kCurrArea] == 0 &&
                               rd32(rdram, space + 4u * kFlatSwappedGlobal) == 0 &&
                               rd32(rdram, kRadarHidden) == 1 &&
                               static_cast<int32_t>(rd32(rdram, space + 4u * kSafehouseGlobal)) == -1 &&
                               rd32(rdram, space + 4u * kInSafehouseGlobal) == 1;
            if (stuck && !wasStuck)
                stuckSince = now;
            wasStuck = stuck;
            if (stuck && now - stuckSince >= kStuckMs) // held 2 s of game time (not 30 frames: 0.25 s at 120 fps)
            {
                wasStuck = false;
                g_afterLoad = false;
                queue([](uint8_t *, Scm &code, std::string &) {
                    std::fprintf(stderr, "[trainer] radar shown again after a load outside a safehouse%c", 10);
                    code.op(DISPLAY_RADAR).i(1);
                    code.op(SET_VAR_INT).global(kInSafehouseGlobal).i(0);
                    return true;
                });
            }
        }
        if (alive(rdram, ped))
            holdValues(rdram, ped);
        if (!g_pending.empty())
            return;
        runActions(rdram, ped);
        if (g_pending.empty() && g_runFrames % 10 == 0 && alive(rdram, ped) && !g_tickScript.active(rdram))
            tick(rdram, ped);
    }

    bool chainNext(uint8_t *rdram, R5900Context *ctx)
    {
        g_rdram = rdram;
        const uint32_t ped = player(rdram);
        if (!g_ready.load(std::memory_order_relaxed) || !ped)
            return false;
        Step step;
        {
            std::lock_guard<std::mutex> lock(g_stepsMutex);
            if (g_steps.empty())
                return false;
            step = std::move(g_steps.front());
            g_steps.pop_front();
        }
        if (!step.notice.empty())
            post(step.notice);
        SET_GPR_U32(ctx, 4, step.ped ? ped : step.a0);
        SET_GPR_U32(ctx, 5, step.a1);
        SET_GPR_U32(ctx, 6, step.a2);
        SET_GPR_U32(ctx, 7, step.a3);
        ctx->pc = step.fn; // returns into the limiter (lcs_overrides.cpp frameBoundary)
        return true;
    }
}

// ---- game/vcs_trainer.h's interface (the menu's) ------------------------------------------------------------------
namespace vcs::trainer
{
    void install(PS2Runtime &) {}
    void setMissionScript(const std::vector<uint8_t> &) {}
    void onGameFrame(uint8_t *) {}

    bool toggle(Toggle t) { return t >= 0 && t < ToggleCount && g_toggles[t].load(std::memory_order_relaxed); }
    void setToggle(Toggle t, bool on)
    {
        if (t < 0 || t >= ToggleCount)
            return notAvailable();
        if (t == FreeCamera && on && !ready())
            return post("Only while you play (not paused)");
        if (g_toggles[t].exchange(on) == on)
            return;
        if (t == FreeCamera) // game/vcs_freecam.h; off: the camera back behind the player, as getting in does
        {
            if (!on)
                queue([](uint8_t *, Scm &code, std::string &) {
                    code.op(RESTORE_CAMERA_JUMPCUT);
                    return true;
                });
            return post(on ? "Free camera on" : "Free camera off");
        }
        if (t == UnlimitedAmmo || t == NoReload || t == HideHud || t == WarpIntoSpawned)
        {
            static const char *const names[] = {"Unlimited ammo", "No reload", "Hide HUD", "Get into spawned vehicles"};
            const int k = t == UnlimitedAmmo ? 0 : t == NoReload ? 1 : t == HideHud ? 2 : 3;
            return post(std::string(names[k]) + (on ? " on" : " off"));
        }
        applyToggle(t, on);
    }
    bool ready() { return g_ready.load(std::memory_order_relaxed); }
    bool inVehicle() { return g_inVehicle.load(std::memory_order_relaxed); }

    void heal()
    {
        queue([](uint8_t *ram, Scm &, std::string &notice) {
            const uint32_t ped = player(ram);
            wrf(ram, ped + kPedHealth, static_cast<float>(ram[kMaxHealth]));
            wrf(ram, ped + kPedArmour, static_cast<float>(ram[kMaxArmour]));
            notice = "Health and armour filled";
            return true;
        });
    }

    void addMoney(int amount)
    {
        queue([amount](uint8_t *, Scm &code, std::string &notice) {
            code.op(ADD_SCORE).player().i(amount);
            notice = fmt("$%d added", amount);
            return true;
        });
    }

    void setWanted(int stars)
    {
        stars = std::clamp(stars, 0, 6);
        queue([stars](uint8_t *ram, Scm &code, std::string &notice) {
            if (stars > 0 && toggle(NeverWanted))
                return (notice = "Never wanted is on", false);
            // a mission can hold the level down (the game's own cap: the first mission keeps it at 0)
            const int most = static_cast<int>(rd32(ram, kMaxWanted));
            if (stars > 0 && most < 1)
                return (notice = "This mission keeps the police away: no wanted level now", false);
            const int level = std::min(stars, most);
            if (level > 0)
                code.op(ALTER_WANTED_LEVEL).player().i(level);
            else
                code.op(CLEAR_WANTED_LEVEL).player();
            notice = level ? fmt("Wanted level %d", level) : "Wanted level cleared";
            if (level < stars)
                notice += fmt(" (this mission allows at most %d)", most);
            return true;
        });
        // a frame later (the scripts have all run): some missions clear it every frame (the first one does: even
        // the level written straight into CWanted reads 0 a frame later)
        if (stars > 0)
            queue([stars](uint8_t *ram, Scm &, std::string &notice) {
                const int level = static_cast<int>(rd32(ram, player(ram) + kPedWanted));
                if (level == 0 && !toggle(NeverWanted) && rd32(ram, kMaxWanted) > 0)
                    return (notice = "This mission keeps the wanted level down", false);
                return true;
            });
    }

    void giveWeapon(int type)
    {
        const WeaponDef *w = weaponDef(type);
        if (!w)
            return post("No such weapon");
        if (!ready())
            return post("Only while you play (not paused)");
        queueWeapons({{w->type, w->ammo}}, inVehicle() ? 0 : w->type, std::string(w->name) + " given");
    }
    void giveLoadout(int which)
    {
        if (which < 0 || which >= static_cast<int>(std::size(kLoadouts)))
            return post("No such loadout");
        if (!ready())
            return post("Only while you play (not paused)");
        std::vector<std::pair<int, int>> list;
        for (const auto &w : kLoadouts[which].weapons)
            if (w.first)
                list.push_back(w);
        queueWeapons(list, 0, std::string("Weapon ") + kLoadouts[which].name + " given");
    }
    void removeWeapons()
    {
        if (!ready())
            return post("Only while you play (not paused)");
        queueSteps({{kClearWeapons, true, 0u, 0u, 0u, 0u, "Weapons removed"}});
    }

    // Ahead of the player (of the vehicle when driving), facing the same way; the player put behind the wheel with
    // Get into spawned vehicles. Then handed back to the game: it stays while it is near or used, like any car.
    void spawnVehicle(int model)
    {
        int cls = -1;
        {
            std::lock_guard<std::mutex> lock(g_namesMutex);
            const auto it = g_vehicleClass.find(model);
            if (it != g_vehicleClass.end())
                cls = it->second;
        }
        if (cls < 0)
            return post("No such vehicle");
        const std::string name = nameOf(g_vehicleNames, model, fmt("Vehicle %d", model));
        queue([model, name](uint8_t *ram, Scm &code, std::string &notice) {
            const uint32_t ped = player(ram);
            const uint32_t car = vehicleOf(ram, ped);
            const bool warp = toggle(WarpIntoSpawned);
            float x, y, z, heading;
            if (car)
            {
                heading = headingDegrees(ram, car);
                const float fx = rdf(ram, car + kVehForward), fy = rdf(ram, car + kVehForward + 4);
                const float len = std::max(0.01f, std::sqrt(fx * fx + fy * fy));
                x = rdf(ram, car + kPos) + fx / len * 8.0f;
                y = rdf(ram, car + kPos + 4) + fy / len * 8.0f;
                z = rdf(ram, car + kPos + 8) + 0.5f;
            }
            else
            {
                const float h = rdf(ram, ped + kPedHeading);
                heading = h * 57.29578f;
                x = rdf(ram, ped + kPos) - std::sin(h) * 5.0f;
                y = rdf(ram, ped + kPos + 4) + std::cos(h) * 5.0f;
                z = rdf(ram, ped + kPos + 8);
            }
            const int32_t me = charHandle(ram, ped);
            code.op(REQUEST_MODEL).i(model);
            code.op(CREATE_CAR).i(model).f(x).f(y).f(z).local(0);
            code.op(SET_CAR_HEADING).local(0).f(heading);
            if (warp)
            {
                // the old vehicle stopped first: driverless, a moving one ran into the new one and knocked him off
                if (car)
                    std::memset(ram + ((car + kVehSpeed) & kRamMask), 0, 0x20);
                if (car)
                    code.op(WARP_CHAR_FROM_CAR_TO_COORD).i(me).f(x).f(y).f(z);
                code.op(WARP_CHAR_INTO_CAR).i(me).local(0);
            }
            code.op(MARK_MODEL_AS_NO_LONGER_NEEDED).i(model);
            code.op(MARK_CAR_AS_NO_LONGER_NEEDED).local(0);
            g_protectedCar = 0;
            notice = name + " spawned";
            return true;
        }, {}, {model});
        // A frame later, once the camera is the vehicle's: RestoreWithJumpCut puts it behind the vehicle, as getting in
        // does. After the warp the vehicle's camera started where the old one stood (from foot: at the car, then up
        // above it, looking straight down - the user's report; from another vehicle: following that one). Issued in
        // the warp's own script it came too soon (the camera was still the foot one). Only for the player's own camera
        // (behind a vehicle), not a mission's.
        queue([](uint8_t *ram, Scm &code, std::string &) {
            const uint32_t cam = kCamera + 0x220u + ram[(kCamera + 0x10Cu) & kRamMask] % 3u * 0x2B0u;
            if (toggle(WarpIntoSpawned) && vehicleOf(ram, player(ram)) && (rd32(ram, cam + 0x40u) & 0xFFFFu) == 18)
                code.op(RESTORE_CAMERA_JUMPCUT);
            return true;
        });
    }

    // As the Pay 'n' Spray repairs (FUN_00195238): health 1000, the fire timer cleared, then CAutomobile::Fix
    // (0x138648) or CBike::Fix (0x1619F0) - the body, doors, panels, lights and wheels. (The first version set the
    // health only, with the health cheat's engine / tyres: the dents and the smoke stayed - the user's report.) A boat
    // has health only.
    void repairVehicle()
    {
        vehicleAction("Vehicle repaired", [](uint8_t *ram, uint32_t car, int32_t h, Scm &code) {
            code.op(SET_CAR_HEALTH).i(h).i(1000);
            const uint32_t cls = rd32(ram, car + kVehClass);
            if (cls == 0 || cls == 5)
            {
                wr32(ram, car + (cls == 0 ? kCarFireTimer : kBikeFireTimer), 0);
                queueSteps({{cls == 0 ? kCarFix : kBikeFix, false, car}});
            }
        });
    }

    // SET_CAR_HEADING rebuilds the matrix upright around its heading; SET_CAR_COORDINATES lifts it onto its wheels.
    void flipVehicle()
    {
        vehicleAction("Vehicle flipped upright", [](uint8_t *ram, uint32_t car, int32_t h, Scm &code) {
            code.op(SET_CAR_COORDINATES).i(h).f(rdf(ram, car + kPos)).f(rdf(ram, car + kPos + 4)).f(rdf(ram, car + kPos + 8));
            code.op(SET_CAR_HEADING).i(h).f(headingDegrees(ram, car));
        });
    }

    void boostVehicle()
    {
        vehicleAction("Boost!", [](uint8_t *, uint32_t, int32_t h, Scm &code) { code.op(SET_CAR_FORWARD_SPEED).i(h).f(45.0f); });
    }

    // Control channel only (tools/trailer.py's shots): the vehicle turned to a heading (upright, the camera behind it),
    // pushed to a speed, the player (or his vehicle) moved to a point
    void setVehicleHeading(float degrees)
    {
        vehicleAction("Heading set", [degrees](uint8_t *, uint32_t, int32_t h, Scm &code) {
            code.op(SET_CAR_HEADING).i(h).f(degrees);
            code.op(SET_CAR_FORWARD_SPEED).i(h).f(0.0f);
            code.op(RESTORE_CAMERA_JUMPCUT);
        });
    }

    void setVehicleSpeed(float speed)
    {
        vehicleAction("Speed set", [speed](uint8_t *, uint32_t, int32_t h, Scm &code) {
            code.op(SET_CAR_FORWARD_SPEED).i(h).f(speed);
        });
    }

    void goTo(float x, float y, float z)
    {
        queue([x, y, z](uint8_t *ram, Scm &code, std::string &notice) {
            moveTo(ram, code, x, y, z);
            notice = fmt("Moved to (%.0f, %.0f, %.0f)", x, y, z);
            return true;
        });
    }

    void paintVehicle()
    {
        static std::mt19937 rng{std::random_device{}()};
        const int a = static_cast<int>(rng() % 64), b = static_cast<int>(rng() % 64);
        vehicleAction("Vehicle painted", [a, b](uint8_t *, uint32_t, int32_t h, Scm &code) {
            code.op(CHANGE_CAR_COLOUR).i(h).i(a).i(b);
        });
    }

    void teleport(int landmark)
    {
        if (landmark < 0 || landmark >= static_cast<int>(std::size(kLandmarks)))
            return post("No such place");
        const LandmarkDef &l = kLandmarks[landmark];
        const std::string name = nameOf(g_landmarkNames, landmark, l.fallback);
        queue([&l, name](uint8_t *ram, Scm &code, std::string &notice) {
            moveTo(ram, code, l.x, l.y, l.z + 1.0f); // (a ped's position is about a metre above its feet)
            notice = "Teleported to " + name;
            return true;
        });
    }

    void savePosition()
    {
        queue([](uint8_t *ram, Scm &, std::string &notice) {
            const uint32_t ped = player(ram);
            const uint32_t car = vehicleOf(ram, ped);
            const uint32_t at = car ? car : ped;
            g_saved = {true, rdf(ram, at + kPos), rdf(ram, at + kPos + 4), rdf(ram, at + kPos + 8)};
            g_hasSaved = true;
            notice = fmt("Position saved (%.0f, %.0f, %.0f)", g_saved.x, g_saved.y, g_saved.z);
            return true;
        });
    }

    void returnToSaved()
    {
        queue([](uint8_t *ram, Scm &code, std::string &notice) {
            if (!g_saved.valid)
                return (notice = "No position saved", false);
            moveTo(ram, code, g_saved.x, g_saved.y, g_saved.z);
            notice = "Back at the saved position";
            return true;
        });
    }

    bool hasSavedPosition() { return g_hasSaved.load(std::memory_order_relaxed); }
    // The player (and his vehicle) to the ground below the free camera; the free camera ends there.
    void teleportToCamera()
    {
        const vcs::freecam::Pose p = vcs::freecam::pose();
        if (!toggle(FreeCamera) || !p.active)
            return post("Turn the free camera on first");
        setToggle(FreeCamera, false);
        queue([p](uint8_t *ram, Scm &code, std::string &notice) {
            moveTo(ram, code, p.x, p.y, -100.0f);
            notice = "Teleported below the camera";
            return true;
        });
    }
    int freeCameraSpeed() { return g_freeCameraSpeed.load(std::memory_order_relaxed); }
    void setFreeCameraSpeed(int metres) { g_freeCameraSpeed.store(std::clamp(metres, 1, 200)); }

    void setTime(int hour)
    {
        hour = ((hour % 24) + 24) % 24;
        queue([hour](uint8_t *, Scm &code, std::string &notice) {
            code.op(SET_TIME_OF_DAY).i(hour).i(0);
            g_frozenHour = hour;
            g_frozenMinute = 0;
            notice = fmt("Time %02d:00", hour);
            return true;
        });
    }

    void setWeather(int weather)
    {
        if (weather >= static_cast<int>(std::size(kWeatherNames)))
            return post("No such weather");
        queue([weather](uint8_t *, Scm &code, std::string &notice) {
            if (weather < 0)
            {
                code.op(RELEASE_WEATHER);
                notice = "Weather changes normally";
            }
            else
            {
                code.op(FORCE_WEATHER_NOW).i(weather);
                notice = std::string("Weather: ") + kWeatherNames[weather];
            }
            return true;
        });
    }

    // LOAD_AND_LAUNCH_MISSION_INTERNAL: what the game's own mission markers run. The mission starts where the player
    // is and sets its scene up itself (most open with their cutscene); people it needs are made where it expects them
    // (Driving Mr. Leone's Salvatore at his mansion).
    void launchMission(int index)
    {
        const std::string name = nameOf(g_storyNames, index, fmt("Mission %d", index));
        const bool flying = toggle(FreeCamera);
        if (flying && !missionRunning()) // the mission's start is to be watched, not flown past
            setToggle(FreeCamera, false);
        const MissionDef *def = nullptr;
        for (const MissionDef &m : kStoryMissions)
            if (m.index == index)
                def = &m;
        queue([index, name, flying, def](uint8_t *ram, Scm &code, std::string &notice) {
            if (ram[kMissionRunning])
                return (notice = "A mission is running: finish or fail it first", false);
            // started at its giver's marker, as walking into it would; back where the player was when it ends
            // (passed, failed or dead: the mission-running byte drops - onFrame)
            const uint32_t ped = player(ram);
            const uint32_t car = vehicleOf(ram, ped);
            const uint32_t at = car ? car : ped;
            g_missionReturn = {true, rdf(ram, at + kPos), rdf(ram, at + kPos + 4), rdf(ram, at + kPos + 8)};
            g_missionFromFlat = rd32(ram, kCurrArea) == 1 && std::fabs(g_missionReturn.x - kFlatX) < 15.0f &&
                                std::fabs(g_missionReturn.y - kFlatY) < 15.0f;
            g_missionReturnState = 1; // waiting for the mission to start
            if (def)
            {
                const GiverMarker *at = nullptr;
                for (const GiverMarker &g : kGiverMarkers)
                    if (index >= g.first && index <= g.last)
                        at = &g;
                if (at)
                    moveTo(ram, code, at->x, at->y, at->z < -99.0f ? at->z : at->z + 1.0f);
                else
                    moveTo(ram, code, def->x, def->y, def->z + 1.0f);
                code.op(SET_MISSION_RESTART).f(def->x).f(def->y).f(def->z).i(0); // as the giver's script does
            }
            code.op(LOAD_AND_LAUNCH_MISSION_INTERNAL).i(index);
            notice = "Mission: " + name + (flying ? " (free camera off)" : "");
            return true;
        });
    }
    bool missionRunning() { return g_missionRunning.load(std::memory_order_relaxed); }

    // The wardrobe's own commands, on the player's char as the main script keeps it (the trainer's pool handle for
    // him, 1, made the game thread die in DRESS_CHAR). On foot only: the wardrobe is walked into.
    void setOutfit(int index)
    {
        if (index < 0 || index >= static_cast<int>(std::size(kOutfits)))
            return post("No such outfit");
        const std::string name = nameOf(g_outfitNames, index, kOutfits[index].fallback);
        queue([index, name](uint8_t *ram, Scm &code, std::string &notice) {
            if (vehicleOf(ram, player(ram)))
                return (notice = "Get out of the vehicle first", false);
            code.op(UNDRESS_CHAR).global(kPlayerCharGlobal).label(kOutfits[index].model);
            code.op(LOAD_ALL_MODELS_NOW);
            code.op(DRESS_CHAR).global(kPlayerCharGlobal);
            code.op(SET_VAR_INT).global(kOutfitGlobal).i(index);
            notice = "Outfit: " + name;
            return true;
        });
    }

    // A save point's menu, here (ACTIVATE_SAVE_MENU). Not during a mission: a save holds no mission in progress (the
    // game's save points are shut while one runs), nor in a vehicle (the game does not open it). A loaded game starts
    // at the safehouse, with the clock 6 hours on, as any save does.
    void openSaveMenu()
    {
        queue([](uint8_t *ram, Scm &code, std::string &notice) {
            if (ram[kMissionRunning])
                return (notice = "A mission is running: finish or fail it first", false);
            if (vehicleOf(ram, player(ram))) // the game leaves the menu shut while he drives (tried: nothing opened)
                return (notice = "Get out of the vehicle first", false);
            const uint32_t me = player(ram);
            code.op(SET_VAR_INT).global(kSavedGlobal).i(1);
            for (int k = 0; k < 3; ++k) // the game loads him where he stands
                code.op(SET_VAR_FLOAT).global(kRestartGlobal + k).f(rdf(ram, me + kPos + 4u * k));
            code.op(ACTIVATE_SAVE_MENU);
            notice = "Save game";
            return true;
        });
    }

    void setGameSpeed(int percent)
    {
        percent = std::clamp(percent, 25, 200);
        g_speed = percent;
        queue([percent](uint8_t *, Scm &code, std::string &notice) {
            code.op(SET_TIME_SCALE).f(percent / 100.0f);
            notice = fmt("Game speed %d%%", percent);
            return true;
        });
    }
    int gameSpeed() { return g_speed.load(std::memory_order_relaxed); }
    int clockHour() { return g_clockHour.load(std::memory_order_relaxed); }

    std::vector<Entry> vehicles()
    {
        std::lock_guard<std::mutex> lock(g_namesMutex);
        return g_vehicleNames;
    }
    std::vector<Entry> weapons()
    {
        std::vector<Entry> out;
        for (const WeaponDef &w : kWeapons)
            out.push_back({w.name, w.type});
        return out;
    }
    std::vector<Entry> loadouts()
    {
        std::vector<Entry> out;
        for (size_t k = 0; k < std::size(kLoadouts); ++k)
            out.push_back({kLoadouts[k].name, static_cast<int>(k)});
        return out;
    }
    std::vector<Entry> landmarks()
    {
        std::lock_guard<std::mutex> lock(g_namesMutex);
        if (!g_landmarkNames.empty())
            return g_landmarkNames;
        std::vector<Entry> out;
        for (size_t k = 0; k < std::size(kLandmarks); ++k)
            out.push_back({kLandmarks[k].fallback, static_cast<int>(k)});
        return out;
    }
    std::vector<Entry> weathers()
    {
        std::vector<Entry> out{{"Normal", -1}};
        for (size_t k = 0; k < std::size(kWeatherNames); ++k)
            out.push_back({kWeatherNames[k], static_cast<int>(k)});
        return out;
    }
    std::vector<Entry> outfits()
    {
        std::lock_guard<std::mutex> lock(g_namesMutex);
        if (!g_outfitNames.empty())
            return g_outfitNames;
        std::vector<Entry> out;
        for (size_t k = 0; k < std::size(kOutfits); ++k)
            out.push_back({kOutfits[k].fallback, static_cast<int>(k)});
        return out;
    }
    std::vector<Entry> missions(bool story)
    {
        if (!story)
            return {}; // the side jobs need their vehicles: not offered yet
        std::lock_guard<std::mutex> lock(g_namesMutex);
        return g_storyNames;
    }

    std::vector<Notice> notices(double maxAgeSeconds)
    {
        const double t = now();
        std::lock_guard<std::mutex> lock(g_noticesMutex);
        std::vector<Notice> out;
        for (const Notice &n : g_notices)
            if (t - n.time <= maxAgeSeconds)
                out.push_back(n);
        return out;
    }
    double now()
    {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }
    void notifyScreenshot(const std::string &text)
    {
        std::lock_guard<std::mutex> lock(g_noticesMutex);
        g_notices.push_back({text, now(), true});
        if (g_notices.size() > 16)
            g_notices.erase(g_notices.begin());
    }
}
