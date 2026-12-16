// Who a random draw belongs to (port/docs/netcode.md, "Random draws"). In a network game an entity's update (a ped's,
// with its char, or a car's) and each service only the server runs (traffic, ambient peds, scripts, police...) draw
// their own numbers: a hash of the game's seed, the owner, the tick and how many it drew this update, not the game's
// one stream. A client simulates only its own area: with the one stream, every draw for an entity it doesn't have moved
// every later draw it makes, so its peds' random turns and choices were another's from the first tick. Owned, an entity
// decides the same way wherever it runs, whatever else exists. Draws without an owner (none here, or not a network
// game) stay the game's stream, as in 10.5.exe.
// The draws are the netcode packages' (reg2client::PortRand, port/reg2net), the one state the game and the network
// game's rollback set share; this gives their owner scope the game's own objects.
// The Source/ files that use this include it under #if defined(GTA2_PORT).
#pragma once
#include "../reg2net.hpp"

class Car;
class Object;
class Ped;

namespace PortRand
{
using namespace reg2client::PortRand;

// The owner for the scope's lifetime (the one before it after)
class Scope
{
  public:
    explicit Scope(unsigned int serviceKey) : mScope(serviceKey)
    {
    }
    explicit Scope(const Ped* p) : mScope(reg2client::PedPtr(const_cast<Ped*>(p)))
    {
    }
    explicit Scope(const Car* c) : mScope(reg2client::CarPtr(const_cast<Car*>(c)))
    {
    }
    // a predicted object's (with a key) draws are its own; one without, the game's stream
    explicit Scope(const Object* o) : mScope(reg2client::ObjectPtr(const_cast<Object*>(o)))
    {
    }
    template <class T>
    explicit Scope(const T*) : mScope(reg2client::SpritePtr())
    {
    } // other pools: whoever owns the draws already

  private:
    reg2client::PortRand::Scope mScope;
};
} // namespace PortRand
