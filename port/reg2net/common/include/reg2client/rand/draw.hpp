// The game's random draws in a network game (reG2's port/src/rand/rand.hpp, sound.hpp, particle.hpp): what the host's
// rand(), srand(), sound_obj's rand() and the particles' gRng.get_int call while a network game runs, so that its draws
// are the server's (owner.hpp) and its streams part of the rollback set.
#pragma once
#include "../decomp.hpp"

namespace reg2client
{
namespace PortRand
{
// VC6's rand() and srand() (10.5.exe's _rand and _srand), owned draws first
int Draw();
void Srand(unsigned int seed);
// sound_obj's rand(): its own stream once the netcode separates it (a resimulation without sound draws the same)
int SoundDraw();
// The particles' gRng.get_int(max): their own stream once separated
s16 ParticleInt(s16 max);
} // namespace PortRand
} // namespace reg2client
