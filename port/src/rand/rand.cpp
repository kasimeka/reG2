// VC6's rand()/srand(), see rand.hpp: the netcode packages' draws (reg2client::PortRand, port/reg2net), whose owners,
// sound and particle streams owner.hpp, sound.hpp and particle.hpp name.
#include "rand.hpp"
#include "state.hpp"
#include "../port_globals.hpp"
#include "reg2client/rand/draw.hpp"

namespace
{
const void* StateAddress()
{
    unsigned char* pAddr = nullptr;
    unsigned int size = 0;
    reg2client::PortRand::StateMemory(&pAddr, &size);
    return pAddr;
}

unsigned int StateSize()
{
    unsigned char* pAddr = nullptr;
    unsigned int size = 0;
    reg2client::PortRand::StateMemory(&pAddr, &size);
    return size;
}

// 10.5.exe keeps it at 0x626FE0 (a single-threaded CRT): registered, so the network game's rollback keeps it
const PortGlobal sState(StateAddress(), 0x626FE0, StateSize(), "sState", 0);
} // namespace

void port_srand_5EDED7(unsigned int seed)
{
    reg2client::PortRand::Srand(seed);
}

int port_rand_5EDEE1()
{
    return reg2client::PortRand::Draw();
}
