// port/net tests: a client's connection state (session/link_state.cpp) through a join, a drop and its reconnects.
#include "../session/link_state.hpp"
#include "check.hpp"

int main()
{
    using namespace net::link;
    {
        // A join: connected, welcomed
        State s = Connecting{1000};
        CHECK(!JoinTimedOut(s, 7000));
        CHECK(JoinTimedOut(s, 7001));
        s = Next(s, Connected{}, 2000);
        CHECK(std::holds_alternative<Welcoming>(s));
        CHECK(!JoinTimedOut(s, 8000)); // as long again for the welcome
        CHECK(JoinTimedOut(s, 8001));
        s = Next(s, Connected{}, 2500); // a second kConnect changes nothing
        CHECK(std::get<Welcoming>(s).sinceMs == 2000);
        s = Next(s, Welcomed{}, 3000);
        CHECK(IsOnline(s));
        CHECK(!JoinTimedOut(s, 100000));
    }
    {
        // A join the server closes fails
        CHECK(HasLeft(Next(Connecting{0}, Dropped{}, 10)));
        CHECK(HasLeft(Next(Welcoming{0}, Dropped{}, 10)));
    }
    {
        // A drop: an attempt at once, then one every kReconnectMs, until the welcome or kGiveUpMs
        State s = Next(Online{}, Dropped{}, 10000);
        CHECK(std::holds_alternative<Lost>(s));
        CHECK(AttemptDue(s, 10000));
        s = Next(s, Attempt{}, 10000);
        CHECK(std::get<Lost>(s).attempts == 1);
        CHECK(!AttemptDue(s, 10000 + kReconnectMs - 1));
        s = Next(s, Dropped{}, 11000); // the attempt failed: still lost, since the first drop
        CHECK(std::get<Lost>(s).sinceMs == 10000);
        CHECK(AttemptDue(s, 10000 + kReconnectMs));
        s = Next(s, Connected{}, 13500); // the hello goes; lost until the welcome
        CHECK(std::holds_alternative<Lost>(s));
        CHECK(!GaveUp(s, 10000 + kGiveUpMs));
        CHECK(GaveUp(s, 10001 + kGiveUpMs));
        s = Next(s, Welcomed{}, 14000);
        CHECK(IsOnline(s));
        CHECK(!GaveUp(s, 1000000));
    }
    {
        // Leaving is final
        CHECK(HasLeft(Next(Online{}, Leave{}, 0)));
        CHECK(HasLeft(Next(Lost{0, 2, 0}, Leave{}, 0)));
        CHECK(HasLeft(Next(Left{}, Dropped{}, 0)));
        CHECK(HasLeft(Next(Left{}, Connected{}, 0)));
        CHECK(!AttemptDue(Left{}, 1000000));
    }
    printf("test_link_state: OK\n");
    return 0;
}
