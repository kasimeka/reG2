// port/net (port/docs/netcode.md, "Running"): a server's map lists, see server_maps.hpp. The maps themselves are the
// netcode packages' (port/reg2net, common's maps.hpp).
#include "server_maps.hpp"
#include "cmdline.hpp"
#include "maps.hpp"
#include "core/map_players.hpp"
#include "core/player_limit.hpp"
#include <SDL3/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
std::string GameFolder()
{
    char* dir = SDL_GetCurrentDirectory();
    const std::string s = dir ? dir : "the game folder";
    SDL_free(dir);
    return s;
}

// Every playable map of data/, once each (net::OneOfEachMap), by name
std::vector<net::MapFiles> DataMaps()
{
    std::vector<net::MapFiles> all;
    std::vector<net::MapChoice> choices;
    int count = 0;
    char** files = SDL_GlobDirectory("data", "*.mmp", SDL_GLOB_CASEINSENSITIVE, &count);
    for (int i = 0; files && i < count; i++)
    {
        const std::string name = std::string(files[i]).substr(0, strlen(files[i]) - 4);
        net::engine::NetworkGame g;
        int players = 0;
        if (net::ReadMmp(name, g, false, &players) && net::Playable(name, g.gmp, "left out"))
        {
            all.push_back(net::MapFiles{name, g.gmp, g.sty, g.scr, players});
            choices.push_back(net::MapChoice{name, g.gmp, g.sty, players});
        }
    }
    SDL_free(files);
    std::vector<net::MapFiles> maps;
    for (size_t i : net::OneOfEachMap(choices))
    {
        maps.push_back(all[i]);
    }
    return maps;
}
} // namespace

bool net::SetUpMaps(const std::string& firstMap, const std::string& maps, ServerConfig& sc)
{
    std::string map = firstMap;
    // The rotation: each a map's files, the first played first
    for (const std::string& name : maps.empty() ? std::vector<std::string>() : SplitCommas(maps))
    {
        engine::NetworkGame files;
        int players = 0;
        if (!ReadMmp(name, files, true, &players))
        {
            return false;
        }
        if (Playable(name, files.gmp, "left out of the rotation"))
        {
            sc.maps.push_back(MapFiles{name, files.gmp, files.sty, files.scr, players});
        }
    }
    if (!maps.empty() && sc.maps.empty())
    {
        fprintf(stderr, "net: --maps %s: no map there is playable\n", maps.c_str());
        return false;
    }
    // Neither --maps nor --map: every map there is, in turn
    if (maps.empty() && map.empty())
    {
        sc.maps = DataMaps();
        if (sc.maps.empty())
        {
            fprintf(stderr, "net: no playable map (data/*.mmp) in %s\n", GameFolder().c_str());
            return false;
        }
    }
    if (!sc.maps.empty())
    {
        map = sc.maps[0].name;
    }
    const int asked = sc.game.players;
    int firstPlayers = 0;
    if (!ReadMmp(map, sc.game, true, &firstPlayers) || !Playable(map, sc.game.gmp, "the server can't play it"))
    {
        return false;
    }
    // What a vote chooses from: the rotation, else every map there is
    sc.voteMaps = sc.maps.size() < 2 ? DataMaps() : sc.maps;
    // By name, else by script (Mini City's .mmp files share one, each its own player count)
    sc.currentMap = -1;
    for (size_t m = 0; m < sc.voteMaps.size(); m++)
    {
        sc.currentMap = sc.currentMap < 0 && sc.voteMaps[m].scr == sc.game.scr ? (int)m : sc.currentMap;
    }
    for (size_t m = 0; m < sc.voteMaps.size(); m++)
    {
        sc.currentMap = SDL_strcasecmp(sc.voteMaps[m].name.c_str(), map.c_str()) == 0 ? (int)m : sc.currentMap;
    }
    if (sc.currentMap < 0) // a map of its own: in the list too
    {
        sc.voteMaps.insert(sc.voteMaps.begin(), MapFiles{map, sc.game.gmp, sc.game.sty, sc.game.scr, firstPlayers});
        sc.currentMap = 0;
    }
    // Every map has the server's slots: past its PLAYER_PEDs, players start at its restart zones (engine/starts.cpp)
    sc.slots = asked ? asked : kMaxPlayers;
    sc.game.players = sc.slots;
    std::string fewer;
    for (const MapFiles& m : sc.maps.empty() ? std::vector<MapFiles>{sc.voteMaps[sc.currentMap]} : sc.maps)
    {
        if (m.players < sc.slots)
        {
            fewer += (fewer.empty() ? "" : ", ") + MapTitle(m.name) + " (" + std::to_string(m.players) + ")";
        }
    }
    if (!fewer.empty())
    {
        printf("net: warning: maps made for fewer than %d players, whose scripts may leave the others out: %s\n", sc.slots, fewer.c_str());
    }
    std::string rotation;
    for (const MapFiles& m : sc.maps)
    {
        rotation += (rotation.empty() ? "" : ", ") + m.name;
    }
    if (sc.maps.size() > 1)
    {
        printf("net: maps in turn: %s\n", rotation.c_str());
    }
    return true;
}
