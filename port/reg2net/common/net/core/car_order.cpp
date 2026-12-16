// port/net core (port/docs/netcode.md, "Cars in turn"): see car_order.hpp.
#include "car_order.hpp"
#include "fixed.hpp"
#include <algorithm>
#include <functional>

namespace
{
const float kReach = 3.0f; // blocks between two cars' centres: a bus's length and more than a tick's move
const float kStill = 1.0f / 256; // a move under this (blocks per tick) is standing
const int kMax = net::kMaxOrderedCars;

// <a> waits for <b>: they are close, and <b> lies ahead of both on their way
bool Waits(const net::CarMotion* cars, int a, int b)
{
    const float dx = cars[b].x - cars[a].x, dy = cars[b].y - cars[a].y;
    return a != b && dx * dx + dy * dy <= kReach * kReach && dx * cars[a].vx + dy * cars[a].vy > 0 &&
           dx * cars[b].vx + dy * cars[b].vy > 0;
}

// The order's storage, made once: every car can wait for every other (kMax * (kMax - 1) waits), so no tick runs out
struct Scratch
{
    int moving[kMax];
    int waits[kMax]; // the cars each one waits for, not yet ordered
    int first[kMax + 1]; // where each car's waiters start in <after>
    int filled[kMax];
    int after[kMax * (kMax - 1)]; // after[first[b] ..]: the cars that wait for b, in index order
    int ready[kMax]; // a min-heap of the cars that wait for none (each goes in once: its waits reach 0 once)
    bool done[kMax];
};
Scratch gScratch;
} // namespace

bool net::CarOrder(const CarMotion* cars, int n, int* order)
{
    NET_CHECK(n <= kMax, "more cars to order than the game's car pool has");
    Scratch& s = gScratch;
    int moving = 0;
    for (int i = 0; i < n; i++)
    {
        if (cars[i].vx * cars[i].vx + cars[i].vy * cars[i].vy > kStill * kStill)
        {
            s.moving[moving++] = i;
        }
    }
    std::fill(s.waits, s.waits + n, 0);
    std::fill(s.filled, s.filled + n, 0);
    // Two passes over the moving pairs: how many wait for each car, then who, each list in ascending order (a outer)
    for (int k = 0; k < moving; k++)
    {
        for (int j = 0; j < moving; j++)
        {
            if (Waits(cars, s.moving[k], s.moving[j]))
            {
                s.filled[s.moving[j]]++;
                s.waits[s.moving[k]]++;
            }
        }
    }
    s.first[0] = 0;
    for (int i = 0; i < n; i++)
    {
        s.first[i + 1] = s.first[i] + s.filled[i];
        s.filled[i] = 0;
    }
    for (int k = 0; k < moving; k++)
    {
        for (int j = 0; j < moving; j++)
        {
            const int a = s.moving[k], b = s.moving[j];
            if (Waits(cars, a, b))
            {
                s.after[s.first[b] + s.filled[b]++] = a;
            }
        }
    }
    const auto lowestFirst = std::greater<int>();
    int ready = 0;
    for (int i = 0; i < n; i++)
    {
        if (!s.waits[i])
        {
            s.ready[ready++] = i;
        }
    }
    std::make_heap(s.ready, s.ready + ready, lowestFirst);
    std::fill(s.done, s.done + n, false);
    int count = 0;
    int next = 0; // the first index not yet ordered, for a ring
    while (count < n)
    {
        int i;
        if (ready)
        {
            std::pop_heap(s.ready, s.ready + ready, lowestFirst);
            i = s.ready[--ready];
        }
        else
        {
            while (s.done[next])
            {
                next++;
            }
            i = next;
        }
        if (s.done[i])
        {
            continue;
        }
        s.done[i] = true;
        order[count++] = i;
        for (int e = s.first[i]; e < s.first[i + 1]; e++)
        {
            const int a = s.after[e];
            if (--s.waits[a] == 0 && !s.done[a])
            {
                NET_CHECK(ready < kMax, "a car ready twice");
                s.ready[ready++] = a;
                std::push_heap(s.ready, s.ready + ready, lowestFirst);
            }
        }
    }
    for (int i = 0; i < n; i++)
    {
        if (order[i] != i)
        {
            return true;
        }
    }
    return false;
}

bool net::CarOrder(const std::vector<CarMotion>& cars, std::vector<int>& order)
{
    order.resize(cars.size());
    return CarOrder(cars.data(), (int)cars.size(), order.data());
}
