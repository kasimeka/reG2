// Game state the platform layer asks about (declared in compat/src/port_platform.hpp).
#include "Frontend.hpp"
#include "Game.hpp"
#include "Player.hpp"
#include "Camera.hpp"
#include "debug.hpp"
#include "menu.hpp"
#include "pause_menu.hpp"
#include "settings.hpp"
#include "net_hooks.hpp"
#include "saves.hpp"
#include "winmain.hpp"
#include <dinput.h>
#if defined(GTA2_PORT_SDL)
    #include <SDL3/SDL.h>
#endif
#if defined(__ANDROID__)
    #include "touch_controls.hpp"
#endif

bool port_GameRunning()
{
    return gGame_0x40 && !gFrontend;
}

bool port_FrontendActive()
{
    return gFrontend != NULL;
}

bool port_FrontendTyping()
{
    return gFrontend && (gFrontend->mState == FrontendState::User_Typing_New_Player_Name_3 ||
                         gFrontend->mState == FrontendState::User_Typing_Password_5);
}

bool port_ChatTyping()
{
    return port_GameRunning() && gGame_0x40->mLocalPlayer && gGame_0x40->mLocalPlayer->mIsChatting;
}

bool port_InVehicle()
{
    // The car under remote control too (REMOTE_CONTROL): the player stands on foot while a driver of his drives it.
    const Player* pPlayer = port_GameRunning() ? gGame_0x40->mLocalPlayer : NULL;
    const Ped* pPed = pPlayer ? pPlayer->GetCameraModePed() : NULL;
    return pPed && pPed->get_car();
}

int port_NetRoundPad()
{
    return port_GameRunning() && !port_ChatTyping() ? gPortNetRoundPad : 0;
}

// The netcode's hints name the touch controls' buttons while they show (Android's alone)
bool port_TouchMode()
{
#if defined(__ANDROID__)
    return PortTouch::Shown();
#else
    return false;
#endif
}

bool port_MenuUsesMouse()
{
    return port_FrontendActive() || PortPauseMenu::IsOpen();
}

bool port_DebugKeys()
{
    return bDo_debug_keys;
}

bool port_QuitMessageShown()
{
    return port_GameRunning() && gGame_0x40->mLocalPlayer &&
           (gGame_0x40->mLocalPlayer->mShowQuitMessage || PortPauseMenu::IsOpen());
}

bool port_MenuCapturing()
{
    return PortMenu::IsCapturing();
}

namespace
{
f32 ToF(Fix16 v)
{
    return v.mValue / 16384.0f;
}

Fix16 FromF(f32 v)
{
    return Fix16(static_cast<s32>(v * 16384.0f), 0);
}

// Wider than 16:9, the HUD keeps to a centred 16:9 area: an ultrawide screen's edges are out of the eye's way.
s32 HudWidth(s32 width, s32 height)
{
    const s32 max = height * 16 / 9;
    return width < max ? width : max;
}

// The 640 (or 480) wide layout scaled by the HUD scale, and what the safe area has beyond it: what lies
// in the outer sixths of the layout stays at that edge of the safe area, the rest is centred with it. Larger than the
// screen, its outer thirds stay at the edges: the top right's weapon, ammo and power-ups move as one.
f32 Offset(f32 pos, f32 layoutSize, s32 screenSize)
{
    const f32 margin = screenSize * PortSettings::SafeArea();
    const f32 extra = screenSize - 2 * margin - layoutSize * ToF(gViewCamera->mUiScale);
    const f32 edge = extra < 0 ? layoutSize / 3 : layoutSize / 6;
    return margin + (pos < edge ? 0.0f : (pos > layoutSize - edge ? extra : extra / 2));
}

bool sCentred;

// With sCentred, the centre anchor's offset in whole pixels from the left one's: where the layout fills the width,
// the group draws exactly as when anchored left.
f32 OffsetX(f32 anchor)
{
    const s32 width = HudWidth(gViewCamera->mScreenPxWidth, gViewCamera->mScreenPxHeight);
    const s32 inset = (gViewCamera->mScreenPxWidth - width) / 2;
    if (!sCentred)
    {
        return inset + Offset(anchor, 640.0f, width);
    }
    const f32 left = inset + Offset(0.0f, 640.0f, width);
    return left + static_cast<s32>(Offset(320.0f, 640.0f, width) - left + inset);
}
} // namespace

PortUiCentred::PortUiCentred()
{
    sCentred = true;
}

PortUiCentred::~PortUiCentred()
{
    sCentred = false;
}

Fix16 PortUiX(Fix16 x)
{
    if (PortPauseMenu::IsDrawingStats())
    {
        return FromF(PortPauseMenu::PlaceUi(ToF(x), false));
    }
    return FromF(ToF(x) * ToF(gViewCamera->mUiScale) + OffsetX(ToF(x)));
}

Fix16 PortUiY(Fix16 y)
{
    if (PortPauseMenu::IsDrawingStats())
    {
        return FromF(PortPauseMenu::PlaceUi(ToF(y), true));
    }
    return FromF(ToF(y) * ToF(gViewCamera->mUiScale) + Offset(ToF(y), 480.0f, gViewCamera->mScreenPxHeight));
}

// Text centred in the layout stays centred; otherwise its start (left edge) or its end (right edge)
// decides, so text beside a face or an icon keeps its place.
Fix16 PortUiStringX(const wchar_t* pStr, Fix16 x, u16 font)
{
    if (PortPauseMenu::IsDrawingStats())
    {
        return PortUiX(x);
    }
    const f32 width = static_cast<f32>(Frontend::GetMaxTextWidth(const_cast<wchar_t*>(pStr), font));
    const f32 start = ToF(x);
    const f32 centred = (640.0f - width) / 2;
    f32 anchor = 320.0f;
    if (start - centred > 1.5f || centred - start > 1.5f)
    {
        anchor = start < 640.0f / 6 ? 0.0f : (start + width > 640.0f * 5 / 6 ? 640.0f : 320.0f);
    }
    return FromF(start * ToF(gViewCamera->mUiScale) + OffsetX(anchor));
}

// The layout fits the safe area's height on wide screens, its width on tall ones. Scaled up, it can go
// past the height (its edges stay anchored) but not the width, which its texts span. In fixed point:
// the defaults give the scale the screen alone gives.
Fix16 PortHudUiScale(u32 width, u32 height)
{
    const Fix16 safe = FromF(1 - 2 * PortSettings::SafeArea());
    const Fix16 byWidth = Fix16(HudWidth(width, height)) / 640 * safe;
    const Fix16 byHeight = Fix16(height) / 480 * safe;
    const Fix16 scale = (byHeight < byWidth ? byHeight : byWidth) * FromF(PortSettings::HudScale());
    return scale < byWidth ? scale : byWidth;
}

Fix16 PortScreenUiScale()
{
    const Fix16 byWidth = Fix16(gViewCamera->mScreenPxWidth) / 640;
    const Fix16 byHeight = Fix16(gViewCamera->mScreenPxHeight) / 480;
    return byHeight < byWidth ? byHeight : byWidth;
}

Fix16 PortViewWidthFactor()
{
    const s32 width = gViewCamera->mScreenPxWidth;
    const s32 width_4_3 = gViewCamera->mScreenPxHeight * 4 / 3;
    return width > width_4_3 && width_4_3 > 0 ? FromF(static_cast<f32>(width) / width_4_3) : Fix16(1);
}

bool gPortScriptView;

bool PortReplaying()
{
    return PortSaves::Replaying();
}

Fix16 PortScriptViewWidthFactor(const Camera* pCam)
{
    const Fix16 wide = Fix16(16 * 3) / Fix16(9 * 4); // a 16:9 screen's width over a 4:3 one's
    if (PortSaves::Replaying())
    {
        return Fix16(1); // a demo or replay plays as recorded: the original's 4:3 box
    }
    // A network game: the same on every end, whatever each one's screen.
    if (bStartNetworkGame)
    {
        return wide;
    }
    const s32 width = pCam->mScreenPxWidth * 3, width_4_3 = pCam->mScreenPxHeight * 4;
    if (width <= width_4_3 || width_4_3 <= 0)
    {
        return Fix16(1);
    }
    // Solo: the screen's own width, past 16:9 the same as 16:9 (an ultrawide sees no more)
    const Fix16 factor = Fix16(width) / Fix16(width_4_3);
    return factor < wide ? factor : wide;
}

#if defined(GTA2_PORT_SDL)
void port_FlushRegistry();

// A phone can end an app in the background without warning: the game waits in the pause menu, and the settings a menu
// holds back are written.
void port_EnterBackground()
{
    Player* pPlayer = port_GameRunning() ? gGame_0x40->mLocalPlayer : NULL;
    if (pPlayer && !PortPauseMenu::IsOpen())
    {
        PortPauseMenu::HandleKey(DIK_ESCAPE, pPlayer);
    }
    port_FlushRegistry();
    SDL_Log("In the background: %s, settings written", pPlayer ? "game paused" : "no game");
}

// A network game goes on while its player looks away, so only a solo game waits.
void port_GameAway()
{
    Player* pPlayer = port_GameRunning() && !gPortNetFrameLoop ? gGame_0x40->mLocalPlayer : NULL;
    if (pPlayer && !PortPauseMenu::IsOpen())
    {
        PortPauseMenu::HandleKey(DIK_ESCAPE, pPlayer);
        port_FlushRegistry();
        SDL_Log("Away: game paused, settings written");
    }
}
#endif
