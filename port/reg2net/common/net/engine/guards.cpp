// port/net (port/docs/netcode.md, "The client"): the game's own logic made safe for a network game, on the server and the
// clients alike: peds given orders a network game breaks (a car-jack from a car, a punch from a seat), the arrows to
// the other players, what is attached to a car.
#include "internal.hpp"
#include <algorithm>
#include <set>
#include "reg2client/game.hpp"
#include "reg2client/hooks.hpp"
using namespace reg2client;

// Pulling someone out of a car is done on foot (Ped::PullDriverOutOfCarStateMachine moves its char). A cop
// given that order through its group here (PedGroup::PromoteMemberToLeader) and sat in a car since (the
// server's ped was there: the snapshot, or its own car-jack predicted differently) kept it, and crashed on it.
// So did a punch (Ped::MeleeAttackStateMachine) and an attack on foot (Ped::AttackTargetStateMachine)
namespace
{
bool OnFootOnly(s32 objective)
{
    return objective == objectives_enum::pull_driver_out_32 || objective == objectives_enum::punch_char_23 ||
           objective == objectives_enum::kill_char_on_foot_20;
}

// In the car's list of passengers (the game's own bookkeeping; car_entry.cpp's IsPassengerOf goes by the ped's states)
bool InPassengerList(CarPtr car, PedPtr ped)
{
    for (PedListNodePtr n = car->mPassengersList.mpFirstPed; n; n = n->mpNext)
    {
        if (n->mCharPed == ped)
        {
            return true;
        }
    }
    return false;
}

// A player on foot at the map's bottom (z 1) with no block under it has fallen through the floor, and would walk there
// for good: onto its column's ground
void LiftFromUnderMap(PedPtr ped)
{
    SpritePtr s = ped && !ped->mCar && ped->mGameObject ? ped->mGameObject->mSpritePtr : NULL;
    const s32 state = ped ? ped->mPedState1 : 0;
    if (!s || !gMap_0x370 || state == ped_state_1::immobilized_8 || state == ped_state_1::dead_9 || s->mZpos.ToInt() > 1)
    {
        return;
    }
    const s32 x = s->mXy.x.ToInt(), y = s->mXy.y.ToInt();
    gmp_block_info* floor = gMap_0x370->GetBlock(x, y, 0);
    s32 z = 0;
    gmp_block_info* top = gMap_0x370->FindHighestBlockForCoord(x, y, &z);
    if ((!floor || IS_AIR_TYPE(floor->mSlopeType)) && top && !IS_AIR_TYPE(top->mSlopeType) && z >= 1 && z < 7)
    {
        net::engine::MovePed(ped, s->mXy.x, s->mXy.y, Fix16(z + 1), s->mRotation);
    }
}
} // namespace

void net::engine::GuardPeds()
{
    // A network game's police stop at 1 star (Police's constructor): --police N lets them go to N, here and on
    // the server (a client's own crimes, predicted, add points up to it: Ped::add_wanted_points)
    if (MaxWantedStars() > 1)
    {
        gPolice_7B8->mMaxWantedStars = MaxWantedStars();
    }
    GuardTrains(); // before the next: a player driving a reversed train sits in its old carriage, not the lead's driver
    // Two players getting into one empty car by the same door at once: the second one's entry ends with it as the
    // driver, without pulling the first out, which sits on in it as no driver or passenger. The
    // car doesn't know it: blown up, it doesn't kill it, and it drives the wreck without physics (a crash). Out at
    // the side, as a car-jack would have put it
    for (int i = 0; i < PlayerCount(); i++)
    {
        PedPtr ped = InGamePed(i);
        LiftFromUnderMap(ped);
        CarPtr car = ped ? ped->mCar : NULL;
        if (car && ped->mPedState1 == ped_state_1::in_car_10 && car->mDriver != ped && !InPassengerList(car, ped))
        {
            ForceOutBesideCar(ped, car);
        }
    }
    // Any other ped driving a car with another driver or none (Ped::HandleShootingAtCar seats a scared one over a dummy_3
    // driver; two entries predicted into one tick): getting out, it clears that seat or reads no driver (Car::ClearDriver)
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        CarPtr car = p->mCar;
        if (car && !p->mPlayer && !p->mEnterCarAsPassenger && p->mPedState2 == ped_state_2::ped2_driving_10 && car->mDriver != p &&
            !car->IsTrainModel() && !IsSpareDriver(p) && !InPassengerList(car, p))
        {
            ForceOutBesideCar(p, car);
        }
    }
    // A ped knocked flying (its body an object, Ped::mpObj2C) whose object is gone (the snapshot's removal, or
    // the server's pickups taking its place): Char::UpdateImmobilized read the object's sprite, freed (a crash at the end
    // of a long game). Without it, the game's own way: the ped is killed where it lies
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        ObjectPtr body = p->mpObj2C;
        if (body && !body->mSprite)
        {
            p->mpObj2C = NULL;
        }
    }
    // A car's AI remembered a car it hit that has no sprite now (one going), and read its position on the next tick
    // (CarAI::ManageCollisions: a crash in a resimulation)
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        CarAIPtr ai = c->mAI;
        if (ai && ai->mCarInCollision && !ai->mCarInCollision->mCarSprite)
        {
            ai->mCarInCollision = NULL;
            ai->mBf24.bCollidedWithCar = 0; // the collision to handle (it says there is a car)
        }
    }
    // A chase task (police cars boxing in a wanted player) whose driver has no car with it now: its car went (the
    // server's) or is another (the snapshot's). CarAI::UpdateStateMachine found that driver in the table
    // (FindDriverInState) and read its car's task. Freed, and no car keeps it (as AmbulanceService does)
    static net::FixedSet<PedPtr, kMaxPeds> peds; // static: a few KB, every tick
    static net::FixedSet<CarPtr, kMaxCars> cars;
    static net::FixedSet<CarPtr, TrainCarList::capacity()> carriages; // a train's carriages aren't on the pool's list
    peds.clear();
    cars.clear();
    carriages.clear();
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        peds.insert(p);
    }
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        cars.insert(c);
    }
    TrainCarList wagons;
    TrainCars(wagons);
    for (CarPtr w : wagons)
    {
        carriages.insert(w);
    }
    for (CarChaseTaskView t : gCarChaseTaskTable->mEntries)
    {
        PedPtr d = t.mpDriver;
        CarPtr car = d && peds.count(d) ? d->mCar : NULL;
        if (t.mInUse == 1 && !(car && cars.count(car) && car->mpChaseTask == &t))
        {
            cars.ForEach([&](CarPtr c) { c->mpChaseTask = c->mpChaseTask == &t ? NULL : c->mpChaseTask; });
            gCarChaseTaskTable->FreeEntry(&t);
        }
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        // A ped on foot in the car state (the snapshot's: the server's got in, its entry here another) with no car to get
        // into: Ped::UpdateCharB4 seats it in its char's target car, and read none. Its own car, or on foot
        // So for getting in and out (the snapshot's states, the car not here: Char::UpdateAnimState aligned it
        // with the doors of none, CarDoorAlignmentSolver): the car it gets into, or on foot
        CharPtr body = p->mGameObject;
        const s32 s1 = p->mPedState1;
        if (body && (s1 == ped_state_1::in_car_10 || s1 == ped_state_1::entering_car_3 || s1 == ped_state_1::exiting_car_4) &&
            !(body->mTargetCar && cars.count(body->mTargetCar)))
        {
            if (p->mCar && cars.count(p->mCar))
            {
                body->mTargetCar = p->mCar;
            }
            else if (s1 == ped_state_1::entering_car_3 && p->mTargetToEnter && cars.count(p->mTargetToEnter))
            {
                body->mTargetCar = p->mTargetToEnter;
            }
            else
            {
                p->mPedState1 = ped_state_1::walking_0;
            }
        }
        // Pulled out at a car door whose car is gone (the snapshot's removal): Char::UpdateImmobilized read it, unchecked
        else if (body && PhaseOf(p) == kPhaseDoor &&
                 !((cars.count(body->mTargetCar) || carriages.count(body->mTargetCar)) && body->mTargetCar->mCarSprite))
        {
            CancelPhase(p);
        }
        // Jacking a driver with no car (the snapshot's removal, or the animation without the jack): Char::UpdateAnimState
        // read it, unchecked
        else if (body && !p->mCar && body->mAnimationState == Char_Anim_state::Carjacking_9 &&
                 !(cars.count(body->mTargetCar) && body->mTargetCar->mCarSprite))
        {
            CancelPhase(p);
        }
        // In any other state, a target car that is gone (the snapshot's removal; the game never clears it): a ped leaving
        // a car on foot looks for its door through it (Ped::FindUsableCarDoor), and read the freed car
        else if (body && body->mTargetCar && !cars.count(body->mTargetCar) && !carriages.count(body->mTargetCar) &&
                 s1 != ped_state_1::entering_train_5 && s1 != ped_state_1::immobilized_8)
        {
            body->mTargetCar = NULL;
        }
        if (p->mCar && !p->mGameObject &&
            (OnFootOnly(p->mObjective) || OnFootOnly(p->mInternalObjective)))
        {
            p->mObjective = objectives_enum::no_obj_0;
            p->mInternalObjective = objectives_enum::no_obj_0;
        }
        // A fire engine's crew told to aim its water cannon from a car without one, or at no car (here its car was
        // another than the server's, or the order came first): Ped::AimVehicleTurretStateMachine read the cannon
        const bool aiming = p->mObjective == objectives_enum::turret_put_out_car_fire_60 ||
                            p->mInternalObjective == objectives_enum::turret_put_out_car_fire_60;
        if (aiming && (!p->mTargetObjectiveCar || !p->mCar ||
                       !p->mCar->mAttachments.GetSpriteForModel(objects::water_cannon_114)))
        {
            p->mObjective = objectives_enum::no_obj_0;
            p->mInternalObjective = objectives_enum::no_obj_0;
        }
    }
}

// An arrow to each other player in the game. The game makes them when the HUD starts (Hud::Init: those in the
// game then) and drops one for good once its player is out of the game for a tick (ArrowTrace::UpdateAimCoordinates):
// here players join after the start, and come and go with the snapshots, so a missing one is made again (all of them,
// as the game makes them), before each tick, the resimulated ones too
void net::engine::KeepPlayerArrows()
{
    if (!gHud_2B00 || !gGame_0x40 || gGameSession->GetMultiplayerGamemode() == TAG_GAME_3)
    {
        return; // the tag game: an arrow to the fugitive alone (TagGame.cpp)
    }
    Hud_Arrow_7C_ArrayView arrows = gHud_2B00->mArrows;
    for (int i = 0; i < MAX_PLAYERS; i++)
    {
        PlayerPtr p = gGame_0x40->mPlayers[i];
        if (!p || p->mIsUser || !p->mInUse || !p->mPlayerPed)
        {
            continue;
        }
        bool found = false;
        for (Hud_ArrowView a : arrows.mArray)
        {
            ArrowTraceView t = a.mTargets.mPrimaryTarget;
            const bool mine = a.mTargets.mGangInfo.mInUse && t.mTargetType == ArrowTargetType::Player_6 && t.mPlayer == p;
            // Made while its player had no ped (CreatePlayerArrows): uncoloured, sprite 0 (a cursor)
            if (mine && a.mTargets.mArrowSprtIdx == 0)
            {
                a.SetPlayerArrowColour(p->mPlayerPed);
            }
            found = found || mine;
        }
        if (!found)
        {
            static unsigned made;
            if (++made <= 20 || made % 100 == 0)
            {
                printf("net: the arrows to the other players made again (%u times), player %d's was missing\n", made, i);
            }
            arrows.CreatePlayerArrows();
            return;
        }
    }
}

// What is attached to a car (a tank's turret, a fire engine's water cannon) or a ped (its fire) put back on it after the
// snapshot or the blend moved it, before the frame is drawn: the game moves an attachment with its car or ped in the tick
// only, so it was drawn where that had been
namespace
{
// Whether grid 3 links <s> in the cell of its place, where SpriteGrid::Remove looks for it
bool LinkedInItsCell(SpritePtr s)
{
    const s32 x = std::min(255, std::max(0, s->mXy.x.ToInt())), y = std::min(255, std::max(0, s->mXy.y.ToInt()));
    for (GridSpriteLinkPtr l = gSpriteGrid_3->GetCollideListAt(x, y); l; l = l->mpNext)
    {
        if (l->mpSprite == s)
        {
            return true;
        }
    }
    return false;
}

void Anchor(SpritePtr owner, AttachedSpritePtr first)
{
    for (AttachedSpritePtr a = first; a; a = a->mpNext)
    {
        ObjectPtr o = a->mpSprite ? a->mpSprite->AsObject2C() : NULL;
        if (!o || !o->mSprite || o->mRemovalState)
        {
            continue;
        }
        // As the game does: the offset turned with its owner, its rotation on top of the owner's
        Fix16 x = owner->mXy.x, y = owner->mXy.y;
        if (a->mOffsetX != Fix16(0) || a->mOffsetY != Fix16(0))
        {
            x = a->mOffsetX;
            y = a->mOffsetY;
            Ang16 rot = owner->mRotation;
            Ang16::RotateVector(x, y, rot);
            x += owner->mXy.x;
            y += owner->mXy.y;
        }
        // Its grid 3 link (Object::OnAttachedToSprite) moves with it, or the next Remove misses it: a freed sprite left linked
        const bool linked = LinkedInItsCell(o->mSprite);
        if (linked)
        {
            gSpriteGrid_3->Remove(o->mSprite);
        }
        o->mSprite->set_xyz_lazy(x, y, owner->mZpos);
        o->mSprite->set_ang_lazy(owner->mRotation + a->mOffsetRot);
        if (linked)
        {
            gSpriteGrid_3->AddToSingleBucket(o->mSprite);
        }
    }
}
} // namespace

void net::engine::AnchorAttachments()
{
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        if (c->mCarSprite)
        {
            Anchor(c->mCarSprite, c->mAttachments.mP18);
        }
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        CharPtr c = p->mGameObject;
        if (c && c->mSpritePtr && c->mSpritePtr->mInstanceId)
        {
            Anchor(c->mSpritePtr, c->mObj2c.mP18);
        }
    }
}
