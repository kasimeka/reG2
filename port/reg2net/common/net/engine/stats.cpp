// port/net engine: the statistics in the session's periodic log lines: pool use, the replicas, the drivers.
#include "internal.hpp"
#include <math.h>
#include <set>
#include <vector>
#include "reg2client/game.hpp"
using namespace reg2client;

namespace
{
using namespace net::engine;
using net::EntityState;
using net::Snapshot;
} // namespace

void net::engine::PoolUse(int* pCars, int* pPeds, int* pChars)
{
    *pCars = *pPeds = *pChars = 0;
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        ++*pCars;
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        ++*pPeds;
    }
    *pChars = (int)GTA2_COUNTOF(gChar_B4_Pool->mPool.mPool);
    for (CharPtr c = gChar_B4_Pool->mPool.mpHead; c; c = c->mpNext)
    {
        --*pChars;
    }
}

void net::engine::ShapeUse(int* pSprites, int* pShapes, int* pUnheld)
{
    const int n = (int)GTA2_COUNTOF(gSpritePool->mPool.mPool);
    static net::FixedVector<char, 5031> free; // SpritePool's
    free.assign((size_t)n, 0);
    for (SpritePtr s = gSpritePool->mPool.mpHead; s; s = s->mpNext)
    {
        free[s - gSpritePool->mPool.mPool] = 1;
    }
    int held = 0;
    *pSprites = 0;
    for (int i = 0; i < n; i++)
    {
        SpritePtr s = &gSpritePool->mPool.mPool[i];
        if (!free[i])
        {
            ++*pSprites;
            held += (s->mpCollisionShape != NULL) + (s->mpVisualShape != NULL);
        }
    }
    *pShapes = 5031 - gSpriteShapePool->mPool.PortFree();
    *pUnheld = *pShapes - held;
}

void net::engine::ReplicaStats(const Snapshot& snap, int* pCars, int* pPeds, float* pMaxDrift)
{
    static LiveCars liveCars; // static: a few KB
    static LivePeds livePeds;
    LiveEntities(liveCars, livePeds);
    *pCars = (int)ReplicaCars().size();
    *pPeds = (int)ReplicaPeds().size();
    float drift = 0;
    for (const EntityState& e : snap.entities)
    {
        SpritePtr s = NULL;
        if (e.type == kEntityCar)
        {
            CarPtr c = ReplicaCar(e.id);
            s = c && liveCars.count(c) ? c->mCarSprite : NULL;
        }
        else if (e.type == kEntityPed)
        {
            PedPtr p = ReplicaPed(e.id);
            s = p && livePeds.count(p) ? CharSprite(p) : NULL;
        }
        if (s)
        {
            const float dx = (s->mXy.x.mValue - e.f[0]) / 16384.0f, dy = (s->mXy.y.mValue - e.f[1]) / 16384.0f;
            const float d = dx * dx + dy * dy;
            drift = d > drift ? d : drift;
        }
    }
    *pMaxDrift = sqrtf(drift);
}

void net::engine::DriverStats(const Snapshot& snap, int* pSent, int* pDriven, int* pSame)
{
    *pSent = *pDriven = *pSame = 0;
    static LiveCars liveCars; // static: a few KB
    static LivePeds livePeds;
    LiveEntities(liveCars, livePeds);
    for (const EntityState& e : snap.entities)
    {
        if (e.type != kEntityPed || !e.f[kPedCar])
        {
            continue;
        }
        ++*pSent;
        CarPtr car = RefCar(e.f[kPedCar]);
        if (car && liveCars.count(car) && car->mDriver)
        {
            ++*pDriven;
            *pSame += ReplicaPed(e.id) == car->mDriver;
        }
    }
}

void net::engine::TrafficDriverStats(const Snapshot& snap, int* pSent, int* pSame)
{
    *pSent = *pSame = 0;
    for (const EntityState& e : snap.entities)
    {
        if (e.type == kEntityCar && e.f[kCarDriver] == kDriverTraffic)
        {
            ++*pSent;
            CarPtr car = ReplicaCar(e.id);
            *pSame += car && IsSpareDriver(car->mDriver);
        }
    }
}

void net::engine::LiveEntities(LiveCars& cars, LivePeds& peds)
{
    cars.clear();
    peds.clear();
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        cars.insert(c);
    }
    TrainCarList carriages; // a train's wagons aren't in the pool's list
    TrainCars(carriages);
    for (CarPtr c : carriages)
    {
        cars.insert(c);
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        peds.insert(p);
    }
}
