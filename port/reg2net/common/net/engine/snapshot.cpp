// port/net (port/docs/netcode.md, "Entities"): a snapshot captured from and applied to the game; the world entity
// (world_entity.cpp), the players (players.cpp), cars (cars.cpp), a client's replicas (replica.cpp) and pickups
// (pickups.cpp) do the parts. Also the helpers the engine's files share, the game's controls the session uses
// (running, the player count, the inputs, the tick) and a client's view of what is shown.
#include "internal.hpp"
#include "dev/dev.hpp"
#include <algorithm>
#include <ctype.h>
#include <math.h>
#include <string.h>
#include <unordered_map>
#include "reg2client/rand/owner.hpp"
#include "reg2client/host.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/rand/state.hpp"
#include "reg2client/game.hpp"
using namespace reg2client;


// --- Shared helpers ---

PlayerPtr net::engine::GetPlayer(int slot)
{
    GamePtr g = gGame_0x40;
    return g && slot >= 0 && slot < (int)g->mNumPlayers ? g->mPlayers[slot] : NULL;
}

PedPtr net::engine::InGamePed(int slot)
{
    PlayerPtr p = GetPlayer(slot);
    return p && p->mInUse ? p->mPlayerPed : NULL;
}

int32_t net::engine::CarRef(CarPtr car)
{
    return car ? car->mCarId + 1 : 0;
}

uint32_t net::engine::CarRefNetId(int32_t ref)
{
    return ref ? kCarIdBase + (uint32_t)(ref - 1) : 0;
}

CarPtr net::engine::RefCar(int32_t ref)
{
    return ref ? ReplicaCar(CarRefNetId(ref)) : NULL;
}

SpritePtr net::engine::CharSprite(PedPtr ped)
{
    return ped->mGameObject ? ped->mGameObject->mSpritePtr : NULL;
}

SpritePtr net::engine::PedSprite(PedPtr ped)
{
    return ped->mCar ? ped->mCar->mCarSprite : CharSprite(ped);
}

net::EntityState net::engine::Entity(uint32_t id, uint8_t type)
{
    EntityState e;
    memset(&e, 0, sizeof(e));
    e.id = id;
    e.type = type;
    return e;
}

static_assert(net::engine::kPlayerX == 0 && net::engine::kCarX == 0 && net::engine::kPedX == 0 && net::engine::kObjX == 0 && net::engine::kPlayerRot == 3 &&
                  net::engine::kCarRot == 3 && net::engine::kPedRot == 3 && net::engine::kObjRot == 3 && net::engine::kTrainX == 0 &&
                  net::engine::kTrainRot == 3,
              "every entity with a place has x, y, z, rot first");

void net::engine::PutPosition(EntityState& e, SpritePtr s)
{
    e.f[0] = s->mXy.x.mValue;
    e.f[1] = s->mXy.y.mValue;
    e.f[2] = s->mZpos.mValue;
    e.f[3] = s->mRotation.rValue;
}

bool net::engine::Near(SpritePtr s, int32_t x, int32_t y, int32_t radius)
{
    const int32_t dx = s->mXy.x.mValue - x, dy = s->mXy.y.mValue - y;
    return dx < radius && dx > -radius && dy < radius && dy > -radius;
}

net::engine::ReachArea::ReachArea(const Snapshot& snap, float margin) : mFoci(PlayerFoci(LocalPlayer())), mReach(SnapshotReach(snap) - margin)
{
}

float net::engine::ReachArea::DistanceTo(SpritePtr s) const
{
    return DistanceTo(s->mXy.x.ToFloat(), s->mXy.y.ToFloat());
}

float net::engine::ReachArea::DistanceTo(float x, float y) const
{
    float d = 1e9f;
    for (int k = 0; k < mFoci.count; k++)
    {
        const float dx = x - mFoci.x[k], dy = y - mFoci.y[k];
        d = std::min(d, sqrtf(dx * dx + dy * dy));
    }
    return d;
}

bool net::engine::ReachArea::Inside(SpritePtr s) const
{
    return mFoci.count && DistanceTo(s) < mReach;
}

bool net::engine::ReachArea::Beyond(SpritePtr s) const
{
    return s && mFoci.count && DistanceTo(s) > mReach;
}

bool net::engine::IsSpareDriver(PedPtr ped)
{
    return ped && gCarManager_6C && ped == gCarManager_6C->GetSpareDriver();
}

// The collision grid's rows and cells are the map's 256 by 256 blocks, unchecked: a sprite put off the map is linked
// into memory past them (a cycle there hung the next removal)
bool net::engine::OnMap(const Fix16& x, const Fix16& y, uint32_t id)
{
    const int32_t kMax = 256 << 14;
    if (x.mValue >= 0 && x.mValue < kMax && y.mValue >= 0 && y.mValue < kMax)
    {
        return true;
    }
    printf("net: CHECK entity %u moved off the map, to (%.2f, %.2f): not moved\n", id, x.ToFloat(), y.ToFloat());
    return false;
}

bool net::engine::InsideBlock(int32_t x, int32_t y, int32_t z)
{
    const int32_t bx = x >> 14, by = y >> 14, bz = z >> 14;
    if (!gMap_0x370 || bx < 0 || bx > 255 || by < 0 || by > 255 || bz < 0 || bz > 7)
    {
        return false;
    }
    const gmp_block_info* block = gMap_0x370->GetBlock(bx, by, bz);
    return block && GET_BLOCK_TYPE(block->mSlopeType) != AIR && GET_SLOPE_BITS(block->mSlopeType) == 0;
}

void net::engine::MovePed(PedPtr ped, const Fix16& x, const Fix16& y, const Fix16& z, const Ang16& rot)
{
    SpritePtr s = CharSprite(ped);
    if (!s || AtCarDoor(ped) || !OnMap(x, y, kPedIdBase + ped->mId))
    {
        return; // getting in or out at the door, the game keeps its char's place in the collision grid itself: re-added, a link
                // stays behind (the walk to the door is plain walking: corrected, it no longer drifted from the server's)
    }
    gSpriteGrid_1->RemoveFromRegionBuckets(s);
    s->set_xyz_lazy(x, y, z);
    s->set_ang_lazy(rot); // what is drawn: the char's own rotation only reaches its sprite in its next update
    ped->SetRotation(rot);
    gSpriteGrid_1->AddToRegionBuckets(s);
    ped->mCam.x = x;
    ped->mCam.y = y;
    ped->mCam.z = z;
}

// --- The game ---

bool net::engine::GameRunning()
{
    return gGame_0x40 && gGame_0x40->mNumPlayers > 0;
}

uint32_t net::engine::GameCycle()
{
    return gpRng ? (uint32_t)gpRng->get_cur_rng() : 0;
}

int net::engine::PlayerCount()
{
    return gGame_0x40 ? gGame_0x40->mNumPlayers : 0;
}

int net::engine::LocalPlayer()
{
    return (int)NetworkPlayerIdx();
}

uint32_t net::engine::LocalInput()
{
    return CurrentNetInputs().mInputs[NetworkPlayerIdx()].mInputs;
}

void net::engine::SetPlayerInput(int player, uint32_t buttons)
{
    if (player >= 0 && player < MAX_PLAYERS)
    {
        CurrentNetInputs().mInputs[player].mInputs = buttons;
    }
}

unsigned short port_TypedChar(int dik); // compat/src/dinput.cpp: the character a key's last press typed, with shift

namespace
{
struct Typed
{
    s32 dik;
    u16 typed;
};
Typed gTyped[MAX_PLAYERS];
const uint32_t kKeyDown = 0x200000; // a key event's press, its DirectInput code in bits 12-20 (Source/input_bits.hpp)

u16 ChatChar(PlayerPtr pPlayer, s32 dik)
{
    const int i = pPlayer ? pPlayer->mPlayerIdx : -1;
    return i >= 0 && i < MAX_PLAYERS && gTyped[i].dik == dik ? gTyped[i].typed : 0;
}
} // namespace

void net::engine::SetPlayerTyped(int player, uint32_t buttons, uint16_t typed)
{
    if (player >= 0 && player < MAX_PLAYERS)
    {
        gTyped[player].dik = buttons & kKeyDown ? (s32)((buttons >> 12) & 0x1FF) : -1;
        gTyped[player].typed = typed;
        gPortChatChar = ChatChar;
    }
}

uint16_t net::engine::TypedChar(uint32_t buttons)
{
    return buttons & kKeyDown ? port_TypedChar((int)((buttons >> 12) & 0x1FF)) : 0;
}

bool net::engine::MenuOpen()
{
    return PortPauseMenu::IsOpen();
}

bool net::engine::MenuOnPlayers()
{
    return PortPauseMenu::IsOpen() && PortMenu::OnPlayers();
}

void net::engine::MenuKey(uint32_t dik, uint16_t typed)
{
    PortPauseMenu::HandleNetworkKey((s32)dik, typed);
}

net::engine::MenuChoice net::engine::TakeMenuChoice()
{
    return (MenuChoice)PortPauseMenu::TakeNetworkChoice();
}

void net::engine::OfferMenu(int ready, const char* vote)
{
    if (!PortPauseMenu::IsOpen())
    {
        return;
    }
    static wchar_t sVote[64];
    size_t c = 0;
    for (; vote[c] && c < GTA2_COUNTOF(sVote) - 1; c++)
    {
        sVote[c] = (wchar_t)(unsigned char)toupper((unsigned char)vote[c]);
    }
    sVote[c] = 0;
    PortMenu::OfferNetwork(ready, !vote[0] ? NULL : sVote);
}

bool port_PadMode(); // compat/src/pad.cpp
double port_ClockSpeed(); // compat/src/kernel.cpp: GTA2_SPEED
unsigned long long port_NowNs(); // compat/src/video_port.cpp

void net::engine::SetRoundPad(bool results)
{
    gPortNetRoundPad = results ? 2 : 1;
}

bool net::engine::PadMode()
{
    return port_PadMode();
}

bool port_TouchMode(); // the host's touch controls (reG2's PortTouch::Shown)

bool net::engine::TouchMode()
{
    return port_TouchMode();
}

void net::engine::IdleWait()
{
    // The game spins on its message loop and RunGameFrame until winmain.cpp's sMatchStartTime, as the original does,
    // and would keep a core busy. Never when a step is due (lockstep runs, replays), so nothing runs slower
    static const u32& sNextStep = PortStatic<u32>(0x6F5A28);
    if ((s32)(sNextStep - timeGetTime()) > 1)
    {
        Sleep(1);
    }
}

int net::engine::NetworkWaitMs()
{
    const int kMarginMs = 2, kMostMs = 50;
    static const u32& sNextStep = PortStatic<u32>(0x6F5A28);
    const int ms = (int)((s32)(sNextStep - timeGetTime()) / port_ClockSpeed()) - kMarginMs; // GTA2_SPEED: the game's ms
    return ms <= 0 ? 0 : ms < kMostMs ? ms : kMostMs;
}

void net::engine::HoldStep()
{
    static u32& sNextStep = PortStatic<u32>(0x6F5A28);
    sNextStep = timeGetTime() + (gGame_0x40 ? gGame_0x40->GetFrameDurationMs() : 33);
}

void net::engine::SetTickMs(int ms)
{
    if (gGame_0x40 && ms > 0)
    {
        gGame_0x40->mNetworkFrameMs = ms; // Game::GetFrameDurationMs in network games
    }
}

long long net::engine::GameNowUs()
{
    return (long long)(port_NowNs() / 1000);
}

void net::engine::SetPaceUs(int us)
{
    gPortNetPaceUs = us;
}

void net::engine::SeedRandom(uint32_t seed)
{
    PortRand::SetState(seed);
    PortRand::SetSeed(seed);
}

// --- Snapshots ---

void net::engine::CapturePed(PedPtr p, CarPtr driving, CarPtr riding, Snapshot& out)
{
    // On foot, driving or riding (a driver or passenger is where its car is); players are their own entities
    CarPtr in = driving ? driving : riding;
    SpritePtr s = in ? in->mCarSprite : !p->mCar ? CharSprite(p) : NULL;
    if (!s || p->mPedType == ped_type::player_2 || !(in || p->IsActive()) || IsSpareDriver(p)) // (drivers aren't "active")
    {
        return;
    }
    EntityState e = Entity(kPedIdBase + p->mId, kEntityPed);
    PutPosition(e, s);
    e.f[kPedRemap] = (uint8_t)p->mRemap;
    e.f[kPedCar] = CarRef(in); // a passenger's has the game's passenger flag with its state (PassengerThere)
    e.f[kPedState] = InCarTransition(p) ? 1 : 0;
    CapturePedState(p, e);
    out.entities.push_back(e);
}

void net::engine::Capture(Snapshot& out)
{
    out.entities.clear();
    CaptureWorld(out);
    for (int i = 0; i < PlayerCount(); i++)
    {
        CapturePlayer(i, out);
    }
    // Drivers by their cars: a traffic car knows its driver (Car::mDriver), but the driver's own mCar
    // needn't point back (measured: 1 of 12 did)
    std::unordered_map<PedPtr, CarPtr> driving, riding;
    for (CarPtr c = gCar_BC_Pool->mPool.mpPrev; c; c = c->mpNext)
    {
        if (c->mCarSprite)
        {
            CaptureCar(c, out);
            if (CarPtr trailer = TowedTrailer(c)) // off the pool's list while towed (Car::AttachTrailer)
            {
                CaptureCar(trailer, out);
            }
            if (c->mDriver && !IsSpareDriver(c->mDriver))
            {
                driving[c->mDriver] = c;
            }
            // Its passengers: those sitting in it (one getting in or out is on foot, its char at the door)
            for (PedListNodePtr n = c->mPassengersList.mpFirstPed; n; n = n->mpNext)
            {
                PedPtr q = n->mCharPed;
                if (q && q != c->mDriver && IsPassengerOf(q, c))
                {
                    riding[q] = c;
                }
            }
        }
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        auto d = driving.find(p);
        auto r = riding.find(p);
        CapturePed(p, d != driving.end() ? d->second : NULL, d == driving.end() && r != riding.end() ? r->second : NULL, out);
    }
    CapturePickups(out);
    CaptureTrains(out);
    CaptureShots(out);
    SortById(out);
}

void net::engine::Apply(const Snapshot& snap)
{
    if (const EntityState* w = FindWorld(snap))
    {
        ApplyWorld(*w);
    }
    // What the apply starts (a throw's object, a drowning, a death's voice) draws its own numbers, not the server's stream
    const PortRand::Scope scope(PortRand::kSnapshotApply);
    const s16 zoneTurn = ZoneTurn(); // the server's: a player put in the game here takes a restart zone in its turn
    ApplySlots(snap);
    ZoneTurn() = zoneTurn;
    net::FixedVector<const EntityState*, net::kMaxPlayers> settle;
    NoteSeats(snap);
    for (const EntityState& e : snap.entities)
    {
        if (e.type == kEntityPlayer && ApplyPlayer(e))
        {
            settle.push_back(&e);
        }
    }
    ApplyCarsAndPeds(snap);
    for (const EntityState* e : settle)
    {
        SettlePlayerCar(*e);
    }
    ApplyPickups(snap);
    ApplyShots(snap); // after the cars and peds: owners and what a catch-up hits are the server's
    PedLog("applied");
}

// --- A client's view ---

void net::engine::Poses(PoseList& out)
{
    out.clear();
    for (int i = 0; i < PlayerCount(); i++)
    {
        PedPtr ped = InGamePed(i);
        SpritePtr s = ped && !ped->mCar ? CharSprite(ped) : NULL;
        if (s)
        {
            out.push_back(Pose{(uint32_t)(1 + i), s->mXy.x.mValue, s->mXy.y.mValue, s->mZpos.mValue, s->mRotation.rValue});
        }
    }
    ReplicaPoses(out);
}

bool net::engine::PoseOf(const EntityState& e, Pose* out)
{
    if ((e.type == kEntityPlayer && !e.f[kPlayerInCar]) || e.type == kEntityCar || e.type == kEntityPed)
    {
        *out = Pose{e.id, e.f[0], e.f[1], e.f[2], e.f[3]};
        return true;
    }
    return false;
}

namespace
{
// The dead as shown before a reconcile: every corpse's sprite, and each player's place and whether it was wasted
struct ShownDead
{
    SpritePtr mpSprite;
    s16 mId;
    int32_t mX, mY;
};
net::FixedVector<ShownDead, net::engine::kMaxPeds> gShownDead; // peds' sprites
int32_t gShownPlayer[MAX_PLAYERS][2];
bool gShownAlive[MAX_PLAYERS];
// A corpse the reconcile moved glides there this many ticks; further than kGlideFar it jumps
const double kGlideTicks = 10;
const int32_t kGlideFar = 2 << 14;

void GlideFromShown(SpritePtr s, int32_t x, int32_t y)
{
    const int32_t dx = x - s->mXy.x.mValue, dy = y - s->mXy.y.mValue;
    if ((dx || dy) && abs(dx) <= kGlideFar && abs(dy) <= kGlideFar)
    {
        PortInterp::GlideFrom(s, dx / 16384.0f, dy / 16384.0f, kGlideTicks);
    }
}
} // namespace

void net::engine::NoteShownDead()
{
    gShownDead.clear();
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        if (SpritePtr s = p->isDead() ? CharSprite(p) : NULL)
        {
            gShownDead.push_back(ShownDead{s, s->mInstanceId, s->mXy.x.mValue, s->mXy.y.mValue});
        }
    }
    for (int i = 0; i < PlayerCount() && i < MAX_PLAYERS; i++)
    {
        PlayerPtr p = GetPlayer(i);
        SpritePtr s = p && p->mInUse && p->mPlayerPed && !p->mWastedOrBusted ? CharSprite(p->mPlayerPed) : NULL;
        gShownAlive[i] = s != NULL;
        gShownPlayer[i][0] = s ? s->mXy.x.mValue : 0;
        gShownPlayer[i][1] = s ? s->mXy.y.mValue : 0;
    }
}

void net::engine::GlideDead()
{
    for (const ShownDead& d : gShownDead)
    {
        if (d.mpSprite->mInstanceId == d.mId)
        {
            GlideFromShown(d.mpSprite, d.mX, d.mY);
        }
    }
    // A player wasted by the reconcile: its corpse from where the player was shown
    for (int i = 0; i < PlayerCount() && i < MAX_PLAYERS; i++)
    {
        PlayerPtr p = GetPlayer(i);
        SpritePtr s = p && gShownAlive[i] && p->mWastedOrBusted && p->mAuxPed ? CharSprite(p->mAuxPed) : NULL;
        if (s)
        {
            GlideFromShown(s, gShownPlayer[i][0], gShownPlayer[i][1]);
        }
    }
    gShownDead.clear();
}

namespace
{
SpritePtr OffsetSprite(uint32_t id)
{
    using namespace net::engine;
    if (IsCarId(id))
    {
        CarPtr car = ReplicaCar(id);
        return car ? car->mCarSprite : NULL;
    }
    PedPtr ped = IsPlayerId(id) ? InGamePed((int)id - 1) : id >= kPedIdBase ? ReplicaPed(id) : NULL;
    return ped && !ped->mCar ? CharSprite(ped) : NULL;
}
} // namespace

bool net::engine::SetDrawnOffset(uint32_t id, int32_t dx, int32_t dy, int32_t drot, float ease)
{
    SpritePtr s = OffsetSprite(id);
    if (s)
    {
        PortInterp::SetOffset(s, dx / 16384.0f, dy / 16384.0f, drot, ease);
    }
    return s != NULL;
}

bool net::engine::DrawnOffset(uint32_t id, int32_t* dx, int32_t* dy, int32_t* drot)
{
    f32 fx = 0, fy = 0;
    s32 rot = 0;
    SpritePtr s = OffsetSprite(id);
    const bool on = s && PortInterp::OffsetOf(s, &fx, &fy, &rot);
    *dx = (int32_t)(fx * 16384.0f);
    *dy = (int32_t)(fy * 16384.0f);
    *drot = rot;
    return on;
}

void net::engine::SetPose(const Pose& pose)
{
    if (pose.id >= kCarIdBase)
    {
        SetReplicaPose(pose);
        return;
    }
    PedPtr ped = InGamePed((int)pose.id - 1);
    if (ped && !ped->mCar && !AtCarDoor(ped) && PhaseOf(ped) != kPhaseDoor && !ped->isDead())
    {
        // Thrown, its char follows the throw's object: the object goes the same way
        if (SpritePtr s = CharSprite(ped))
        {
            MoveThrow(ped, pose.x - s->mXy.x.mValue, pose.y - s->mXy.y.mValue);
        }
        MovePed(ped, Raw(pose.x), Raw(pose.y), Raw(pose.z), Angle(pose.rot));
    }
}
