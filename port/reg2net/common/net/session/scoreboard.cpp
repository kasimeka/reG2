// reg2client: net::Scoreboard (session.hpp), which reG2 defines in session/server.cpp, for the client without the server.
#include "session.hpp"
#include "../engine/engine.hpp"
#include <stdio.h>

namespace engine = net::engine;

std::string net::Scoreboard(const net::Snapshot& snap)
{
    std::string out;
    for (const net::EntityState& e : snap.entities)
    {
        int p = 0;
        uint32_t b = 0;
        if (engine::PlayerOf(e, &p, &b))
        {
            char one[64];
            snprintf(one, sizeof(one), " %d:%d/%d(%d)@%.0f,%.0f", p, engine::PlayerFrags(e), engine::PlayerDeaths(e), engine::PlayerHealth(e),
                     engine::Blocks(e.f[0]), engine::Blocks(e.f[1]));
            out += one;
        }
    }
    return out;
}
