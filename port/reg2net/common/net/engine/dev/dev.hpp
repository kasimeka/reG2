// port/net engine dev (port/docs/netcode.md, "Checks"): the engine's checks, logs and test cheats, for port/net/dev and the
// session's logs. Each is off unless its GTA2_NET_* switch is set (Debug()), or called by a test hook only.
#pragma once
#include "../engine.hpp"
#include <string>
#include "reg2client/game.hpp"
using namespace reg2client;


namespace net
{
namespace engine
{
// The debug switches (GTA2_NET_*), read once (checks.cpp)
struct DebugFlags
{
    bool carDiff, selfLog, animLog, soundLog, checkGrid, pickupLog, checkStale;
};
const DebugFlags& Debug();
bool DebugGridOk(const char* where, CarPtr car); // GTA2_NET_CHECKGRID: the collision grid has no freed sprites
void DebugCarDiff(CarPtr car, const EntityState& e, uint32_t tick); // GTA2_NET_CARDIFF: the physics members that differ (cars.cpp)
void DebugDrawMarker(CameraPtr cam); // GTA2_NET_MARKER's square, over the frame (overlay.cpp)
// GTA2_NET_CHECKGRID around a change of <car>: the grid checked before it ("before <what>") and, when sound then, after
class GridCheck
{
  public:
    GridCheck(const char* what, CarPtr car) :
        mWhat(what), mCar(car), mOk(Debug().checkGrid && DebugGridOk(("before " + std::string(what)).c_str(), car))
    {
    }
    ~GridCheck()
    {
        if (mOk)
        {
            DebugGridOk(("after " + std::string(mWhat)).c_str(), mCar);
        }
    }

  private:
    const char* mWhat;
    CarPtr mCar;
    bool mOk;
};

// Test cheats (test_hooks.cpp)
// The game's own death for a player, credited to another (-1: nobody); a server's frags follow from it
void DebugKill(int victim, int killer);
void DebugArm(int player, int weapon, int ammo); // Player::AddWeaponWithAmmo
void DebugFire(int player); // the player's ped set on fire (Ped::SetOnFire)
// On foot, the player's ped drowned (Char::DrownPed, 0) or electrocuted (1); seated in a car beside it (2), pulled out of the
// car it sits in (3, StartPulledOut), jacking another player seated in a car beside it, from where that one stood (4),
// its car moved into mp1's water to sink (5);
// 10 + 0..4: the nearest ambient ped on foot drowned, electrocuted, knocked down, thrown by a blast at its feet, or killed
void DebugPhase(int player, int what);
// GTA2_NET_TESTLOCALPHASE=<tick>:<what>[,...] on a client, before each run of that tick (live and resimulated): its own
// player drowned (0), electrocuted (1) or knocked down (2), which the server never has; the nearest ambient ped killed (3)
void DebugLocalPhase();
// That many ambient peds nearest the player, at least that many blocks from it, set on fire: their corpses call the ambulance
void DebugPatients(int player, int count, int fromBlocks);
void DebugBlast(int player, int tenths); // an explosion (a grenade's) that far east of the player
void DebugShot(int player, int model); // a rocket, grenade or molotov (objects::) thrown east from beside the player
// GTA2_NET_TESTGHOSTSHOT=<tick> on a client, before each run of that tick: a rocket beside its player the server never fires
void DebugGhostShot();
uint32_t DebugShotSkew(); // GTA2_NET_SHOTSKEW=1 on a client: what its keys are xored with, none of the server's then
void DebugStreak(int player); // a kill streak's bonus (PlayerScoreTracker::Service: 20 kills in a row)
void DebugWanted(int player, int points); // at least that many wanted points (Ped::mWantedPoints)
void DebugPowerUp(int player, int powerUp); // Player::CollectPowerUp (power_up_indices, e.g. 12 instant gang)
void DebugCar(int player, int model); // a car beside the player (GTA2_NET_TESTCAR)
// The player at the wheel of a train (GTA2_NET_TESTTRAIN), as ForceIntoCar puts it; train + 10: that train into reverse
void DebugTrain(int player, int train);

// Logs and checks (checks.cpp; the comparison and divergence checks and the dumps: compare.cpp)
void GangLog(bool server); // GTA2_NET_GANGLOG
void InstallSpriteCheck(); // GTA2_NET_CHECKGRID: a sprite moved off the map is reported (gPortSpriteMovedHook)
void StackLog(bool server); // GTA2_NET_STACKLOG: two cars in one place (under 0.4 blocks apart in x and y), once per pair
void TrainLog(bool server); // GTA2_NET_TRAINLOG: every train's place and state at every 150th tick of the game's cycle
void FireLog(bool server); // GTA2_NET_FIRELOG: every fire (cars', loose, peds on fire) at every 30th tick of the game's cycle
void PoseLog(bool server); // GTA2_NET_POSELOG: every tick, each player on foot: its fire held (Ped::mBf21C.bAttacking), weapon, moving
// GTA2_NET_THROWLOG: every tick, the players thrown, down, dead or on fire, and new explosions; snap: the newest
// snapshot applied (a client), each player line ends with it
void ThrowLog(bool server, uint32_t snap);
void DriveLog(bool server); // GTA2_NET_HITLOG: every tick, each player in a car: its place
void ShotLog(bool server); // GTA2_NET_SHOTLOG: every tick, the rockets, grenades, molotovs and blasts by key (shots.cpp)
// GTA2_NET_PEDLOG=<player>: the peds within 12 blocks of that player, their states and phase; end "server", "client" (a live
// tick) or "applied" (a snapshot's tick, as its apply left them)
void PedLog(const char* end);
// GTA2_NET_CARDIFF: where this game's prediction of the local player's car differs from the snapshot's (call after
// restoring the snapshot's tick, before applying it)
void DebugOwnCarDiff(const Snapshot& snap);
// GTA2_NET_COMPARE (the comparison check): the game restored to the snapshot's tick, its fields against the snapshot's,
// tallied; printed (the fields that differ most) and cleared by PrintPredictionStats
void ComparePrediction(const Snapshot& snap);
void PrintPredictionStats(uint32_t frame);
// The divergence check: the server's state at a tick against this game's after age ticks on its own (0: just applied)
void CompareDivergence(const Snapshot& snap, uint32_t age);
void PrintDivergence();
// GTA2_NET_DUMPPEDS=<file>[:<from>:<to>]: every ped's Ped, Char and Sprite as bytes, by the server's ids, at a tick
// (port/net/scripts/ped_diff.py compares a server's dump with a client's)
void DumpPeds(uint32_t tick, bool server);
// GTA2_NET_RANDLOG=<file>:<from>:<to>: each rand() draw's caller (an offset in the program) and owner flag at those ticks (the game's
// cycle), from when StartRandLog is called (a client with GTA2_NET_COMPARE: from its first comparison); port/net/scripts/rand_diff.py compares two
void StartRandLog();
// GTA2_NET_SFXLOG: the samples the mixer starts printed; on a server, its listener at slot <value>'s camera (every tick)
void InstallSfxLog(bool server);
void DebugSoundChannels(uint32_t frame); // GTA2_NET_SOUNDLOG: the sound's playing channels, printed when they change
void DebugAnimLog(uint32_t frame); // GTA2_NET_ANIMLOG: the other players' inputs, states and walking animation, every third frame
void DebugSelfLog(uint32_t frame); // GTA2_NET_SELFLOG: the local player around a death (position, states, the death fields)
// GTA2_NET_DEATHLOG: each frame, the other players around a death (their ped and corpse clone), and the drawn jump from the
// ped to its corpse; on a server each tick, every player
void DebugDeathLog(bool server);
std::string DebugPlayerCar(int player, const Snapshot& snap); // for the logs: its car states here and in the snapshot
bool DebugCheckPlayerCars(const char* where); // every in-game player's car is a live car; prints the first time not
// GTA2_NET_CHECKGRID: every ped driving a car is its driver and leaves it through it; each one wrong printed when it goes wrong
void DebugCheckDrivers(const char* where, uint32_t snapTick);
// GTA2_NET_CHECKGRID: the weapon pool's lists don't loop or share a weapon, and no ped holds a weapon it would free wrongly
void DebugCheckWeapons(const char* where, uint32_t snapTick);
// GTA2_NET_CHECKGRID: every tank, fire truck and gun jeep has its roof turret (Car::HandleRoofTurretRotation needs it)
void DebugCheckTurrets(const char* where, uint32_t snapTick);
// GTA2_NET_CHECKGRID: every collision grid row a sorted list of cells and links from their pools
void DebugCheckGridLists(const char* where, uint32_t snapTick);
// GTA2_NET_CHECKSTALE: no sprite grid links a freed sprite (id 0); each one printed with where its sprite was freed
void DebugCheckStaleLinks(const char* where, uint32_t snapTick);
// GTA2_NET_CHECKGRID: every player alive on foot is drawn: not as a body waiting to respawn, not invisible without the
// power-up, not inside a block (under its top); each one printed when it goes wrong
void DebugCheckShown(const char* where);
void DebugOnCrash(); // from the crash handler (port/compat/src/main.cpp): the local player's ped, car and camera
void DebugSetFrame(uint32_t frame); // the client's frame, for the debug checks' messages
// GTA2_NET_MARKER: a square drawn where the newest snapshot has the local player (raw Fix16), over the frame
void SetServerMarker(int32_t x, int32_t y, int32_t z);
} // namespace engine
} // namespace net
