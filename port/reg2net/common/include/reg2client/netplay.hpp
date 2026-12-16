// The game's network layer, as reG2 answers it (net/engine/netplay.cpp, port/docs/netcode.md "Code layout"): the
// host's NetPlay and NetUi methods call these in place of DirectPlay. Without a network game they answer like a
// single-player machine; with one, the game boots it with the netcode's settings, and NetPlay::SendToAll, which the
// game calls once per network frame, is the netcode's frame hook.
#pragma once
#include "game.hpp"

namespace reg2client
{
namespace GameNetPlay
{
void Construct(NetPlayPtr self); // NetPlay::NetPlay
s32 SetProtoAndConnection(void* guid, void* buffer);
s32 InitializeConnection();
void Disconnect();
s32 DeletePlayerFromGroup(u32 player);
void GetPlayerName(wchar_t* destination, u32 player);
void SetExitGameCallBack(s32 kind, GamePtr game);
s32 CountActivePlayers();
bool WaitForPlayersSync();
s32 SendToPlayer(void* buffer, s32 player, char_type flags);
bool ReceiveGameMessage(void* buffer, s32* from, u32* size);
void SendToAll(void* buffer); // the netcode's frame hook
s32 SendPlayerIsQuitting();
s32 SendGiveUp(s32 player);
} // namespace GameNetPlay

namespace GameNetUi
{
s32 ShowNetworkUiBlocking(void* instance); // the lobby: 0 (cancelled) without a network game
s32 cb_FillSessionList(void* ui, void* names);
void CopyGameSettings(NetworkGameSettingsPtr settings);
char_type* GetMapName();
char_type* GetMapStyName();
char_type* GetMapScrName();
} // namespace GameNetUi
} // namespace reg2client
