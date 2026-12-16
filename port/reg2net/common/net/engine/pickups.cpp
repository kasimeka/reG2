// port/net (port/docs/netcode.md, "Entities"): the server's pickups (weapons, power-ups, tokens: Object::IsPickup),
// roadblock barriers, mines and oil on the clients. Other objects aren't sent: a client makes its own fires, explosions and projectiles. A client adopts a
// pickup of its own at the same place (the map script made it on both sides), makes the ones it lacks
// (Object_5C::NewPhysicsObj, as the game drops one) and removes those the server no longer has (collected, or
// its own: one it collected in a prediction comes back while the server still has it).
#include "internal.hpp"
#include "dev/dev.hpp"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "reg2client/game.hpp"
using namespace reg2client;

namespace
{
net::engine::PickupMapType gObjects; // NetId -> this game's pickup
const int kMaxObjects = 3825; // the game's object pool (Pool_Object_3825)
// This game's objects, in address order (as the std::set they were: adopting takes the first fit)
typedef net::SortedSet<ObjectPtr, kMaxObjects> Objects;

// A pickup, or a police roadblock's barrier: the police are the server's (Police_38's roadblocks make them), so a
// client has none of its own. And the car weapons' mines and oil, which lie for good: a client that came later, or that
// a car's drop reached only now, had none of the server's, and one it predicted the server never had stayed
bool Usable(ObjectPtr o)
{
    return o && o->mSprite && o->mDefinition && !o->mRemovalState &&
           (ObjectPtr(o)->IsPickup() || o->mModel == objects::roadblock_21 || o->mModel == objects::mine_10 ||
            o->mModel == objects::animating_oil_8 || o->mModel == objects::oil_9);
}

// Every live object, whether on the pool's list or not: a barrier is made off it (Object_5C::CreateObject, a
// definition not in the pool list: AllocateUntracked), and only the sprite grids find it
template <typename F> void ForEachObject(F f)
{
    for (ObjectView o : gObject_2C_Pool->mPool)
    {
        if (Usable(&o))
        {
            f(&o);
        }
    }
}

void LivePickups(Objects& out)
{
    out.Fill([](auto add) { ForEachObject([&](ObjectPtr o) { add(o); }); });
}

const int32_t kSamePlace = 16384; // within a block: the same pickup as the server's
} // namespace

net::engine::PickupMapType& net::engine::PickupMap()
{
    return gObjects;
}

// A new game (the next map): the old game's objects are gone, and their pool slots are the new game's
void net::engine::ClearPickups()
{
    gObjects.clear();
}

void net::engine::CapturePickups(Snapshot& out)
{
    ForEachObject([&](ObjectPtr o) {
        EntityState e = Entity(kObjIdBase + (uint32_t)o->mId, kEntityObject);
        PutPosition(e, o->mSprite);
        e.f[kObjModel] = o->mModel;
        e.f[kObjIdx] = o->mPedRefIdx;
        out.entities.push_back(e);
    });
}

int net::engine::gPickupsMade, net::engine::gPickupsRemoved;

void net::engine::ApplyPickups(const Snapshot& snap)
{
    // Static: tens of KB
    static Objects live, mapped, remade, gone; // remade: deallocated here, not adopted or removed again
    static net::SortedSet<uint32_t, net::kMaxSnapshotEntities> seen;
    LivePickups(live);
    mapped.clear();
    remade.clear();
    gone.clear();
    seen.clear();
    gObjects.EraseIf([&](const net::engine::PickupMapType::Entry& m) {
        // Gone, or its pool slot another object's now
        if (!live.count(m.second) && Debug().pickupLog)
        {
            static int sDropped;
            ObjectPtr o = m.second;
            if (sDropped++ < 20)
            {
                printf("net: pickup %u dropped: sprite %p definition %p removal %d model %d pool state %d\n", m.first, (void*)o->mSprite,
                       (void*)o->mDefinition, (int)o->mRemovalState, (int)o->mModel, (int)o->mPoolListState);
            }
        }
        if (live.count(m.second))
        {
            mapped.insert(m.second);
            return false;
        }
        return true;
    });
    for (size_t k = 0; k < snap.entities.size(); k++)
    {
        const EntityState& e = snap.entities[k];
        if (e.type != kEntityObject)
        {
            continue;
        }
        seen.insert(e.id);
        auto it = gObjects.find(e.id);
        ObjectPtr o = it != gObjects.end() ? it->second : NULL;
        if (o && EntityAge(e))
        {
            continue; // the state the client already has
        }
        if (o && (o->mModel != e.f[kObjModel] || !Near(o->mSprite, e.f[kObjX], e.f[kObjY], kSamePlace)))
        {
            static int sLogged;
            if (Debug().pickupLog && sLogged++ < 20)
            {
                printf("net: pickup %u remade: model here %d there %d, at (%.2f, %.2f) here, (%.2f, %.2f) there\n", e.id, (int)o->mModel,
                       e.f[kObjModel], o->mSprite->mXy.x.ToFloat(), o->mSprite->mXy.y.ToFloat(), e.f[kObjX] / 16384.0f,
                       e.f[kObjY] / 16384.0f);
            }
            // Another kind here now, or moved off (a dropped one that slid): made again where the server has it
            o->Dealloc();
            remade.insert(o);
            mapped.erase(o);
            gObjects.erase(e.id);
            o = NULL;
        }
        if (!o)
        {
            for (ObjectPtr c : live)
            {
                if (!mapped.count(c) && !remade.count(c) && c->mModel == e.f[kObjModel] && Near(c->mSprite, e.f[kObjX], e.f[kObjY], kSamePlace))
                {
                    o = c; // this game's own, the same one
                    break;
                }
            }
        }
        if (!o && Debug().pickupLog)
        {
            static int sMade;
            if (sMade++ < 20 || e.f[kObjModel] == objects::roadblock_21) // barriers: rare, and each worth seeing
            {
                printf("net: pickup %u made: model %d at (%.2f, %.2f), %zu live pickups here\n", e.id, e.f[kObjModel], e.f[kObjX] / 16384.0f,
                       e.f[kObjY] / 16384.0f, live.size());
            }
        }
        if (!o && !ObjectModelUsable(e.f[kObjModel]))
        {
            continue; // a model the server never sends: CreateObject reads its definition (sanitize.cpp)
        }
        if (!o)
        {
            o = gObject_5C->NewPhysicsObj(e.f[kObjModel], Raw(e.f[kObjX]), Raw(e.f[kObjY]), Raw(e.f[kObjZ]), Angle(e.f[kObjRot]));
            if (!o)
            {
                continue;
            }
            o->mPedRefIdx = (u8)e.f[kObjIdx];
            gPickupsMade++;
        }
        gObjects[e.id] = o;
        mapped.insert(o);
    }
    // Not in the snapshot: collected on the server, or out of the area. Only well inside it (2 blocks from its edge) is it
    // gone; nearer the edge it stays (in and out of the area as we move, it was made again and again)
    const ReachArea area(snap, 2.0f);
    gObjects.EraseIf([&](const net::engine::PickupMapType::Entry& m) {
        SpritePtr sp = m.second->mSprite;
        if (seen.count(m.first) || !area.Inside(sp))
        {
            return false;
        }
        if (Debug().pickupLog)
        {
            printf("net: pickup %u removed: not in the snapshot, %.1f blocks away, model %d\n", m.first, area.DistanceTo(sp), (int)m.second->mModel);
        }
        m.second->Dealloc();
        gone.insert(m.second); // not this game's own below as well
        mapped.erase(m.second);
        gPickupsRemoved++;
        return true;
    });
    for (ObjectPtr c : live)
    {
        if (!mapped.count(c) && !gone.count(c) && !remade.count(c) && area.Inside(c->mSprite))
        {
            if (Debug().pickupLog)
            {
                printf("net: pickup of this game's own removed: model %d id %d at (%.2f, %.2f)\n", (int)c->mModel, (int)c->mId,
                       c->mSprite->mXy.x.ToFloat(), c->mSprite->mXy.y.ToFloat());
            }
            c->Dealloc(); // this game's own that the server doesn't have (here)
            gPickupsRemoved++;
        }
    }
}

void net::engine::WeaponPickups(std::vector<PickupSpot>& out)
{
    out.clear();
    ForEachObject([&](ObjectPtr o) {
        if (o->mModel >= 200 && o->mModel <= 227) // Ped::HandlePickupCollision
        {
            SpritePtr s = o->mSprite;
            out.push_back(PickupSpot{s->mXy.x.ToFloat(), s->mXy.y.ToFloat(), s->mZpos.ToFloat(), o->mModel});
        }
    });
}

int net::engine::PickupModel(const EntityState& e)
{
    return e.type == kEntityObject ? e.f[kObjModel] : 0;
}
