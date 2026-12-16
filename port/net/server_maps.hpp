// port/net (port/docs/netcode.md, "Running"): a server's map lists, from the multiplayer maps (data/<name>.mmp).
#pragma once
#include "session/server.hpp"
#include <string>

namespace net
{
// A server's maps: the first (<map>, or the rotation's first) into sc.game, the rotation (<maps>, comma-separated; with
// neither, every map of data/, net::OneOfEachMap) and what a vote chooses from (the rotation, else every map there is);
// sc.game.players in: --players (0: NET_MAX_PLAYERS), the slots of every map; false: an error, printed
bool SetUpMaps(const std::string& map, const std::string& maps, ServerConfig& sc);
} // namespace net
