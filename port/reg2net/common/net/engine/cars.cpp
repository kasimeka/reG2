// port/net (port/docs/netcode.md, "Entities"): a car as a snapshot entity, and the server's state
// put into this game's car: its place, its whole physics, its damage, lights, horn and colour.
#include "internal.hpp"
#include "dev/dev.hpp"
#include "members.hpp"
#include <stdio.h>
#include "reg2client/game.hpp"
using namespace reg2client;

int net::engine::CarModel(const EntityState& e)
{
    return e.type == kEntityCar ? e.f[kCarModel] : -1;
}

bool net::engine::CarSize(int model, float* pWidth, float* pLength)
{
    const car_info* info = gGtx_0x106C && model >= 0 && model < 256 ? gGtx_0x106C->get_car_info_4BF1F0((u8)model) : NULL;
    if (!info || !info->w || !info->h)
    {
        return false;
    }
    *pWidth = info->w / 64.0f;
    *pLength = info->h / 64.0f;
    return true;
}

namespace
{
using net::engine::Member;

// A car's whole physics state on the wire: every CarPhysics member but its two pointers and the unused padding, at
// its own size. Whatever acts on a car (input, collisions, slopes, oil, skids) leaves its mark here, so a predicted car
// goes on from exactly the server's.
#define PM(member, sz, sg) NET_MEMBER(CarPhysics, member, sz, sg)
#define PM_POINT(member) PM(member.x, 4, true), PM(member.y, 4, true)
const Member kPhysics[] = {
    PM_POINT(mVelReadOnly), PM(mDamagedUntilCycle, 4, false), PM_POINT(mLastSkidPos[0]),
    PM_POINT(mLastSkidPos[1]), PM_POINT(mLastSkidPos[2]), PM_POINT(mLastSkidPos[3]),
    PM_POINT(mCm1), PM_POINT(mCp1), PM_POINT(mLinvel1), PM_POINT(mForceAccum),
    PM_POINT(mLinearAccel), PM(mTheta, 2, true), PM(mGasPedal, 4, true),
    PM(mBrakePressure, 4, true), PM(mAirZVel, 4, true), PM(mCp3, 4, true), PM(mZVel, 4, true),
    PM(mAngVelRad, 4, true), PM(mPointingAngRad, 4, true), PM(mTorqueAccum, 4, true),
    PM(mAngularAccel, 4, true), PM(mFrontSkid, 4, true), PM(mRearSkid, 4, true), PM(mState, 4, true),
    PM(mTimerSinceLastMove, 1, false), PM(mIsFootBrakeOn, 1, true), PM(mIsHandBrakeOn, 1, true),
    PM(mIsForwardGasOn, 1, true), PM(mIsBackwardGasOn, 1, true), PM(mIsCoasting, 1, true),
    PM(mSurfaceType, 4, true), PM(mBlockSpec, 4, true), PM(mOilSpinDir, 4, true),
    PM(mOilSpinTimer, 1, true), PM(mCurrentSlopeLength, 1, false), PM(mCurrentSlopeLeftTiles, 1, true),
    PM(mCurrentTileZ, 1, false), PM(mHandBrakeForce, 1, true), PM(mCarModel, 1, true),
    PM(mSbw, 1, true), PM(mTpa, 1, true), PM(mDriveWheelsLockedQ, 1, false),
    PM(mTurnDirection, 1, true)};
#undef PM_POINT
#undef PM
const size_t kPhysicsCount = sizeof(kPhysics) / sizeof(kPhysics[0]);
// mCp1.x: 0 only for a car without physics (nobody is at x 0)
const int kCp1X = net::engine::MemberIndex(kPhysics, kPhysicsCount, "mCp1.x");
static_assert(net::engine::kCarPhysics + sizeof(kPhysics) / sizeof(kPhysics[0]) <= net::kMaxFields, "a car's fields");

} // namespace

bool net::engine::CarHasPhysics(const EntityState& e)
{
    return e.f[kCarPhysics + kCp1X] != 0;
}

int net::engine::gExplosionsCarried, net::engine::gWrecksReplaced, net::engine::gWrecksMade;
net::engine::CarStateDiffs net::engine::gCarStateDiffs;

namespace
{
bool gServerExplosion; // SetCarState blowing a car up as the server's did
} // namespace

// gPortCarMayExplode on a client: a car the server sends only when the server's blew up (SetCarState), its own others
bool net::engine::ClientCarMayExplode(CarPtr car)
{
    if (gServerExplosion)
    {
        return true;
    }
    for (const auto& r : ReplicaCars())
    {
        if (r.second == car)
        {
            return false;
        }
    }
    return true;
}

void net::engine::CarPhysicsFields(std::vector<FieldDesc>& out)
{
    AppendFields(kPhysics, kPhysicsCount, out);
}

namespace
{
// What the level start's script commands and the game's own set on a car that is its behaviour (not where it is in this
// game's structures: a detached trailer, a car on a train, being crushed)
const u16 kCarFlagsSent = car_flag::NoPassengers | car_flag::NoCollisionDamage | car_flag::CarAlarm | car_flag::Bulletproof |
                          car_flag::Rocketproof | car_flag::Flameproof | car_flag::ResistsPushWhenStopped |
                          car_flag::JammedAccelerator;

// The roof turret (Car::RotateRoofObjectTowardTarget's): its angle is the attachment's on top of the car's
AttachedSpritePtr RoofTurret(CarPtr c)
{
    const s32 model = c->IsTank() ? objects::tank_cannon_148 : c->IsGunJeep() ? 248 : c->IsFireTruck() ? objects::water_cannon_114 : 0;
    return model ? c->mAttachments.GetSpriteForModel(model) : NULL;
}
} // namespace

namespace
{
// A wreck's fire (Car::SpawnFire's, explosion type 4, burning until a fire engine puts it out), or NULL; one going
// out has its timer at 2 or less (SpriteList::ExpireAttachedFlames)
ExplosionPtr WreckFire(CarPtr c)
{
    for (AttachedSpritePtr a = c->mAttachments.mP18; a; a = a->mpNext)
    {
        const s32 type = a->mpSprite->GetType();
        ObjectPtr o = a->mpSprite->mObject2CPtr;
        if ((type == sprite_types_enum::object_1 || type == sprite_types_enum::code_obj1_4 || type == sprite_types_enum::map_obj_5) && o &&
            o->IsFireExplosion() && o->mpAny.pExplosion && o->mpAny.pExplosion->mType == explosion_type::car_fire_4 &&
            o->mpAny.pExplosion->mTimer > 2)
        {
            return o->mpAny.pExplosion;
        }
    }
    return NULL;
}

// The server's wreck burns only where Car::SpawnFire could send a fire engine to it, and a client sends none: its wreck
// burns as the server's does, lit as SpawnFire lights it
void SetWreckFire(CarPtr car, bool burns)
{
    ExplosionPtr fire = WreckFire(car);
    if (burns && !fire)
    {
        ObjectPtr o = gObject_5C->CreateExplosion(car->mCarSprite->mXy.x, car->mCarSprite->mXy.y, 4, Ang16(0), explosion_type::car_fire_4,
                                                car->mExploderPedId);
        if (o)
        {
            car->mCarSprite->AttachSprite(o->mSprite, Fix16(0), Fix16(0), Ang16(0));
        }
    }
    else if (!burns && fire)
    {
        car->mAttachments.ExpireAttachedFlames();
    }
}
} // namespace

void net::engine::CaptureCar(CarPtr c, Snapshot& out)
{
    EntityState e = Entity(kCarIdBase + (uint32_t)c->mCarId, kEntityCar);
    PutPosition(e, c->mCarSprite);
    e.f[kCarModel] = c->mCarInfoIdx;
    e.f[kCarDriver] = !c->mDriver ? kDriverNone : IsSpareDriver(c->mDriver) ? kDriverTraffic : kDriverPed;
    e.f[kCarDamage] = c->mDamage;
    e.f[kCarAreas] = (int32_t)c->mDamagedAreas.m_var;
    e.f[kCarWrecked] = (IsWrecked(c) ? kCarWreck : 0) | (WreckFire(c) ? kCarWreckBurns : 0);
    e.f[kCarLights] = (u8)c->mLightFlags;
    e.f[kCarFlash] = (u8)c->mFlashPhaseCounter;
    e.f[kCarHorn] = c->mHorn;
    e.f[kCarHornCooldown] = c->mHornCooldown;
    // Its colour: a remap, or the model's own palette (-1: Car::AssignRandomRemap picks it as one choice, and it
    // leaves the remap as it was, so the remap alone said nothing then)
    e.f[kCarRemap] = c->mCarSprite->mPaletteType == palette_types_enum::car_remaps_3 ? c->mCarSprite->get_remap() : -1;
    AttachedSpritePtr turret = RoofTurret(c);
    e.f[kCarTurret] = turret ? turret->mOffsetRot.rValue : 0;
    e.f[kCarTrailer] = CarRef(TowedTrailer(c));
    e.f[kCarFlags] = c->mFlags & kCarFlagsSent;
    CaptureCarAi(c, e);
    if (CarPhysicsPtr m = c->mPhysics)
    {
        CaptureMembers(m, kPhysics, kPhysicsCount, e, kCarPhysics);
    }
    out.entities.push_back(e);
}

// A car or a ped moved and turned at once. The collision grid keeps a sprite in the rows of its collision rect as it
// was added (SpriteGrid::RemoveFromRegionBuckets takes it out of the rows of the stored rect, and
// AddToRegionBuckets computes a new one): so position and rotation both change between the two. Turning a
// sprite while it is in the grid, as Car::SetPosition followed by a turn did, left it in rows its next
// removal missed; once it was freed and reused (a roof light, a particle), a collision query crashed on it.
// Only a car in the collision grid is moved: one that is going away (despawning_5, despawned_6: its last update
// left it out of the grid, and freeing it doesn't look there) or carried by something (deactivated_7: in grid 3,
// Car::Deactivate, its carrier moves it) would be put into the grid by the move and left there when freed.
void net::engine::MoveCar(CarPtr car, const Fix16& x, const Fix16& y, const Fix16& z, const Ang16& rot)
{
    const s32 status = car->mDespawnStatus;
    if (status == car_despawn_status::despawning_5 || status == car_despawn_status::despawned_6 || status == car_despawn_status::deactivated_7 ||
        !OnMap(x, y, kCarIdBase + (uint32_t)car->mCarId))
    {
        return;
    }
    SpritePtr s = car->mCarSprite;
    gSpriteGrid_1->RemoveFromRegionBuckets(s);
    s->set_xyz_lazy(x, y, z);
    s->set_ang_lazy(rot);
    if (CarPhysicsPtr m = car->mPhysics)
    {
        const Fix16 steer = m->mPointingAngRad; // SetSprite zeroes the steering
        m->SetSprite(s);
        m->mPointingAngRad = steer;
    }
    gSpriteGrid_1->AddToRegionBuckets(s);
}

void net::engine::SetCarPhysics(CarPtr car, const EntityState& e)
{
    if (!CarHasPhysics(e))
    {
        return; // asleep on the server: this game's goes on (or stays asleep)
    }
    // Awake there, asleep here (a car without a driver here, settled, gave its physics back: Car::ServicePhysics):
    // woken as the game wakes a car that is hit (Car::SetupCarPhysicsAndSpriteBindingWithTrailer), else it isn't
    // simulated between snapshots, only moved by each one (the comparison check: a third of the cars)
    if (!car->mPhysics)
    {
        car->SetupCarPhysicsAndSpriteBindingWithTrailer();
    }
    if (CarPhysicsPtr m = car->mPhysics)
    {
        ApplyMembers(m, kPhysics, kPhysicsCount, e, kCarPhysics);
    }
}

bool net::engine::IsWrecked(CarPtr car)
{
    // 32000 alone isn't one: a client's car whose explosion waits for the server's (Car::HandleCarExplosion sets 32001)
    return car->mWreckCountdown || car->mDamage > 32000 || car->mEngineStatus == car_engine_status::destroyed_6;
}

// The fire a car's damage makes (Car::AccumulateDamage: its flames as the damage crosses 16000, then 25000)
int net::engine::FireLevel(int32_t damage)
{
    return damage >= 25000 ? 4 : damage >= 16000 ? 3 : 0;
}

// A car the server blew up blows up here, as from its damage (Car::AddDamage)
void net::engine::ExplodeAsServer(CarPtr car)
{
    gServerExplosion = true;
    car->HandleCarExplosion(explosion_type::item_19);
    gServerExplosion = false;
    gExplosionsCarried++;
}

// A car made here for a wreck of the server's: the end of Car::HandleCarExplosion and its wreck countdown, without the
// explosion, the kills and the score (it blew up before this client saw it)
static void MakeWreck(CarPtr car)
{
    car->mAttachments.ExpireAttachedFlames();
    car->mAttachments.DestroyAllAttached();
    car->mDamage = 32001;
    car->SetEngineDamaged();
    car->TurnToWreck();
    net::engine::gWrecksMade++;
}

bool net::engine::CarModelWrecks(int model)
{
    if (!gGtx_0x106C || model < 0 || model > 255 || !gGtx_0x106C->does_car_exist((u8)model))
    {
        return false;
    }
    const int wreck = gGtx_0x106C->get_car_info_5AA3B0((u8)model)->wreck + car_model_enum::WRECK0;
    return wreck <= 255 && gGtx_0x106C->does_car_exist((u8)wreck);
}

bool net::engine::SetCarState(CarPtr car, const EntityState& e, bool fresh)
{
    const bool there = (e.f[kCarWrecked] & kCarWreck) != 0, here = IsWrecked(car);
    CarStateDiffs& d = gCarStateDiffs;
    d.cars++;
    d.wreckHereOnly += here && !there;
    d.wreckThereOnly += there && !here;
    if (!here && !there)
    {
        d.damage += car->mDamage != e.f[kCarDamage];
        const int level = FireLevel(e.f[kCarDamage]);
        d.fireAbove += car->mDamageLevel > level;
        d.fireBelow += car->mDamageLevel < level;
    }
    if (there && !here && !CarModelWrecks(car->mCarInfoIdx))
    {
        return false;
    }
    if (there && !here)
    {
        if (fresh)
        {
            MakeWreck(car);
        }
        else
        {
            ExplodeAsServer(car);
        }
        SetWreckFire(car, (e.f[kCarWrecked] & kCarWreckBurns) != 0);
        return true;
    }
    if (there)
    {
        SetWreckFire(car, (e.f[kCarWrecked] & kCarWreckBurns) != 0);
    }
    if (!there && here)
    {
        return false; // a wreck of this game's own (a collision predicted harder than the server's)
    }
    if (!there)
    {
        car->mDamage = (s16)e.f[kCarDamage];
        car->mDamagedAreas.m_var = (u32)e.f[kCarAreas];
        // And its fire, which only crossing a threshold here starts: a car the server set on fire burnt only where its
        // damage was predicted, and one that burnt here alone burnt on to a wreck the server didn't have
        // Up, the flames it lacks are added as Car::AccumulateDamage adds them (the small one at 16000, the huge one at
        // 25000), and those it has stay where they burn; down, they go out and the level's are lit again
        const int level = FireLevel(car->mDamage);
        if (car->mDamageLevel != level)
        {
            const Fix16_Point atDefault(0, 0); // where the game puts its flames when no hit position is given
            int had = car->mDamageLevel;
            if (had > level)
            {
                car->mAttachments.ExpireAttachedFlames();
                had = 0;
            }
            if (had < 3 && level >= 3)
            {
                car->SpawnDamageFireEffect(1, &atDefault);
            }
            if (had < 4 && level == 4)
            {
                car->SpawnDamageFireEffect(2, &atDefault);
            }
            car->mDamageLevel = (u8)level;
        }
    }
    // Its proofs, alarm and the like: a client runs no script, and the level start sets them
    car->mFlags = (u16)((car->mFlags & ~kCarFlagsSent) | (e.f[kCarFlags] & kCarFlagsSent));
    // Its turret's aim: a remote driver's turn was predicted only once the snapshots had it, and a car made here starts at 0
    if (AttachedSpritePtr turret = RoofTurret(car))
    {
        turret->mOffsetRot.rValue = (s16)e.f[kCarTurret];
    }
    // Its lights and horn: a siren switched with the horn key (Car::HandleSpecialInput counts the horn down) came
    // on again here after the server had it off
    // Emergency lights only on a car with the roof lights they flash (Car::UpdateRoofLightFlasher reads those)
    car->mLightFlags = (char_type)(car->HasEmergencyLights() ? e.f[kCarLights] : e.f[kCarLights] & ~4);
    car->mFlashPhaseCounter = (char_type)e.f[kCarFlash];
    // A train's horn is this machine's: it honks when the local player is near (Car::TrainUpdate), the server's slot 0 there
    if (!car->IsTrainModel())
    {
        car->mHorn = (u8)e.f[kCarHorn];
        car->mHornCooldown = (u8)e.f[kCarHornCooldown];
    }
    if (e.f[kCarRemap] >= 0 && e.f[kCarRemap] < 256)
    {
        // On the sprite, as a gang car is made (TrafficSpawner): Car::SetCarRemap leaves models without remaps (a
        // limo, a bank van) as they are
        CarPtr trailer = car->mpTrailer ? car->mpTrailer->mTrailerCar : NULL;
        for (CarPtr c : {car, trailer})
        {
            SpritePtr s = c ? c->mCarSprite : NULL;
            if (s && (s->mPaletteType != palette_types_enum::car_remaps_3 || s->get_remap() != e.f[kCarRemap]))
            {
                s->SetRemap((s16)e.f[kCarRemap]);
            }
        }
    }
    else if (e.f[kCarRemap] < 0)
    {
        // The model's own palette there: a car made or adopted here kept the remap it was given (shown in another colour)
        car->mCarSprite->SetPaletteSprites();
        if (car->mpTrailer && car->mpTrailer->mTrailerCar)
        {
            car->mpTrailer->mTrailerCar->mCarSprite->SetPaletteSprites();
        }
    }
    return true;
}

void net::engine::DebugCarDiff(CarPtr car, const EntityState& e, uint32_t tick)
{
    CarPhysicsPtr m = car ? car->mPhysics : NULL;
    if (!Debug().carDiff || !m || !CarHasPhysics(e))
    {
        return;
    }
    char line[2048];
    int n = 0;
    for (size_t i = 0; i < kPhysicsCount && n < (int)sizeof(line) - 80; i++)
    {
        const int32_t here = GetMember(m, kPhysics[i]), there = e.f[kCarPhysics + i];
        if (here != there)
        {
            n += snprintf(line + n, sizeof(line) - n, " %s %d/%d", kPhysics[i].name, here, there);
        }
    }
    if (n)
    {
        printf("net: tick %u, our car predicted (here/server):%s\n", tick, line);
    }
}

CarPtr net::engine::TowedTrailer(CarPtr cab)
{
    return cab->mpTrailer && cab->mpTrailer->mTruckCab == cab ? cab->mpTrailer->mTrailerCar : NULL;
}

// Hitched or not as the server has it: a cab hitches a trailer it backs onto (Car::TryHitchTrailer), on each side by its
// own prediction
void net::engine::ApplyTrailer(CarPtr cab, const EntityState& e)
{
    CarPtr want = RefCar(e.f[kCarTrailer]);
    CarPtr have = TowedTrailer(cab);
    if (want == have)
    {
        return;
    }
    if (have)
    {
        cab->DetachTrailer();
    }
    // Only a truck cab hitches, only a trailer, with a Trailer left in the pool (Allocate takes one unchecked): the
    // game's own rule (Car::TryHitchTrailer)
    if (want && !want->mpTrailer && want != cab && !cab->mpTrailer && cab->IsTruckCab() && want->IsTrailerInfo() && gTrailerPool &&
        gTrailerPool->mPool.mpHead)
    {
        cab->AttachTrailer(want);
    }
}
