// What the netcode asks of the host's platform rather than of its game (reG2's port/src and compat): drawing offsets,
// menus, the game's files, the globals for the rollback set. The host fills one Host; the engine calls the services by
// reG2's names (PortInterp::SetOffset...), which forward to it.
#pragma once
#include "game.hpp"
#include "port_stats.hpp"
#include <chrono>
#include <cstdio>
#include <span>
#include <thread>

namespace reg2client
{
// A game global and what it points to (reG2's port/src/port_globals.hpp, PortGlobal): the rollback set is every one
// of them (engine/world.cpp)
struct PortGlobal
{
    const void* mVar; // the global itself
    unsigned int mSize; // its size
    unsigned int mPointeeSize; // the object it points to, if a pointer to one (0: none)
    const char* mName;
    unsigned int mOgAddr; // its address in 10.5.exe (a function's static: PortStatic's key)
};

struct Host
{
    // The rollback set: every game global (PortGlobals), a function's static by the original's address (PortStatic),
    // and the size of what NetPlay's pointer global points to
    std::span<const PortGlobal* const> (*Globals)();
    void* (*GlobalAt)(unsigned int ogAddr); // aborts with the address if none is registered there
    unsigned int (*PointeeSizeOfNetPlay)(NetPlayPtr);

    // Drawing between ticks (reG2's port/src/interpolation.hpp): a sprite's drawn offset from its game place
    struct Interp
    {
        void (*SetOffset)(SpritePtr sprite, f32 dx, f32 dy, s32 rot, f32 smoothMs);
        bool (*OffsetOf)(SpritePtr sprite, f32* dx, f32* dy, s32* rot);
        void (*GlideFrom)(SpritePtr sprite, f32 x, f32 y, f64 ticks);
        bool (*GlideOffset)(SpritePtr sprite, f32* dx, f32* dy);
        void (*SlideFrom)(SpritePtr sprite, SpritePtr from, f32 ticks, bool flash);
        void (*SnapshotResim)();
        bool (*TakeSlideMeasure)(f32* sum, f32* count);
    } interp;

    // Another player's muzzle flash drawn at its drawn gun (reG2's port/src/shot_flash.hpp)
    struct ShotFlash
    {
        void (*Add)(SpritePtr shooter, u32 tick);
        void (*Clear)();
        void (*SetTick)(u32 tick);
    } shotFlash;

    // The client's pause menu over the game (port/src/pause_menu.hpp) and the lobby's offer (port/src/menu.hpp)
    struct Menu
    {
        bool (*PauseOpen)();
        bool (*PauseHandleKey)(s32 dik, u16 typed);
        s32 (*PauseTakeChoice)();
        void (*OfferNetwork)(s32 ready, const wchar_t* vote);
        bool (*OnPlayers)();
    } menu;

    // The game's data files, by their names in the game's folder (compat's port_fopen)
    FILE* (*OpenFile)(const char* name, const char* mode);
    // The CD's script fixes (port/src/cd_scripts.hpp): a map's .scr as the 1999 CD had it
    uint32_t (*FixCdScript)(const char* name, uint8_t* data);
    // A map the server plays, with the CRC-32s of its files there (MapPrint): the file the host's copy differs in, which
    // the client then refuses the map for, or NULL to play it. NULL itself: every map is played
    const char* (*DifferingMapFile)(const char* gmp, const char* sty, const char* scr, uint32_t gmpCrc, uint32_t styCrc,
                                    uint32_t scrCrc);
    // A player's look in its font (port/src/player_looks.hpp)
    s32 (*FontRemap)(s32 font, s32 player);
    // The mixer's counters since the last call (port/src/net_hooks.hpp port_MixerStats)
    void (*MixerStats)(PortMixerStats* out);
    // The game's clock and frames (reG2's compat): what its step times are in, and the frames drawn
    struct Clock
    {
        uint32_t (*NowMs)(); // timeGetTime: the clock the game's next step time (PortStatic 0x6F5A28) is on
        unsigned long long (*NowNs)(); // port_NowNs
        double (*Speed)(); // port_ClockSpeed: the game's speed setting (GTA2_SPEED), 1 normally
        unsigned (*FrameCount)(); // port_FrameCount: frames drawn so far
    } clock;
    // The player's controls (reG2's compat): what the client reads besides the game's own input
    struct Input
    {
        bool (*PadMode)(); // port_PadMode: the gamepad gave the last input
        // The touch controls are on the screen (reG2's PortTouch::Shown): the hints name their buttons. Nullable
        bool (*TouchMode)();
        bool (*ScoresHeld)(); // port_ScoresHeld: the scoreboard's button held
        unsigned short (*TypedChar)(int dik); // port_TypedChar: the character a key's last press typed
    } input;
    // The game's own gRng.get_int(max): the particles' draws while the netcode doesn't separate them
    s16 (*GameRandInt)(s16 max);
    // The ambient traffic's car limit as the host's spawner has it now (port/src/net_hooks.hpp PortTrafficLimit)
    s32 (*TrafficLimit)();
    // While on, every HUD x position uses the centre anchor, so a group spanning the layout stays together
    // (reG2's PortUiCentred, Source/Camera.hpp)
    void (*UiCentred)(bool on);
};

const Host& TheHost();

// reG2's names for them, as the engine calls them
namespace PortInterp
{
inline void SetOffset(SpritePtr s, f32 dx, f32 dy, s32 rot, f32 smoothMs)
{
    TheHost().interp.SetOffset(s, dx, dy, rot, smoothMs);
}
inline bool OffsetOf(SpritePtr s, f32* dx, f32* dy, s32* rot)
{
    return TheHost().interp.OffsetOf(s, dx, dy, rot);
}
inline void GlideFrom(SpritePtr s, f32 x, f32 y, f64 ticks)
{
    TheHost().interp.GlideFrom(s, x, y, ticks);
}
inline bool GlideOffset(SpritePtr s, f32* dx, f32* dy)
{
    return TheHost().interp.GlideOffset(s, dx, dy);
}
inline void SlideFrom(SpritePtr s, SpritePtr from, f32 ticks, bool flash)
{
    TheHost().interp.SlideFrom(s, from, ticks, flash);
}
inline void SnapshotResim()
{
    TheHost().interp.SnapshotResim();
}
inline bool TakeSlideMeasure(f32* sum, f32* count)
{
    return TheHost().interp.TakeSlideMeasure(sum, count);
}
} // namespace PortInterp

namespace PortShotFlash
{
inline void Add(SpritePtr shooter, u32 tick)
{
    TheHost().shotFlash.Add(shooter, tick);
}
inline void Clear()
{
    TheHost().shotFlash.Clear();
}
inline void SetTick(u32 tick)
{
    TheHost().shotFlash.SetTick(tick);
}
} // namespace PortShotFlash

namespace PortPauseMenu
{
inline bool IsOpen()
{
    return TheHost().menu.PauseOpen();
}
inline bool HandleNetworkKey(s32 dik, u16 typed)
{
    return TheHost().menu.PauseHandleKey(dik, typed);
}
inline s32 TakeNetworkChoice()
{
    return TheHost().menu.PauseTakeChoice();
}
} // namespace PortPauseMenu

namespace PortMenu
{
inline void OfferNetwork(s32 ready, const wchar_t* vote)
{
    TheHost().menu.OfferNetwork(ready, vote);
}
inline bool OnPlayers()
{
    return TheHost().menu.OnPlayers();
}
} // namespace PortMenu

namespace CdScripts
{
inline uint32_t Fix(const char* name, uint8_t* data)
{
    return TheHost().FixCdScript(name, data);
}
} // namespace CdScripts

namespace MapFiles
{
inline const char* Differing(const char* gmp, const char* sty, const char* scr, uint32_t gmpCrc, uint32_t styCrc,
                             uint32_t scrCrc)
{
    return TheHost().DifferingMapFile ? TheHost().DifferingMapFile(gmp, sty, scr, gmpCrc, styCrc, scrCrc) : NULL;
}
} // namespace MapFiles

inline const PortGlobal* const* PortGlobals(size_t* count)
{
    const std::span<const PortGlobal* const> all = TheHost().Globals();
    *count = all.size();
    return all.data();
}
template <class T>
inline T& PortStatic(unsigned int ogAddr) // a linear search per use: keep it out of tight loops
{
    return *static_cast<T*>(TheHost().GlobalAt(ogAddr));
}
inline unsigned int PortPointeeSizeOf(NetPlayPtr p)
{
    return TheHost().PointeeSizeOfNetPlay(p);
}
inline s32 PortFontRemap(s32 font, s32 player)
{
    return TheHost().FontRemap(font, player);
}
inline void port_MixerStats(PortMixerStats* out)
{
    TheHost().MixerStats(out);
}
inline s32 PortTrafficLimit()
{
    return TheHost().TrafficLimit();
}
struct PortUiCentred
{
    PortUiCentred()
    {
        TheHost().UiCentred(true);
    }
    ~PortUiCentred()
    {
        TheHost().UiCentred(false);
    }
};

inline FILE* port_fopen(const char* name, const char* mode)
{
    return TheHost().OpenFile(name, mode);
}

// The compat layer's Win32 clock and sleep (reG2's port/compat): the game's clock, the host's
inline uint32_t timeGetTime()
{
    return TheHost().clock.NowMs();
}
inline void Sleep(uint32_t ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
} // namespace reg2client
