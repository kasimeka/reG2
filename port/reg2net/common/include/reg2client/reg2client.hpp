// reg2client: reG2's network client for any GTA2 decomp (docs/boundary.md). The host fills a Game (its classes'
// layouts and operations, its globals) and a Host (its platform's services), calls Init once, and its game's code
// consults the Hooks Init returns.
#pragma once
#include "game.hpp"
#include "hooks.hpp"
#include "host.hpp"
#include "rand/draw.hpp"
#include "rand/owner.hpp"

namespace reg2client
{
// The tables stay the host's and must outlive the library's use
Hooks& Init(const Game& game, const Host& host);
} // namespace reg2client
