// Joins a reG2 server as this build without a game: what it answers (its build, if another; its map, if welcomed).
// probe HOST [PORT]
#include "session/client.hpp"
#include "reg2client/reg2client.hpp"
#include "reg2client/session.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s HOST [PORT]\n", argv[0]);
        return 2;
    }
    // No game: a Host whose services find no game files and do nothing (the hello reads the game's files' hashes)
    static reg2client::Host host{};
    host.OpenFile = [](const char*, const char*) -> FILE* { return nullptr; };
    host.FixCdScript = [](const char*, uint8_t*) -> uint32_t { return 0; };
    host.clock.NowMs = [] { return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    host.clock.NowNs = [] { return (unsigned long long)std::chrono::steady_clock::now().time_since_epoch().count(); };
    host.clock.Speed = [] { return 1.0; };
    static reg2client::Game game{};
    reg2client::Init(game, host);
    std::string error;
    const reg2client::JoinRequest request{argv[1], argc > 2 ? (uint16_t)atoi(argv[2]) : net::kDefaultPort, "probe"};
    printf("joining as reG2 %s\n", reg2client::Build());
    if (!reg2client::Join(request, &error))
    {
        printf("join: %s\n", error.c_str());
        return 1;
    }
    net::engine::NetworkGame welcome;
    for (int i = 0; i < 1000; i++)
    {
        const reg2client::JoinStatus r = reg2client::PollJoin(&welcome, &error);
        if (r == reg2client::JoinStatus::Failed)
        {
            printf("%s\n", error.c_str());
            return 0;
        }
        if (r == reg2client::JoinStatus::Welcomed)
        {
            printf("welcomed: %s %s %s, %d players, tick %d ms\n", welcome.gmp.c_str(), welcome.sty.c_str(), welcome.scr.c_str(),
                   welcome.players, welcome.tickMs);
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    printf("no answer in 10 s\n");
    return 1;
}
