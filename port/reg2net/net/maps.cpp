// port/net (port/docs/netcode.md, "Running"): see maps.hpp.
#include "maps.hpp"
#include "core/map_players.hpp"
#include "core/protocol.hpp"
#include "core/player_limit.hpp"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reg2client/host.hpp"
using namespace reg2client;

namespace
{
std::string GameFolder()
{
    return "the game folder"; // reg2client: the host's, which opens the game's files (port_fopen)
}

// The PLAYER_PEDs of data/<scr> (-1: unreadable)
int ScriptPlayerPeds(const std::string& scr)
{
    FILE* f = port_fopen(("data/" + scr).c_str(), "rb"); // the port's: whatever the case, as the game opens it
    if (!f)
    {
        return -1;
    }
    std::vector<uint8_t> data(6000 * 2 + 65536);
    const size_t n = fread(data.data(), 1, data.size(), f);
    fclose(f);
    return net::ScriptPlayerPeds(data.data(), n);
}

// data/<name>.mmp's files into <g> ([MapFiles] GMPFile, STYFile, SCRFile) and the players it is made for into <players>
// (net::MapPlayers); false: no such map (printed if <required>), one of its files missing, names a client would refuse
// (net::BareFileName) or a script without players, printed
bool ReadMmp(const std::string& name, net::engine::NetworkGame& g, bool required, int* players)
{
    if (!net::BareFileName(name, ""))
    {
        fprintf(stderr, "net: %s: a map's name is letters, digits, - and _ (at most %u)\n", name.c_str(), (unsigned)net::kMaxFileName);
        return false;
    }
    FILE* f = port_fopen(("data/" + name + ".mmp").c_str(), "r");
    if (!f)
    {
        if (required)
        {
            fprintf(stderr, "net: no map data/%s.mmp in %s\n", name.c_str(), GameFolder().c_str());
        }
        return false;
    }
    char line[512];
    int playerCount = 0;
    while (fgets(line, sizeof(line), f))
    {
        char key[64], value[260];
        if (sscanf(line, " %63[^= ] = %259[^\r\n]", key, value) == 2)
        {
            for (size_t n = strlen(value); n && isspace((unsigned char)value[n - 1]); n--)
            {
                value[n - 1] = 0; // "redneck_arena.gmp "
            }
            if (!strcmp(key, "PlayerCount"))
            {
                playerCount = atoi(value);
            }
            else if (!strcmp(key, "GMPFile"))
            {
                g.gmp = value;
            }
            else if (!strcmp(key, "STYFile"))
            {
                g.sty = value;
            }
            else if (!strcmp(key, "SCRFile"))
            {
                g.scr = value;
            }
        }
    }
    fclose(f);
    if (g.gmp.empty() || g.sty.empty() || g.scr.empty())
    {
        fprintf(stderr, "net: data/%s.mmp in %s: no GMPFile, STYFile or SCRFile\n", name.c_str(), GameFolder().c_str());
        return false;
    }
    const std::string bad = net::BadMapName(name, g.gmp, g.sty, g.scr);
    if (!bad.empty())
    {
        fprintf(stderr, "net: data/%s.mmp: its %s file isn't a plain file name in data/ (letters, digits, - and _, at most %u, and its extension)\n",
                name.c_str(), bad.c_str(), (unsigned)net::kMaxFileName);
        return false;
    }
    bool found = true;
    for (const std::string* file : {&g.gmp, &g.sty, &g.scr})
    {
        FILE* data = port_fopen(("data/" + *file).c_str(), "rb"); // the port's: whatever the case, as the game opens it
        if (data)
        {
            fclose(data);
        }
        else
        {
            fprintf(stderr, "net: data/%s.mmp's data/%s isn't in %s\n", name.c_str(), file->c_str(), GameFolder().c_str());
            found = false;
        }
    }
    if (!found)
    {
        return false;
    }
    const int peds = ScriptPlayerPeds(g.scr);
    *players = net::MapPlayers(peds, playerCount);
    if (*players < 1)
    {
        fprintf(stderr, "net: data/%s.mmp's script data/%s %s\n", name.c_str(), g.scr.c_str(), peds < 0 ? "isn't a script" : "has no PLAYER_PED");
        return false;
    }
    return true;
}

} // namespace

bool net::Playable(const std::string& name, const std::string& gmp, const char* then)
{
    FILE* f = port_fopen(("data/" + gmp).c_str(), "rb"); // the port's: whatever the case, as the game opens it
    std::vector<uint8_t> data;
    if (f)
    {
        std::vector<uint8_t> buffer(1 << 16);
        size_t n;
        while ((n = fread(buffer.data(), 1, buffer.size(), f)) > 0)
        {
            data.insert(data.end(), buffer.begin(), buffer.begin() + n);
        }
        fclose(f);
    }
    const int zones = net::GmpRestartZones(data.data(), data.size());
    if (zones > 0)
    {
        return true;
    }
    if (then)
    {
        fprintf(stderr, "net: warning: %s (data/%s) %s, not playable: %s\n", name.c_str(), gmp.c_str(),
                zones < 0 ? "isn't a map" : "has no restart zone", then);
    }
    return false;
}

int net::MapOwnPlayers(const std::string& name)
{
    engine::NetworkGame g;
    int players = 0;
    return ReadMmp(name, g, false, &players) ? players : 0;
}

std::string net::MapTitle(const std::string& name)
{
    if (!BareFileName(name, ""))
    {
        return name;
    }
    FILE* f = port_fopen(("data/" + name + ".mmp").c_str(), "r");
    if (!f)
    {
        return name;
    }
    std::string title;
    char line[512];
    while (fgets(line, sizeof(line), f) && title.empty())
    {
        char key[64], value[260];
        if (sscanf(line, " %63[^= ] = %259[^\r\n]", key, value) == 2 && !strcmp(key, "Description"))
        {
            title = value;
        }
    }
    fclose(f);
    while (!title.empty() && isspace((unsigned char)title.back()))
    {
        title.pop_back();
    }
    // " 6player", " 3Player", " 10player", " 4 player"
    std::string lower = title;
    for (char& c : lower)
    {
        c = (char)tolower((unsigned char)c);
    }
    if (lower.size() > 6 && lower.compare(lower.size() - 6, 6, "player") == 0)
    {
        size_t end = lower.size() - 6;
        end -= end && lower[end - 1] == ' ';
        size_t start = end;
        while (start && isdigit((unsigned char)lower[start - 1]))
        {
            start--;
        }
        if (start < end && start && lower[start - 1] == ' ')
        {
            title.erase(start - 1);
        }
    }
    return title.empty() ? name : title;
}
