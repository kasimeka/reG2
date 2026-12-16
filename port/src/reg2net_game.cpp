// reG2 as the netcode packages' host (port/reg2net, common/docs/boundary.md): its game handed over through the
// boundary's tables (the layouts, operations, globals and functions, generated from its own classes:
// common/adapters/reg2), and its platform (port/src, compat) as the packages' Host.
#include "Camera.hpp"
#include "Car.hpp"
#include "CarAI.hpp"
#include "CarChaseTaskTable.hpp"
#include "CarPhysics.hpp"
#include "Char_Pool.hpp"
#include "CollisionSoundQueue.hpp"
#include "CrimeReportQueue.hpp"
#include "DoorPool.hpp"
#include "Draw.hpp"
#include "Explosion.hpp"
#include "Frontend.hpp"
#include "Game.hpp"
#include "GameSession.hpp"
#include "Gang.hpp"
#include "Hud.hpp"
#include "Light.hpp"
#include "LightPool.hpp"
#include "MapRenderer.hpp"
#include "NetPlay.hpp"
#include "NetUi.hpp"
#include "ObjectPool.hpp"
#include "Object_3C_Pool.hpp"
#include "Object_5C.hpp"
#include "Object_8_Pool.hpp"
#include "ParticleManager.hpp"
#include "Ped.hpp"
#include "PedGroup.hpp"
#include "PedRefTable.hpp"
#include "Player.hpp"
#include "Police.hpp"
#include "PublicTransport.hpp"
#include "ScriptManager.hpp"
#include "ScriptThread.hpp"
#include "SpriteGrid.hpp"
#include "TagGame.hpp"
#include "TextTable.hpp"
#include "TextureCache.hpp"
#include "TrafficLights.hpp"
#include "Weapon.hpp"
#include "WeaponManager.hpp"
#include "cSampleManager.hpp"
#include "sound_obj.hpp"
#include "collide.hpp"
#include "debug.hpp"
#include "gbh_graphics.hpp"
#include "gtx_0x106C.hpp"
#include "map_0x370.hpp"
#include "network_data.hpp"
#include "rng.hpp"
#include "root_sound.hpp"
#include "sprite.hpp"
#include "winmain.hpp"

#include "cd_scripts.hpp"
#include "script_versions.hpp"
#include "../reg2net/common/net/core/crc32.hpp"
#include "interpolation.hpp"
#include "menu.hpp"
#include "net_hooks.hpp"
#include "pause_menu.hpp"
#include "player_looks.hpp"
#include "port_globals.hpp"
#include "reg2net.hpp"
#include "shot_flash.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The game's globals the boundary names that no header declares (the engine declared them itself, as here)
EXTERN_GLOBAL(GridCell_Pool*, gGridCell_Pool); // defined in collide.cpp, declared in SpriteGrid.cpp only
EXTERN_GLOBAL(GridSpriteLink_Pool*, gGridSpriteLink_Pool);
EXTERN_GLOBAL(Light**, gLightGrid);
EXTERN_GLOBAL(u8, gNumDummyChars);

// compat's (the engine declares them the same way)
unsigned port_FrameCount();
unsigned long long port_NowNs();
double port_ClockSpeed();
bool port_PadMode();
bool port_TouchMode();
bool port_ScoresHeld();
unsigned short port_TypedChar(int dik);
FILE* port_fopen(const char* path, const char* mode);

namespace
{
template <class HostT, class HandleT>
HostT* ToHost(HandleT h)
{
    return static_cast<HostT*>(h.Object());
}

// The packages' CdScripts::Fix(path, NULL), for their DataFileCrc: a data file's CRC-32 as the game reads it (a 9.6
// single player script as V10.3's), another official data's script counted as the freeware's; 0 if it can't be read
uint32_t DataFileCrc(const char* path, uint8_t* /*data: the packages pass none*/)
{
    std::vector<uint8_t> bytes;
    if (!ScriptVersions::Read(path, &bytes))
    {
        return 0;
    }
    return CdScripts::FreewareCrc(net::Crc32(bytes.data(), bytes.size()));
}

// A value the packages and reG2 both define, with the same layout (reg2client's fix16.hpp and ang16.hpp are reG2's)
template <class Dst, class Src>
Dst CastVal(const Src& s)
{
    static_assert(sizeof(Dst) == sizeof(Src), "a value's layout differs across the boundary");
    Dst d;
    memcpy(&d, &s, sizeof(d));
    return d;
}

// The pool instances the boundary names (game_reg2.inc's layouts take them by these identifiers)
using Pool_Car_306 = Pool<Car, 306>;
using Pool_Object_3825 = Pool<Object, 3825>;
using Pool_Particle_4C_500 = Pool<Particle_4C, 500>;
using Pool_Ped_200 = Pool<Ped, 200>;
using Pool_ScriptThread_8 = Pool<ScriptThread, 8>;
using Pool_Weapon_255 = Pool<Weapon, 255>;
using PoolBasic_Char_400 = PoolBasic<Char, 400>;
using PoolBasic_GridCell_6000 = PoolBasic<GridCell, 6000>;
using PoolBasic_GridSpriteLink_4096 = PoolBasic<GridSpriteLink, 4096>;
using PoolBasic_Object_3C_385 = PoolBasic<Object_3C, 385>;
using PoolBasic_Object_8_1101 = PoolBasic<Object_8, 1101>;
using PoolBasic_Sprite_5031 = PoolBasic<Sprite, 5031>;
using PoolBasic_SpriteShape_5031 = PoolBasic<SpriteShape, 5031>;
using PoolBasic_Trailer_10 = PoolBasic<Trailer, 10>;

#include "../reg2net/common/adapters/reg2/game_reg2.inc"
#include "../reg2net/common/adapters/reg2/game_reg2_tables.inc"

const reg2client::Game kGame = {
    .layouts = kReg2Layouts,
    .ops = kReg2Ops,
    .globals = kReg2Globals,
    .functions = kReg2Functions,
    .sinTable = reinterpret_cast<const reg2client::Fix16*>(gSin_table),
    .cosTable = reinterpret_cast<const reg2client::Fix16*>(gCos_table),
    .soundChannels = SOUND_CHANNELS,
};

// The rollback set as the packages lay a global out (reG2's PortGlobal orders its fields otherwise): made once, every
// global having registered before the netcode runs
std::span<const reg2client::PortGlobal* const> Globals()
{
    static const std::vector<reg2client::PortGlobal> sGlobals = [] {
        size_t count = 0;
        const PortGlobal* const* pGlobals = PortGlobals(&count);
        std::vector<reg2client::PortGlobal> out;
        out.reserve(count);
        for (size_t i = 0; i < count; i++)
        {
            const PortGlobal& g = *pGlobals[i];
            out.push_back({.mVar = g.mVar, .mSize = g.mSize, .mPointeeSize = g.mPointeeSize, .mName = g.mName,
                           .mOgAddr = g.mOgAddr});
        }
        return out;
    }();
    static const std::vector<const reg2client::PortGlobal*> sPointers = [] {
        std::vector<const reg2client::PortGlobal*> out;
        out.reserve(sGlobals.size());
        for (const reg2client::PortGlobal& g : sGlobals)
        {
            out.push_back(&g);
        }
        return out;
    }();
    return sPointers;
}

// A map the server plays: the first of its files whose copy here differs from the server's (by their CRC-32s as the
// game reads them: DataFileCrc), which the client then refuses it for; NULL: the same
const char* DifferingMapFile(const char* gmp, const char* sty, const char* scr, uint32_t gmpCrc, uint32_t styCrc,
                             uint32_t scrCrc)
{
    const auto crc = [](const char* name) { return DataFileCrc(("data\\" + std::string(name)).c_str(), NULL); };
    return crc(gmp) != gmpCrc ? gmp : crc(sty) != styCrc ? sty : crc(scr) != scrCrc ? scr : NULL;
}

const reg2client::Host kHost = {
    .Globals = Globals,
    .GlobalAt = [](unsigned int ogAddr) -> void* { return PortGlobalAtOrDie(ogAddr); },
    .PointeeSizeOfNetPlay = [](reg2client::NetPlayPtr) -> unsigned int { return (unsigned int)sizeof(NetPlay); },
    .interp =
        {
            .SetOffset = [](reg2client::SpritePtr s, reg2client::f32 dx, reg2client::f32 dy, reg2client::s32 rot,
                            reg2client::f32 ease) { PortInterp::SetOffset(ToHost<Sprite>(s), dx, dy, rot, ease); },
            .OffsetOf = [](reg2client::SpritePtr s, reg2client::f32* dx, reg2client::f32* dy, reg2client::s32* rot) {
                return PortInterp::OffsetOf(ToHost<Sprite>(s), dx, dy, rot);
            },
            .GlideFrom = [](reg2client::SpritePtr s, reg2client::f32 dx, reg2client::f32 dy, reg2client::f64 steps) {
                PortInterp::GlideFrom(ToHost<Sprite>(s), dx, dy, steps);
            },
            .GlideOffset = [](reg2client::SpritePtr s, reg2client::f32* dx, reg2client::f32* dy) {
                return PortInterp::GlideOffset(ToHost<Sprite>(s), dx, dy);
            },
            .SlideFrom = [](reg2client::SpritePtr s, reg2client::SpritePtr from, reg2client::f32 muzzle, bool slide) {
                PortInterp::SlideFrom(ToHost<Sprite>(s), ToHost<Sprite>(from), muzzle, slide);
            },
            .SnapshotResim = PortInterp::SnapshotResim,
            .TakeSlideMeasure = PortInterp::TakeSlideMeasure,
        },
    .shotFlash =
        {
            .Add = [](reg2client::SpritePtr shooter, reg2client::u32 tick) {
                PortShotFlash::Add(ToHost<Sprite>(shooter), tick);
            },
            .Clear = PortShotFlash::Clear,
            .SetTick = PortShotFlash::SetTick,
        },
    .menu =
        {
            .PauseOpen = PortPauseMenu::IsOpen,
            .PauseHandleKey = PortPauseMenu::HandleNetworkKey,
            .PauseTakeChoice = PortPauseMenu::TakeNetworkChoice,
            .OfferNetwork = PortMenu::OfferNetwork,
            .OnPlayers = PortMenu::OnPlayers,
        },
    .OpenFile = port_fopen,
    .FixCdScript = DataFileCrc,
    .DifferingMapFile = DifferingMapFile,
    .FontRemap = PortFontRemap,
    .MixerStats = port_MixerStats,
    .clock =
        {
            .NowMs = [] { return (uint32_t)timeGetTime(); },
            .NowNs = port_NowNs,
            .Speed = port_ClockSpeed,
            .FrameCount = port_FrameCount,
        },
    .input =
        {
            .PadMode = port_PadMode,
            .TouchMode = port_TouchMode,
            .ScoresHeld = port_ScoresHeld,
            .TypedChar = port_TypedChar,
        },
    .GameRandInt = [](reg2client::s16 max) -> reg2client::s16 { return gRng.get_int(max); },
    .TrafficLimit = PortTrafficLimit,
    .UiCentred =
        [](bool on) {
            static std::optional<PortUiCentred> sCentred;
            if (on)
            {
                sCentred.emplace();
            }
            else
            {
                sCentred.reset();
            }
        },
};
} // namespace

// The packages' fopen (port/net/reg2net_files.hpp): the game's, as when port/net was built into the game
FILE* reg2net_fopen(const char* path, const char* mode)
{
    return port_fopen(path, mode);
}

void PortReg2Net_Init()
{
    static const bool sDone = (reg2client::Init(kGame, kHost), true);
    (void)sDone;
}

namespace
{
// The game's random draws are the packages' (port/src/rand) and reach the Host from the first frame, network game or
// not: handed over during static initialisation (the tables are constants), before anything runs
const bool kInitialised = (PortReg2Net_Init(), true);
} // namespace
