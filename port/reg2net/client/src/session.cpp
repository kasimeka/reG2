// reG2's port/net/net_main.cpp, its client half (session.hpp): the join, the network game's setup and its hooks, and
// the leave. Not here: reG2's command line, server, replay, watchdog, signals and crash report, which are its program's.
#include "reg2client/session.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/rand/owner.hpp"
#include "reg2client/rand/state.hpp"
#include "engine/dev/dev.hpp"
#include "session/client.hpp"
#include <cstdio>
#include <memory>

namespace reg2client
{
namespace
{
std::unique_ptr<net::Client> gClient;
net::engine::NetworkGame gWelcomed;
int gTickMs = 33;
std::string gLeftWhy;

void OnFrame(void*)
{
    if (net::engine::GameRunning())
    {
        net::engine::SetTickMs(gTickMs); // every frame: a new round's or map's game starts at the default
    }
    gClient->Frame();
}

void AfterTick()
{
    gClient->AfterTick();
}

// Before any network game's start: what the client draws its random numbers from, and its overlay
void NetworkSetup()
{
    gPortCrashHook = net::engine::DebugOnCrash;
    PortRand::SetSoundSeparate(true); // sound draws its own random numbers: a resimulation without sound draws the same
    PortRand::SetParticleSeparate(true); // and particles: a resimulation makes the flames it made before
    net::engine::SetRandOwners(true); // and each entity and server service its own: the same wherever it runs
    gPortDrawOverlay = net::engine::DrawOverlay; // the ping, an outage, and (GTA2_NET_MARKER) where the newest snapshot has us
    gPortDrawNetStandings = net::engine::DrawStandings;
}
} // namespace

const char* Build()
{
    return REG2CLIENT_BUILD;
}

bool Join(const JoinRequest& request, std::string* error)
{
    CancelJoin();
    net::ClientConfig cc;
    cc.build = Build();
    cc.host = request.host;
    cc.port = request.port ? request.port : net::kDefaultPort;
    cc.name = request.name;
    gClient = std::make_unique<net::Client>();
    if (!gClient->BeginConnect(cc, error))
    {
        CancelJoin();
        return false;
    }
    printf("net: joining %s:%u as %s\n", cc.host.c_str(), cc.port, cc.name.c_str());
    return true;
}

JoinStatus PollJoin(net::engine::NetworkGame* game, std::string* error)
{
    if (!gClient)
    {
        return JoinStatus::Failed;
    }
    const int result = gClient->PollConnect(&gWelcomed, error);
    if (result < 0)
    {
        printf("net: %s\n", error->c_str());
        CancelJoin();
        return JoinStatus::Failed;
    }
    if (result == 0)
    {
        return JoinStatus::Waiting;
    }
    if (game)
    {
        *game = gWelcomed;
    }
    return JoinStatus::Welcomed;
}

void CancelJoin()
{
    gClient.reset(); // its transport's destructor disconnects
}

void Play()
{
    NetworkSetup();
    gPortIdleHook = [] {
        gClient->Idle();
        net::engine::IdleWait();
    }; // pongs timed as they come
    net::engine::StartNetworkGame(gWelcomed);
    gTickMs = gWelcomed.tickMs;
    net::engine::SetFrameHook(OnFrame, nullptr);
    gPortNetAfterTickHook = AfterTick;
    gPortNetFrameLoop = true; // frames at the display's rate, interpolated between the ticks
}

int Leave()
{
    if (!gClient || (!net::engine::LeftForMenu() && net::engine::GameClosed()))
    {
        return -1; // the window closed: the game's own end
    }
    if (!net::engine::LeftForMenu())
    {
        gClient->Leave(); // its game ended another way: off the server too, and back to the network page
    }
    gLeftWhy = gClient->LeftWhy();
    gClient.reset(); // it left the server already
    gPortIdleHook = nullptr;
    gPortDrawOverlay = nullptr;
    gPortDrawNetStandings = nullptr;
    net::engine::SetStandings(net::engine::PlayerRows(), 0);
    gPortNetFrameLoop = false;
    gPortNetAfterTickHook = nullptr;
    net::engine::SetPaceUs(-1);
    PortRand::SetSoundSeparate(false);
    PortRand::SetParticleSeparate(false);
    net::engine::StopNetworkGame();
    printf("net: back to the frontend\n");
    return 0;
}

const std::string& LeftWhy()
{
    return gLeftWhy;
}

// Into the host's strings as they are: once they have grown to the longest lines, copying allocates nothing
template <class Lines>
void CopyLines(const Lines& from, std::vector<std::string>& to)
{
    to.resize(from.size());
    for (size_t i = 0; i < from.size(); i++)
    {
        to[i].assign(from[i].c_str());
    }
}

void ReadOverlay(Overlay& out)
{
    static net::engine::OverlayText text;
    net::engine::ReadOverlay(text);
    CopyLines(text.corner, out.corner);
    CopyLines(text.panel, out.panel);
    CopyLines(text.chat, out.chat);
    out.centre.assign(text.centre.c_str());
    out.banner.assign(text.banner.c_str());
    out.announcement.assign(text.announcement.c_str());
    out.warning = text.warning;
}

void Standings(std::vector<PlayerRow>& out)
{
    const net::engine::PlayerRows& rows = net::engine::Standings();
    out.resize(rows.size());
    for (size_t i = 0; i < rows.size(); i++)
    {
        const net::engine::PlayerRow& row = rows[i];
        PlayerRow& o = out[i];
        o.slot = row.slot;
        o.name.assign(row.name.c_str());
        o.score = row.score;
        o.money = row.money;
        o.frags = row.frags;
        o.deaths = row.deaths;
        o.ping = row.ping;
        o.you = row.you;
        o.dead = row.dead;
        o.chatting = row.chatting;
    }
}
} // namespace reg2client
