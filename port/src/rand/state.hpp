// The game's rand() stream (rand.cpp) for code that must not see rand.hpp's renames of rand and srand: its state, which
// the netcode sends to clients, the count of draws (port/net/eval/sim_bench.cpp), and VC6's generator step, which the
// separate sound and particle streams share. The netcode packages' (reg2client::PortRand, port/reg2net).
#pragma once
#include "reg2client/rand/state.hpp"

namespace PortRand
{
using namespace reg2client::PortRand;
} // namespace PortRand
