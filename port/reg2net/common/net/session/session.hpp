// port/net (port/docs/netcode.md, "How it works"): what the server (server.hpp) and the client (client.hpp) share. Both run
// inside the game's network frame (engine::SetFrameHook), before drawing: a server's after a tick, a client's before it.
#pragma once
#include "../core/fixed.hpp"
#include "../core/player_limit.hpp"
#include "../core/snapshot.hpp"
#include <string>

namespace net
{
const int kRing = 64; // ticks of snapshots, commands and baselines kept (by tick % kRing)

// A value per player of the game, by slot
template <class T>
using PerPlayer = FixedVector<T, kMaxPlayers>;

// " p:f/d(h)@x,y": per player, frags/deaths (health) and where
std::string Scoreboard(const Snapshot& snap);
} // namespace net
