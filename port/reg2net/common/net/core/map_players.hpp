// port/net core (port/docs/netcode.md, "Maps and players"): how many players a multiplayer map is made for, shown to
// players (every map has the server's slots). Its script makes a ped for each (PLAYER_PED,
// ScriptThread::Handle_PLAYER_PED): the PLAYER_PEDs, at most the .mmp's PlayerCount when it has one (maps since Vike's
// 11.3 leave it out), at most kMaxPlayers.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace net
{
// The PLAYER_PED declarations of a compiled script (data/<name>.scr, as ScriptManager::Load reads it); -1: too short
int ScriptPlayerPeds(const uint8_t* scr, size_t size);
// <mmpPlayerCount> 0: none in the .mmp
int MapPlayers(int scriptPlayerPeds, int mmpPlayerCount);
// The restart zones of a map (data/<name>.gmp, its ZONE chunk), where the game starts and respawns a network game's
// players: a map without one isn't playable (Player::InitializePlayerState's fatal error). -1: not a map
int GmpRestartZones(const uint8_t* gmp, size_t size);

struct MapChoice // a data/<name>.mmp
{
    std::string name, gmp, sty;
    int players = 0;
};
// A server's maps without --maps or --map: each map once, sorted by name. Of the .mmp files sharing a .gmp and a .sty
// (the original's -2p to -6p of one map) the one made for the most players. Indices into <maps>
std::vector<size_t> OneOfEachMap(const std::vector<MapChoice>& maps);
} // namespace net
