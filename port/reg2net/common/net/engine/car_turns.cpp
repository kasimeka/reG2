// port/net (port/docs/netcode.md, "Cars in turn"): the car pool's update with a car ahead of one following it moved first
// (core/car_order.hpp). The game moves its cars one by one, each against the others' places as they are: a follower
// moved before the car it chases hits it where it was a tick ago, and is stopped a tick's move short of where it is drawn.
#include "internal.hpp"
#include "../core/car_order.hpp"
#include "dev/comfort.hpp"
#include <stdlib.h>
#include <unordered_set>
#include <vector>
#include "reg2client/game.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/rand/owner.hpp"
using namespace reg2client;

namespace
{
net::CarMotion Motion(CarPtr car)
{
    net::CarMotion m = {car->mCarSprite ? car->mCarSprite->mXy.x.ToFloat() : 0.0f, car->mCarSprite ? car->mCarSprite->mXy.y.ToFloat() : 0.0f, 0, 0};
    if (car->mPhysics && car->mCarSprite && !car->IsTrainModel())
    {
        const Fix16_Point v = car->mPhysics->get_linvel();
        m.vx = v.x.ToFloat();
        m.vy = v.y.ToFloat();
    }
    return m;
}

bool InPool(CarPtr car)
{
    for (CarPtr c = gCar_BC_Pool->mPool.GetFirstUsed(); c; c = c->mpNext)
    {
        if (c == car)
        {
            return true;
        }
    }
    return false;
}

// A car reacts to a hit in its next update (CarAI::ManageCollisions): not to a car freed since, which a car hit after its
// own update this tick may be by then
void ForgetFreedHitter(CarPtr car)
{
    if (car->mAI && car->mAI->mBf24.bCollidedWithCar && car->mAI->mCarInCollision && !car->mAI->mCarInCollision->mCarSprite)
    {
        car->mAI->mBf24.bCollidedWithCar = false;
        car->mAI->mCarInCollision = NULL;
    }
}

void Update(CarPtr car)
{
    gCar_BC_Pool->mPool.field_X_count++;
    ForgetFreedHitter(car);
    PortRand::Scope scope(car);
    if (car->PoolUpdate())
    {
        gCar_BC_Pool->mPool.FindAndDeAllocate(car);
    }
}

void UpdateCars()
{
    // Static: a few KB, every tick
    static net::engine::PoolCars cars;
    static net::FixedVector<net::CarMotion, net::kMaxOrderedCars> motion;
    static net::FixedVector<int, net::kMaxOrderedCars> order;
    cars.clear();
    motion.clear();
    for (CarPtr c = gCar_BC_Pool->mPool.GetFirstUsed(); c; c = c->mpNext)
    {
        cars.push_back(c);
        motion.push_back(Motion(c));
    }
    for (CarPtr c : cars)
    {
        ForgetFreedHitter(c);
    }
    order.resize(cars.size());
    if (!net::CarOrder(motion.data(), (int)motion.size(), order.data()))
    {
        // The pool's own walk (Pool::UpdatePool) through Update: after a tick in another order, a car can hold a hitter
        // that came after it then and frees itself before it now (despawned_6, which CarAI::ManageCollisions reads on)
        gCar_BC_Pool->mPool.field_X_count = 0;
        for (CarPtr c = gCar_BC_Pool->mPool.GetFirstUsed(); c;)
        {
            CarPtr next = c->mpNext;
            Update(c);
            c = next;
        }
        return;
    }
    net::engine::ComfortCarTurns(std::span<const CarPtr>(cars.data(), cars.size()), std::span<const int>(order.data(), order.size()));
    gCar_BC_Pool->mPool.field_X_count = 0;
    static net::FixedSet<CarPtr, net::kMaxOrderedCars> before;
    before.clear();
    for (CarPtr c : cars)
    {
        before.insert(c);
    }
    for (int i : order)
    {
        if (InPool(cars[i])) // not freed by another car's update
        {
            Update(cars[i]);
        }
    }
    // The cars appended during the update, after the last of those before it, as the pool's own walk reaches them
    static net::engine::PoolCars appended;
    appended.clear();
    for (CarPtr c = gCar_BC_Pool->mPool.GetFirstUsed(); c; c = c->mpNext)
    {
        if (before.count(c))
        {
            appended.clear();
        }
        else
        {
            appended.push_back(c);
        }
    }
    for (CarPtr c : appended)
    {
        if (InPool(c))
        {
            Update(c);
        }
    }
}
} // namespace

// GTA2_NET_CARTURNS=0: the game's own order (a test's, to compare; the server and its clients must agree)
void net::engine::InstallCarTurns(bool on)
{
    const char* env = getenv("GTA2_NET_CARTURNS");
    gPortUpdateCars = on && !(env && env[0] == '0') ? UpdateCars : NULL;
}
