// port/net: a client's connection state (link_state.hpp).
#include "link_state.hpp"
#include "../core/fixed.hpp"

namespace net
{
namespace link
{
namespace
{
template <class... F>
struct Overload : F...
{
    using F::operator()...;
};
template <class... F>
Overload(F...) -> Overload<F...>;
} // namespace

State Next(const State& now, const Event& event, long long nowMs)
{
    return std::visit(
        Overload{
            [&](const Connected&) -> State {
                // A join's hello goes out; a reconnect's too, its state unchanged until the welcome
                return std::holds_alternative<Connecting>(now) ? State(Welcoming{nowMs}) : now;
            },
            [&](const Welcomed&) -> State {
                NET_CHECK(std::holds_alternative<Welcoming>(now) || std::holds_alternative<Lost>(now), "a welcome taken while not waiting for one");
                return Online{};
            },
            [&](const Dropped&) -> State {
                return std::visit(Overload{
                                      [](const Connecting&) -> State { return Left{}; }, // the join failed
                                      [](const Welcoming&) -> State { return Left{}; },
                                      [&](const Online&) -> State { return Lost{nowMs, 0, nowMs}; },
                                      [](const Lost& l) -> State { return l; }, // an attempt failed: the next one in its time
                                      [](const Left&) -> State { return Left{}; },
                                  },
                                  now);
            },
            [&](const Attempt&) -> State {
                const Lost* l = std::get_if<Lost>(&now);
                NET_CHECK(l, "a reconnect attempt while not lost");
                return Lost{l->sinceMs, l->attempts + 1, nowMs + kReconnectMs};
            },
            [](const Leave&) -> State { return Left{}; },
        },
        event);
}

bool JoinTimedOut(const State& now, long long nowMs)
{
    const Connecting* c = std::get_if<Connecting>(&now);
    const Welcoming* w = std::get_if<Welcoming>(&now);
    return (c && nowMs - c->sinceMs > kJoinWaitMs) || (w && nowMs - w->sinceMs > kJoinWaitMs);
}

bool GaveUp(const State& now, long long nowMs)
{
    const Lost* l = std::get_if<Lost>(&now);
    return l && nowMs - l->sinceMs > kGiveUpMs;
}

bool AttemptDue(const State& now, long long nowMs)
{
    const Lost* l = std::get_if<Lost>(&now);
    return l && nowMs >= l->nextAttemptMs;
}
} // namespace link
} // namespace net
