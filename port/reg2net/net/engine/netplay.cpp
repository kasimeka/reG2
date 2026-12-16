// port/net (port/docs/netcode.md, "Code layout"): the game's network layer (NetPlay, NetUi) for the port, in place of
// DirectPlay (NetPlay.cpp, NetUi.cpp). Without a network game it answers like a single-player machine: no players,
// no messages. With one (StartNetworkGame, or the GTA2_OFFLINE_MP experiment) the game boots a network game with
// its settings, and NetPlay::SendToAll, which the game calls once per network frame (a server's after the tick, a
// client's before it), is the netcode's frame hook. Remote players are never "in use" here, so the game never waits
// for their messages: the netcode sets every player's input itself.
#include "internal.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reg2client/game.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/netplay.hpp"
using namespace reg2client;


namespace
{
net::engine::NetworkGame gNetGame;
bool gActive;
bool gChecked;
net::engine::FrameHook gHook;
bool gNextPending; // a map change: the game that ends goes straight into the next (gPortNextNetworkGame)
int gNextPlayers; // its players: PlayerCount stays the running game's until then
int gNextLocal; // this machine's player in it
int gGeneration; // the games started since the boot's
void* gHookUser;
bool NextNetworkGame(); // gPortNextNetworkGame

// gPortWorldStill: the results between rounds, on the server and the clients alike (the round's state is in the world
// entity), and a map change's pause: the last frame stays till the next game, not the old one running on unsynced
bool WorldStill()
{
    return net::WorldStandsStill(net::engine::CurrentRound().phase) || net::engine::MapChangePending();
}

// GTA2_OFFLINE_MP=<players>:<gmp>:<sty>:<scr>[:<game type 1-3>] (port/docs/netcode.md, "Measurements behind the design"): a local
// network game without the netcode, only player 0 with input
void CheckEnvironment()
{
    if (gChecked)
    {
        return;
    }
    gChecked = true;
    const char* env = getenv("GTA2_OFFLINE_MP");
    if (gActive || !env)
    {
        return;
    }
    std::string fields[5];
    int n = 0;
    for (const char* p = env; *p && n < 5; n++)
    {
        const char* end = strchr(p, ':');
        fields[n] = end ? std::string(p, end) : std::string(p);
        p = end ? end + 1 : p + strlen(p);
    }
    net::engine::NetworkGame g;
    const int players = atoi(fields[0].c_str());
    g.players = players < 1 ? 1 : players > MAX_PLAYERS ? MAX_PLAYERS : players;
    if (g.players != players)
    {
        printf("net: GTA2_OFFLINE_MP: %d players, not %s (1-%d)\n", g.players, fields[0].c_str(), MAX_PLAYERS);
    }
    g.gmp = fields[1];
    g.sty = fields[2];
    g.scr = fields[3];
    g.gameType = n > 4 ? atoi(fields[4].c_str()) : 1;
    net::engine::StartNetworkGame(g);
}

bool Active()
{
    CheckEnvironment();
    return gActive;
}
} // namespace

int net::engine::MaxWantedStars()
{
    return gNetGame.police;
}

void net::engine::StartNetworkGame(const NetworkGame& game)
{
    gNetGame = game;
    gActive = true;
    gChecked = true;
    gPortNextNetworkGame = NextNetworkGame;
    gPortWorldStill = WorldStill;
    gPortTagTimeCounts = true;
    gPortGroundedObjects = true;
    gPortPlayersDeathCry = true;
    gPortFullQueueRanked = true;
    gPortScoreBonusHook = net::engine::ScoreBonus;
    gPortKillCamTicks = KillCamTicks;
    gPortSpawnKit = gNetGame.kit ? SpawnKit : NULL;
    PortSetNetworkCameraZoom(gNetGame.zoom);
    gPortDeathViewPed = DeathCamera;
    gPortCorpseKept = CorpseKept;
    InstallStarts(true);
    InstallCarTurns(true);
    InstallNetworkViews(true);
    gNetPlay->mPlayerIdx = game.localPlayer;
    gNetPlay->mN2.mPlayersCount = 2; // > 1: the game calls SendToAll every frame
}

namespace
{
bool gLeftForMenu;
} // namespace

void net::engine::LeaveForMenu()
{
    gLeftForMenu = true;
    if (gGame_0x40)
    {
        gGame_0x40->ExitGameNoBonus(1, GameExitType::PlayerQuit_2);
    }
}

bool net::engine::LeftForMenu()
{
    return gLeftForMenu;
}

bool net::engine::GameClosed()
{
    return gGame_0x40 && gGame_0x40->GetExitType() == GameExitType::CloseGameImmediately_1;
}

// What a client's network game set that a single-player game would keep: the network game itself (the NetPlay
// answers), the client mode's switches (no traffic, peds, scripts, police: set every frame in ClientModeFrame), the
// replicas, the status over the frame
void net::engine::StopNetworkGame()
{
    gLeftForMenu = false;
    gActive = false;
    gPortWorldStill = NULL;
    SoundLogStop();
    gPortTagTimeCounts = false;
    gPortGroundedObjects = false;
    gPortPlayersDeathCry = false;
    gPortFullQueueRanked = false;
    gPortChatChar = NULL;
    gPortScoreBonusHook = NULL;
    gPortKillCamTicks = NULL;
    gPortSpawnKit = NULL;
    gPortDeathViewPed = NULL;
    gPortCorpseKept = NULL;
    InstallStarts(false);
    InstallCarTurns(false);
    InstallNetworkViews(false);
    gNetPlay->mPlayerIdx = 0;
    gNetPlay->mN2.mPlayersCount = 0;
    // Off, not as before: a network game cleared them at its start (ClearDebugFlags)
    bSkip_recycling = false;
    bSkip_dummies = false;
    bSkip_mission = false;
    bSkip_police = false;
    bSkip_ambulance = false;
    bSkip_fire_engines = false;
    bSkip_buses = false;
    gPortNetRoundPad = 0;
    gPortKeepWantedPoints = false;
    gPortNoOwnBus = false;
    gPortServerDespawns = false;
    gPortServerKillNotices = false;
    gPortServerKillAwards = false;
    gPortProtectsPlayers = false;
    gPortCarMayExplode = NULL;
    gPortPedMayDie = NULL;
    gPortCharSolid = NULL;
    gPortPedMayFire = NULL;
    gPortMayPullOut = NULL;
    gPortPedMayGo = NULL;
    gPortScriptCommandRuns = NULL;
    ClearRandOwners();
    ResetForNewGame();
    gGeneration++;
    SetNetStatus("", "");
}

namespace
{
// winmain.cpp, a network game over: the next at once when the netcode changed the map
bool NextNetworkGame()
{
    if (!gNextPending)
    {
        return false;
    }
    gNextPending = false;
    net::engine::PrintSoundDiag("the old game's end");
    // The game takes the map's files from its session, which Start_NetworkGame set once for the first game
    char path[260];
    snprintf(path, sizeof(path), "data\\%s", gNetGame.gmp.c_str());
    gGameSession->SetMapName(path);
    snprintf(path, sizeof(path), "data\\%s", gNetGame.sty.c_str());
    gGameSession->SetStyleName(path);
    snprintf(path, sizeof(path), "data\\%s", gNetGame.scr.c_str());
    gGameSession->SetScriptName(path);
    gNetGame.players = gNextPlayers;
    gNetGame.localPlayer = gNextLocal;
    gNetPlay->mPlayerIdx = gNextLocal; // the new Game's mLocalPlayerIdx (winmain.cpp)
    net::engine::ResetForNewGame();
    gGeneration++;
    return true;
}
} // namespace

void net::engine::SetNextMap(const std::string& gmp, const std::string& sty, const std::string& scr, int players, int localPlayer)
{
    gNextPlayers = players;
    gNextLocal = localPlayer;
    gNetGame.gmp = gmp;
    gNetGame.sty = sty;
    gNetGame.scr = scr;
    gNextPending = true;
}

bool net::engine::MapChangePending()
{
    return gNextPending;
}

int net::engine::GameGeneration()
{
    return gGeneration;
}

void net::engine::SetFrameHook(FrameHook hook, void* user)
{
    gHook = hook;
    gHookUser = user;
}

void reg2client::GameNetPlay::Construct(NetPlayPtr self)
{
    self->mbModem = 0;
    self->mModemNum = 0;
    self->mbIsHost = 0;
    self->mPlayerIdx = 0;
    self->mReceiveDisabled = 1;
    self->mTimeDiff = 0;
    self->mCount = 0;
    memset(self->mN2.self, 0, Network_Game_SessionView::Size());
}

s32 reg2client::GameNetPlay::SetProtoAndConnection(void*, void*)
{
    return Active();
}
s32 reg2client::GameNetPlay::InitializeConnection()
{
    return Active();
}
void reg2client::GameNetPlay::Disconnect()
{
}
s32 reg2client::GameNetPlay::DeletePlayerFromGroup(u32)
{
    return 0;
}
void reg2client::GameNetPlay::GetPlayerName(wchar_t* Destination, u32)
{
    Destination[0] = 0;
}
void reg2client::GameNetPlay::SetExitGameCallBack(s32, GamePtr)
{
}
s32 reg2client::GameNetPlay::CountActivePlayers()
{
    return Active() ? gNetGame.players : 0;
}
bool reg2client::GameNetPlay::WaitForPlayersSync()
{
    return Active();
}
s32 reg2client::GameNetPlay::SendToPlayer(void*, s32, char_type)
{
    return 0;
}
bool reg2client::GameNetPlay::ReceiveGameMessage(void*, s32*, u32*)
{
    return 0;
}
// The game sends this machine's input for the next tick: the netcode's frame hook
void reg2client::GameNetPlay::SendToAll(void*)
{
    if (gHook)
    {
        gHook(gHookUser);
    }
}
s32 reg2client::GameNetPlay::SendPlayerIsQuitting()
{
    return 0;
}
s32 reg2client::GameNetPlay::SendGiveUp(s32)
{
    return 0;
}

// The lobby: "cancelled" (0) without a network game, so Start_NetworkGame starts none
s32 reg2client::GameNetUi::ShowNetworkUiBlocking(void*)
{
    return Active();
}
s32 reg2client::GameNetUi::cb_FillSessionList(void*, void*)
{
    return 0;
}
void reg2client::GameNetUi::CopyGameSettings(NetworkGameSettingsPtr pSettings)
{
    if (Active())
    {
        pSettings->mGameSpeed = 2; // 33 ms; the netcode sets its own tick length after the boot
        pSettings->mFragLimit = 0x7FFFFFFF; // the limits are the netcode's (rounds.cpp): none the game would end on
        pSettings->mGameType = gNetGame.gameType;
        pSettings->mPoliceOn = gNetGame.police != 0;
        pSettings->mGameTimeLimit = 0; // (0: no timer)
    }
}
char_type* reg2client::GameNetUi::GetMapName()
{
    return (char_type*)gNetGame.gmp.c_str();
}
char_type* reg2client::GameNetUi::GetMapStyName()
{
    return (char_type*)gNetGame.sty.c_str();
}
char_type* reg2client::GameNetUi::GetMapScrName()
{
    return (char_type*)gNetGame.scr.c_str();
}
