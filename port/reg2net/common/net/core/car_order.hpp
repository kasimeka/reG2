// port/net core (port/docs/netcode.md, "Cars in turn"): the order the cars move in a tick, a car ahead of a car
// following it first, so that the follower's move meets it where it is drawn after the tick.
#pragma once
#include <vector>

namespace net
{
struct CarMotion
{
    float x, y; // in blocks
    float vx, vy; // its move last tick (blocks per tick)
};

const int kMaxOrderedCars = 306; // the game's car pool (Pool_Car_306): the cars a tick updates

// The pool's order (indices into <cars>), with each car moved after the cars close in front of it that move away
// from it; a ring of them keeps the pool's order. True if that is not the pool's order. Into <order>'s <n> entries,
// without allocating; at most kMaxOrderedCars
bool CarOrder(const CarMotion* cars, int n, int* order);
bool CarOrder(const std::vector<CarMotion>& cars, std::vector<int>& order);
} // namespace net
