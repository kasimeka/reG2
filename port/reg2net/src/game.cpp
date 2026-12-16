// The tables the host hands over (game.hpp, host.hpp), the hooks the netcode sets (hooks.hpp), and the constants
// reG2's fix16.hpp and ang16.hpp name (their values are reG2's: Source/CarPhysics.cpp, fix16.cpp, Object_5C.cpp).
#include "reg2client/game.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/host.hpp"
#include "reg2client/reg2client.hpp"
#include <cassert>

namespace reg2client
{
namespace
{
const Game* sGame;
const Host* sHost;
} // namespace

Hooks& Init(const Game& game, const Host& host)
{
    sGame = &game;
    sHost = &host;
    gSin_table = const_cast<Fix16*>(game.sinTable);
    gCos_table = const_cast<Fix16*>(game.cosTable);
    return gHooks;
}

const Game& TheGame()
{
    assert(sGame && "reg2client::Init first");
    return *sGame;
}

const Host& TheHost()
{
    assert(sHost && "reg2client::InitHost first");
    return *sHost;
}

Hooks gHooks;

Fix16* gSin_table;
Fix16* gCos_table;
Fix16 kFP16Zero_6FE20C(0);
Fix16 kFPZero(0);
Fix16 kFpZero_6F8E10(0);
Fix16 kFP16One256th(0x40, 0);
Fix16 kFpOne256th_6F8CF0(0x40, 0);
Ang16 kAng180_669156(720);
} // namespace reg2client
