// reG2's port/src/rand/rand.cpp and particle.cpp, as the library's: VC6's rand(), the owners' draws (owner.hpp) and the
// sound's and particles' own streams. The game's stream state is the library's (StateMemory: in the rollback set, as
// reG2 registers it as a game global).
#include "reg2client/host.hpp"
#include "reg2client/rand/draw.hpp"
#include "reg2client/rand/owner.hpp"
#include "reg2client/rand/state.hpp"

namespace reg2client
{
namespace
{
// 10.5.exe keeps it at 0x626FE0 (a single-threaded CRT)
unsigned int sState = 1;
} // namespace

void PortRand::Srand(unsigned int seed)
{
    sState = seed;
}

unsigned int PortRand::State()
{
    return sState;
}

void PortRand::SetState(unsigned int state)
{
    sState = state;
}

void PortRand::StateMemory(unsigned char** ppAddr, unsigned int* pSize)
{
    *ppAddr = reinterpret_cast<unsigned char*>(&sState);
    *pSize = sizeof(sState);
}

unsigned int PortRand::gCalls;
void (*PortRand::gLog)(void* caller, bool owned);

// The owners' draws (owner.hpp)
unsigned int (*PortRand::gPedKey)(PedPtr p);
unsigned int (*PortRand::gCarKey)(CarPtr c);
unsigned int (*PortRand::gObjectKey)(ObjectPtr o);
unsigned char* (*PortRand::gObjectMade)(ObjectPtr o);
bool PortRand::gOwned;
void (*PortRand::gTickHook)();
namespace
{
unsigned int sOwner, sOwnerDraws, sSeed, sTick;
unsigned int sCreator, sCreatorMade; // who makes objects now, and how many keyed ones so far
bool sCreatorObject; // an object: its count is its life's, and its keys don't depend on the tick
} // namespace

void PortRand::Scope::Create(unsigned int key)
{
    mCreating = key != 0;
    mSavedCreator = sCreator, mSavedMade = sCreatorMade, mSavedObject = sCreatorObject;
    mpMade = 0;
    if (mCreating)
    {
        sCreator = key, sCreatorMade = 0, sCreatorObject = false;
    }
}

void PortRand::Scope::Enter(unsigned int key)
{
    mActive = key != 0;
    mSavedKey = sOwner, mSavedDraws = sOwnerDraws;
    if (mActive)
    {
        sOwner = key, sOwnerDraws = 0;
    }
    Create(key);
}

PortRand::Scope::Scope(unsigned int serviceKey)
{
    Enter(gOwned ? serviceKey : 0);
}

PedPtr PortRand::gLastPed;
CarPtr PortRand::gLastCar;

PortRand::Scope::Scope(PedPtr p)
{
    gLastPed = p;
    Enter(gPedKey ? gPedKey(p) : 0);
}

PortRand::Scope::Scope(CarPtr c)
{
    gLastCar = c;
    Enter(gCarKey ? gCarKey(c) : 0);
}

PortRand::Scope::Scope(ObjectPtr o)
{
    const unsigned int key = gObjectKey ? gObjectKey(o) : 0;
    mActive = key != 0;
    mSavedKey = sOwner, mSavedDraws = sOwnerDraws;
    if (mActive)
    {
        sOwner = 0x05000000u | key, sOwnerDraws = 0; // 24-bit keys, apart from the ped and car owners (net ids)
    }
    Create(key);
    if (mCreating)
    {
        sCreator = 0x05000000u | key, sCreatorObject = true;
        mpMade = gObjectMade ? gObjectMade(o) : 0;
        sCreatorMade = mpMade ? *mpMade : 0;
    }
}

PortRand::Scope::~Scope()
{
    if (mActive)
    {
        sOwner = mSavedKey, sOwnerDraws = mSavedDraws;
    }
    if (mCreating)
    {
        if (mpMade)
        {
            *mpMade = (unsigned char)sCreatorMade;
        }
        sCreator = mSavedCreator, sCreatorMade = mSavedMade, sCreatorObject = mSavedObject;
    }
}

void PortRand::TickStart(unsigned int cycle)
{
    sTick = cycle;
    sCreator = 0, sCreatorMade = 0, sCreatorObject = false;
    if (gTickHook)
    {
        gTickHook();
    }
}

unsigned int PortRand::SetTick(unsigned int cycle)
{
    const unsigned int was = sTick;
    sTick = cycle;
    return was;
}

void PortRand::SetSeed(unsigned int seed)
{
    sSeed = seed;
}

unsigned int PortRand::Seed()
{
    return sSeed;
}

namespace
{
// 15 bits, as rand()'s, from (seed, owner, tick, draw): splitmix64's finalizer
int OwnedDraw()
{
    unsigned long long x = sSeed * 0x9E3779B97F4A7C15ull ^ sOwner * 0xC2B2AE3D27D4EB4Full ^ sTick * 0x165667B19E3779F9ull ^
                           (sOwnerDraws++ + 1) * 0xD6E8FEB86659FD93ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    return (int)(x & 0x7FFF);
}
} // namespace

unsigned int PortRand::NextObjectKey()
{
    const unsigned long long tick = sCreatorObject ? 0 : sTick;
    unsigned long long x = sSeed * 0x9E3779B97F4A7C15ull ^ sCreator * 0xC2B2AE3D27D4EB4Full ^ tick * 0x165667B19E3779F9ull ^
                           (++sCreatorMade) * 0xD6E8FEB86659FD93ull ^ 0x5851F42D4C957F2Dull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    const unsigned int key = (unsigned int)(x & 0xFFFFFF);
    return key ? key : 1;
}

int PortRand::Draw()
{
    PortRand::gCalls++;
    if (PortRand::gLog)
    {
        PortRand::gLog(__builtin_return_address(0), sOwner != 0); // the divergence check's log of who draws (net/engine/dev/compare.cpp)
    }
    if (sOwner)
    {
        return OwnedDraw();
    }
    return PortRand::Step(sState);
}

// sound_obj's own stream (sound.hpp), the same generator
namespace
{
bool sSoundSeparate;
unsigned int sSoundState = 1;
} // namespace

void PortRand::SetSoundSeparate(bool separate)
{
    sSoundSeparate = separate;
}

int PortRand::SoundDraw()
{
    if (!sSoundSeparate)
    {
        return Draw();
    }
    return Step(sSoundState);
}

// The particles' own stream (particle.cpp)
namespace
{
bool sParticleSeparate;
unsigned int sParticleState = 1;
} // namespace

void PortRand::SetParticleSeparate(bool separate)
{
    sParticleSeparate = separate;
}

void PortRand::ParticleMemory(unsigned char** ppAddr, unsigned int* pSize)
{
    *ppAddr = (unsigned char*)&sParticleState;
    *pSize = sizeof(sParticleState);
}

s16 PortRand::ParticleInt(s16 max_rnd)
{
    if (!sParticleSeparate)
    {
        return TheHost().GameRandInt(max_rnd);
    }
    if (!max_rnd)
    {
        return 0;
    }
    return (s16)(Step(sParticleState) % max_rnd);
}
} // namespace reg2client
