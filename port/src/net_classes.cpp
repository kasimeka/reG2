// The game's network layer (NetPlay, NetUi) for the port, in place of DirectPlay (NetPlay.cpp, NetUi.cpp): the netcode
// packages' answers (reg2client::GameNetPlay, GameNetUi: port/reg2net), which answer like a single-player machine
// without a network game, and with one boot it with its settings and make NetPlay::SendToAll the netcode's frame hook.
#include "NetPlay.hpp"
#include "NetUi.hpp"
#include "sound_obj.hpp"
#include "reg2net.hpp"
#include "reg2client/netplay.hpp"
#include "reg2client/sound_pool.hpp"

DEFINE_GLOBAL(NetPlay, gNetPlay, 0x7071E8);

// The audio entities' entries from the packages' fixed pool in the rollback set (port/docs/netcode.md, "The rollback
// set"): a client restoring an older world brings them back with the rest instead of pointers to freed ones
void* SoundPosEntry::operator new(size_t size)
{
    return reg2client::SoundPosNew(size);
}

void SoundPosEntry::operator delete(void* p)
{
    reg2client::SoundPosDelete(p);
}

NetPlay::NetPlay()
{
    PortReg2Net_Init();
    reg2client::GameNetPlay::Construct(reg2client::NetPlayPtr(this));
}

NetPlay::~NetPlay()
{
}

s32 NetPlay::SetProtoAndConnection(GUID* pProtocolGuid, Network_Buffer* pUseThisConnection)
{
    return reg2client::GameNetPlay::SetProtoAndConnection(pProtocolGuid, pUseThisConnection);
}
s32 NetPlay::InitializeConnection()
{
    return reg2client::GameNetPlay::InitializeConnection();
}
void NetPlay::Disconnect()
{
    reg2client::GameNetPlay::Disconnect();
}
s32 NetPlay::DeletePlayerFromGroup(u32 idx)
{
    return reg2client::GameNetPlay::DeletePlayerFromGroup(idx);
}
void NetPlay::GetPlayerName(wchar_t* Destination, u32 idx)
{
    reg2client::GameNetPlay::GetPlayerName(Destination, idx);
}
void NetPlay::SetExitGameCallBack(s32 pFunc, Game* pGame)
{
    reg2client::GameNetPlay::SetExitGameCallBack(pFunc, reg2client::GamePtr(pGame));
}
s32 NetPlay::CountActivePlayers()
{
    return reg2client::GameNetPlay::CountActivePlayers();
}
bool NetPlay::WaitForPlayersSync()
{
    return reg2client::GameNetPlay::WaitForPlayersSync();
}
s32 NetPlay::SendToPlayer(Network_Buffer* pSendData, s32 player_idx, char_type delayed_ticks)
{
    return reg2client::GameNetPlay::SendToPlayer(pSendData, player_idx, delayed_ticks);
}
bool NetPlay::ReceiveGameMessage(Network_Buffer* pOut, s32* pPlayerIdx, u32* packet_subtype)
{
    return reg2client::GameNetPlay::ReceiveGameMessage(pOut, pPlayerIdx, packet_subtype);
}
// The game sends this machine's input for the next tick: the netcode's frame hook
void NetPlay::SendToAll(Network_Buffer* pSendData)
{
    reg2client::GameNetPlay::SendToAll(pSendData);
}
s32 NetPlay::SendPlayerIsQuitting()
{
    return reg2client::GameNetPlay::SendPlayerIsQuitting();
}
s32 NetPlay::SendGiveUp(s32 value)
{
    return reg2client::GameNetPlay::SendGiveUp(value);
}

NetUi::NetUi()
{
}
NetUi::~NetUi()
{
}
// The lobby: "cancelled" (0) without a network game, so Start_NetworkGame starts none
s32 NetUi::ShowNetworkUiBlocking(HINSTANCE hInstance)
{
    return reg2client::GameNetUi::ShowNetworkUiBlocking((void*)hInstance);
}
s32 __stdcall NetUi::cb_FillSessionList(NetUi* pThis, Network_NameList* pSessions)
{
    return reg2client::GameNetUi::cb_FillSessionList(pThis, pSessions);
}
void NetUi::CopyGameSettings(NetworkGameSettings* pSettings)
{
    reg2client::GameNetUi::CopyGameSettings(reg2client::NetworkGameSettingsPtr(pSettings));
}
char_type* NetUi::GetMapName()
{
    return reg2client::GameNetUi::GetMapName();
}
char_type* NetUi::GetMapStyName()
{
    return reg2client::GameNetUi::GetMapStyName();
}
char_type* NetUi::GetMapScrName()
{
    return reg2client::GameNetUi::GetMapScrName();
}
