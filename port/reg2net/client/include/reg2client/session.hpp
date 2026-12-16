// A network game's life on the client (reG2's port/net/net_main.cpp, its client half): joining a server, playing the
// game it welcomes us to, and leaving. The host's loop stays its own: once Play() has run, it consults the hooks as
// reG2's frame loop does (hooks.hpp: gPortNetFrameLoop, gPortNetAfterTickHook after each tick, gPortIdleHook while it
// waits for the next step, gPortNetPaceUs for the time between steps), and the game's NetPlay::SendToAll before each
// tick is the netcode's frame (netplay.hpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace net
{
namespace engine
{
struct NetworkGame;
}
} // namespace net

namespace reg2client
{
// The reG2 build this client is ("0.10.0 93de89380a", upstream.json): a server plays only with its own
const char* Build();

struct JoinRequest
{
    std::string host;
    uint16_t port; // reG2's default: net::kDefaultPort
    std::string name; // empty: the server gives one
};

enum class JoinStatus
{
    Waiting,
    Welcomed, // the game to boot is known (PollJoin's game): the host boots it, then calls Play
    Failed, // PollJoin's error says why
};

// A join in the background: Join, then PollJoin every frame until it is welcomed or fails; <game> (may be null) gets
// the welcomed game's description, which Play boots in any case
bool Join(const JoinRequest& request, std::string* error);
JoinStatus PollJoin(net::engine::NetworkGame* game, std::string* error);
void CancelJoin();

// The welcomed game booted: the network game on, the netcode's hooks installed
void Play();

// The network game over (winmain.cpp's end of a game): back to the network page, the netcode as before the join; -1: the
// game ended its own way (the window closed), else the frontend page to show. LeftWhy: why ("": the player left)
int Leave();
const std::string& LeftWhy();

// The scoreboard as the client last had it from the server, by score (reG2's net::engine::PlayerRow), for a host's own
// scoreboard
struct PlayerRow
{
    int slot;
    std::string name;
    int score, money, frags, deaths; // score: the game type's (frags, points, seconds "it")
    int ping; // ms; -1 unknown, -2 a bot
    bool you, dead, chatting;
};
void Standings(std::vector<PlayerRow>& out);

// What reG2 draws over the frame (the netcode's overlay), for a host that lays it out itself rather than calling
// gPortDrawOverlay. ASCII text.
struct Overlay
{
    std::vector<std::string> corner; // the round's line (time, rank), the ping: reG2 right-aligns them at the bottom
    std::vector<std::string> panel; // the warmup, votes, results, near the top; a line with tabs is a table row
    std::vector<std::string> chat; // the chat lines still showing (10 s each, the last 5), the oldest first
    std::string centre; // a status line in the middle ("" none)
    std::string banner; // one large line in the middle, capitals ("" none)
    std::string announcement; // a passing notice under the panel ("" none)
    int warning; // the connection: 0 good, 1 lagging, 2 no signal
};
void ReadOverlay(Overlay& out);
} // namespace reg2client
