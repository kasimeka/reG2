// Who a random draw belongs to (port/docs/netcode.md, "Random draws"). In a network game an entity's update (a ped's,
// with its char, or a car's) and each service only the server runs (traffic, ambient peds, scripts, police...) draw
// their own numbers: a hash of the game's seed, the owner, the tick and how many it drew this update
// (port/src/rand/rand.cpp), not the game's one stream. A client simulates only its own area: with the one stream, every
// draw for an entity it doesn't have moved every later draw it makes, so its peds' random turns and choices were
// another's from the first tick. Owned, an entity decides the same way wherever it runs, whatever else exists.
// Draws without an owner (none here, or not a network game) stay the game's stream, as in 10.5.exe.
// reg2client: reG2's port/src/rand/owner.hpp, its owners the host's objects (handles); the host's game code enters the
// scopes where reG2's does (Pool::UpdatePool, the services).
#pragma once
#include "../game.hpp"

namespace reg2client
{
namespace PortRand
{
// The services' owners (each its own stream)
enum Service
{
    kTraffic = 0x7F000001, // TrafficSpawner::GenerateTraffic
    kDummies, // PedManager::Dummies
    kGenerators,
    kGarages,
    kScripts,
    kEmergency,
    kAmbulance,
    kPolice,
    kFireEngines,
    kSnapshotApply, // a client's apply of a snapshot, once the stream is the server's
};

// Set by the netcode: the owner key of a ped or a car, the server's net id (0: none, the game's stream)
extern unsigned int (*gPedKey)(PedPtr p);
extern unsigned int (*gCarKey)(CarPtr c);
extern unsigned int (*gObjectKey)(ObjectPtr o); // an object's prediction key (NextObjectKey), 0: none
extern unsigned char* (*gObjectMade)(ObjectPtr o); // how many keyed objects it made in its life, kept in it
extern bool gOwned; // a network game: services own their draws too
// The last ped and car whose update started (PedPool and CarPool: Pool::UpdatePool), for the crash report
extern PedPtr gLastPed;
extern CarPtr gLastCar;

// The owner for the scope's lifetime (the one before it after)
class Scope
{
  public:
    explicit Scope(unsigned int serviceKey);
    explicit Scope(PedPtr p);
    explicit Scope(CarPtr c);
    explicit Scope(ObjectPtr o); // a predicted object's (with a key) draws are its own; one without, the game's stream
    template <class View>
    explicit Scope(Handle<View>) : mActive(false), mCreating(false), mSavedObject(false), mSavedKey(0), mSavedDraws(0), mSavedCreator(0), mSavedMade(0), mpMade(0)
    {
    } // other pools: whoever owns the draws already
    ~Scope();

  private:
    void Enter(unsigned int key);
    void Create(unsigned int key);
    bool mActive, mCreating, mSavedObject;
    unsigned int mSavedKey, mSavedDraws, mSavedCreator, mSavedMade;
    unsigned char* mpMade; // an object creator's count (gObjectMade)
};

// A predicted object's key (port/net/engine/shots.cpp), 24 bits, never 0: from the seed, the creator (the scope's
// entity, or the object whose update runs) and how many keyed objects it made, this update and tick (an entity's) or
// in its life (an object's: a rocket that hits a tick later than on the other end makes the same blast)
unsigned int NextObjectKey();

// The tick that starts (Game::UpdateGame_4B9410, the game's cycle): the owners' draws are numbered per tick
void TickStart(unsigned int cycle);
unsigned int SetTick(unsigned int cycle); // the tick the owners' draws are numbered by, returning the one before
extern void (*gTickHook)(); // the netcode's, at each tick's start (a client's id maps for the keys)
void SetSeed(unsigned int seed); // the game's seed for the owners' draws (sent to clients with the world)
unsigned int Seed();
} // namespace PortRand
} // namespace reg2client
