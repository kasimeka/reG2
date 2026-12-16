// port/net (port/docs/netcode.md, "Playing"): a client's connection to its server as one state, changed only by Next.
// Joining (connecting, then waiting for the welcome), Online, Lost (reconnecting now and then) and Left (no way back).
// Plain data in, the next state out, so it is tested on its own (port/reg2net/client/net/tests/test_link_state.cpp).
#pragma once
#include <stdint.h>
#include <variant>

namespace net
{
namespace link
{
const long long kJoinWaitMs = 6000; // for the connection, then as long again for the welcome
const long long kReconnectMs = 3000; // between attempts to connect again
const long long kGiveUpMs = 30000; // reconnecting this long: the server is gone

struct Connecting // a join's: the transport is connecting
{
    long long sinceMs;
};
struct Welcoming // a join's: our hello sent, the welcome awaited
{
    long long sinceMs;
};
struct Online // welcomed (a replay is too)
{
};
struct Lost // the connection dropped: a new one every kReconnectMs, until the server has us back or kGiveUpMs pass
{
    long long sinceMs;
    int attempts; // made since the drop
    long long nextAttemptMs;
};
struct Left // off the server for good: the player left, the server put us out, or it was gone
{
};
typedef std::variant<Connecting, Welcoming, Online, Lost, Left> State;

struct Connected // the transport's kConnect
{
};
struct Welcomed // the server's welcome, taken
{
};
struct Dropped // the transport's kDisconnect
{
};
struct Attempt // Lost: a new connection started
{
};
struct Leave // off the server: the player, the server's word, a map we lack
{
};
typedef std::variant<Connected, Welcomed, Dropped, Attempt, Leave> Event;

// What happens to <now> on <event> at <nowMs>; a transition the client never makes is a NET_CHECK failure
State Next(const State& now, const Event& event, long long nowMs);

// The time limits: a join that waited too long fails, a reconnect that went on too long gives up
bool JoinTimedOut(const State& now, long long nowMs);
bool GaveUp(const State& now, long long nowMs);
bool AttemptDue(const State& now, long long nowMs); // Lost, and its next attempt's time has come

inline bool IsOnline(const State& s)
{
    return std::holds_alternative<Online>(s);
}
inline bool HasLeft(const State& s)
{
    return std::holds_alternative<Left>(s);
}
} // namespace link
} // namespace net
