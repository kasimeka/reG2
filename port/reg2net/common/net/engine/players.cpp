// port/net (port/docs/netcode.md, "Entities"): the players as snapshot entities,
// and the server's put into a client's game: health, deaths, weapons, power-ups, its car, its place.
#include "internal.hpp"
#include "world.hpp"
#include "../core/protocol.hpp"
#include "dev/dev.hpp"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <algorithm>
#include <vector>
#include "reg2client/rand/owner.hpp"
#include "reg2client/hooks.hpp"
#include "reg2client/rand/state.hpp"
#include "reg2client/game.hpp"
using namespace reg2client;


namespace
{
using namespace net::engine;
using net::EntityState;
using net::Snapshot;

// The server's death counts per player, one more each time Player::mWastedOrBusted turns on: the round's
// (the results; a new round starts them again) and the game's, which only counts up (what a client carries out)
uint8_t gDeaths[MAX_PLAYERS];
uint8_t gDeathEvents[MAX_PLAYERS];
uint8_t gKiller[MAX_PLAYERS];
bool gWasDead[MAX_PLAYERS];
bool gDyingThere[MAX_PLAYERS]; // the newest snapshot's health is 0: dying (as it gets up, if lying) or dead there
// A client's: the deaths it has carried out, by the server's game count, and whether it has seen the player yet (it
// takes the count as it finds it the first time: a joiner doesn't carry out the deaths before it came), in the
// rollback set
// The ambient peds its own simulation killed, shown dead until the server's death (KillNow): their id and the game's cycle
const int kShownDeaths = 32;
struct ShownDeath
{
    uint32_t mPedId;
    uint32_t mCycle;
};
struct
{
    uint8_t mDone[MAX_PLAYERS];
    bool mKnown[MAX_PLAYERS];
    bool mHeld[MAX_PLAYERS]; // a death of this game's own held (ClientPedMayDie) since the last snapshot
    ShownDeath mShown[kShownDeaths];
} gNetDeaths;

ShownDeath* FindShownDeath(PedPtr ped)
{
    for (ShownDeath& d : gNetDeaths.mShown)
    {
        if (d.mPedId && d.mPedId == ped->mId)
        {
            return &d;
        }
    }
    return NULL;
}

// Dead to the eye as Ped::Kill makes it (its state, cry, corpse's sprite layer, blood); its corpse, dropped weapon, score
// and the AI's reactions wait for KillNow
void ShowDeath(PedPtr ped)
{
    CharPtr c = ped->mGameObject;
    if (ped->mBf21C.bOnFire)
    {
        c->mAnimationState = Char_Anim_state::Charred_Corpse_21;
        ped->PutOutFire();
    }
    ped->SetObjective2(objectives_enum::no_obj_0);
    if (ped->mPedState2 == ped_state_2::lying_on_floor_22)
    {
        ped->mPedState1 = ped_state_1::dead_9;
        ped->mPedState2 = ped_state_2::ped2_dead_15;
    }
    else
    {
        ped->ChangeNextPedState1(ped_state_1::dead_9);
        ped->ChangeNextPedState2(ped_state_2::ped2_dead_15);
    }
    ped->SetVoiceEventIfNotOnFire(4);
    ped->mHealth = ped->mHealth > 0 ? ped->mHealth : 1;
    ped->SetStateInitPending();
    c->SetSpriteNum(6);
    if (bDo_blood && c->mAnimationState != Char_Anim_state::Electrocuted_17)
    {
        gParticle_8->SpawnBlood(ped->mCam.x, ped->mCam.y, ped->mCam.z);
    }
    ShownDeath* slot = FindShownDeath(ped);
    for (ShownDeath& d : gNetDeaths.mShown)
    {
        if (!slot || (slot->mPedId != ped->mId && slot->mPedId && (!d.mPedId || (int32_t)(d.mCycle - slot->mCycle) < 0)))
        {
            slot = &d; // its own, a free one, else the oldest
        }
    }
    slot->mPedId = ped->mId;
    slot->mCycle = gpRng->get_cur_rng();
}

// The kill cam: after the original's 70 ticks on its corpse, a player killed by another sees its killer this long
// before it respawns. The killer's slot + 1 (0: none) per player, set as it is wasted, in the rollback set
const int kKillCamTicks = 90;
const float kKillCamCutBlocks = 6.0f;
uint8_t gKillCamKiller[MAX_PLAYERS];

// The scoring bonuses (gPortScoreBonusHook): a server counts each player's and sends the last one's voice line, a client
// shows its own player's once each, as the server has them (-1: the count not seen yet, none shown for it)
uint8_t gBonusCount[MAX_PLAYERS];
uint8_t gBonusVoice[MAX_PLAYERS];
int gBonusSeen = -1;
const int kBonusVoices = 12;
const char* const kBonusText[kBonusVoices] = {NULL, "fly_car", "stl_all", "dst_all", "excutin", "gencide", "copkill", "carjaka",
                                              "elvis_d", "accurcy", "wrngway", "em_dest"}; // by voice_line

// The server's bonus for our player: its message over the frame (the HUD's message line is rolled back), and its voice
void ShowBonus(int voice)
{
    const wchar_t* text = voice > 0 && voice < kBonusVoices && gText_0x14 ? gText_0x14->Find(kBonusText[voice]) : NULL;
    std::string line;
    for (int k = 0; text && text[k] && k < 64; k++)
    {
        line += text[k] < 128 ? (char)text[k] : '?';
    }
    if (!line.empty())
    {
        ShowHudMessage(line.c_str());
        gRoot_sound->PlayVoice(voice);
        printf("net: the server's bonus for us: %s (voice %d)\n", line.c_str(), voice);
    }
}

int PlayerIndexOfPed(s32 pedId)
{
    PedPtr killer = pedId ? gPedManager->PedById(pedId) : NULL;
    return killer && killer->mPlayer ? killer->mPlayer->mPlayerIdx : -1;
}

std::string NarrowName(PlayerPtr p)
{
    std::string n;
    for (int k = 0; k < 16 && p->mPlayerName[k]; k++)
    {
        n += (char)p->mPlayerName[k];
    }
    return n;
}

// 4 characters a field
void PackName(PlayerPtr p, net::EntityState& e)
{
    for (int k = 0; k < 16 && p->mPlayerName[k]; k++) // what follows the end is stale memory
    {
        e.f[kPlayerName + k / 4] |= (int32_t)((uint32_t)(p->mPlayerName[k] & 0xFF) << (8 * (k % 4)));
    }
}

// The chat line being typed, as the name: the low byte of each character, 4 a field
void PackChat(PlayerPtr p, net::EntityState& e)
{
    e.f[kPlayerChatting] = p->mIsChatting != 0;
    for (int k = 0; k < 79 && p->mChatText[k]; k++)
    {
        e.f[kPlayerChat + k / 4] |= (int32_t)((uint32_t)(p->mChatText[k] & 0xFF) << (8 * (k % 4)));
    }
}

void UnpackChat(PlayerPtr p, const net::EntityState& e)
{
    s16 text[79];
    int n = 0;
    for (; n < 78; n++)
    {
        text[n] = (s16)(((uint32_t)e.f[kPlayerChat + n / 4] >> (8 * (n % 4))) & 0xFF);
        if (!text[n])
        {
            break;
        }
    }
    text[n] = 0;
    const bool chatting = e.f[kPlayerChatting] != 0;
    if (chatting && (n != p->mChatTextIdx || memcmp(text, p->mChatText, (n + 1) * sizeof(s16))))
    {
        std::string line;
        for (int k = 0; k < n; k++)
        {
            line += (char)text[k];
        }
        printf("net: chat, %s: %s\n", net::Printable(NarrowName(p)).c_str(), net::Printable(line).c_str()); // the log's copy of the line as typed
    }
    p->mIsChatting = (char_type)chatting;
    memcpy(p->mChatText, text, (n + 1) * sizeof(s16));
    p->mChatTextIdx = n;
}

std::string UnpackName(const net::EntityState& e)
{
    char name[17] = {};
    for (int k = 0; k < 16; k++)
    {
        name[k] = (char)(((uint32_t)e.f[kPlayerName + k / 4] >> (8 * (k % 4))) & 0xFF);
    }
    return name;
}

void CountDeath(int i, PlayerPtr p, PedPtr ped)
{
    if (i >= MAX_PLAYERS)
    {
        return;
    }
    const bool dead = p->mWastedOrBusted != 0;
    if (dead && !gWasDead[i])
    {
        gDeaths[i]++;
        gDeathEvents[i]++;
        PedPtr killer = ped->mKillerId ? gPedManager->PedById(ped->mKillerId) : NULL;
        gKiller[i] = killer && killer->IsLawEnforcement() ? kKillerLaw : (uint8_t)(PlayerIndexOfPed(ped->mKillerId) + 1);
    }
    gWasDead[i] = dead;
}

// Weapons and ammo are the server's
void ApplyWeapons(PlayerPtr p, const net::EntityState& e)
{
    // A car weapon is its car's (WeaponManager::find): one the server's player has and this game's car lacks (the crate
    // was collected there) is added as collecting it does, else this game never fires it
    PedPtr ped = p->mPlayerPed;
    CarPtr car = ped ? ped->mCar : NULL;
    for (int w = weapon_type::car_bomb; car && car->mDriver == ped && w < kPlayerWeapons; w++)
    {
        if (e.f[kPlayerAmmo0 + w] && !p->mWeapons[w] && !gWeapon_8->find(car, w))
        {
            gWeapon_8->add_car_weapon(w, 1, car);
        }
    }
    // Fists (0), or only a weapon this game has made for the player (a new map's game: not yet, and the HUD reads it,
    // Hud_PlayerStats::DrawPlayerStats)
    if (e.f[kPlayerWeapon] == 0 || (e.f[kPlayerWeapon] >= 1 && e.f[kPlayerWeapon] <= kPlayerWeapons && p->mWeapons[e.f[kPlayerWeapon] - 1]))
    {
        p->mCurrWeaponIdx = (s16)(e.f[kPlayerWeapon] - 1);
    }
    for (int w = 0; w < kPlayerWeapons; w++)
    {
        if (p->mWeapons[w])
        {
            p->mWeapons[w]->mAmmo = (u16)e.f[kPlayerAmmo0 + w];
        }
    }
}

// Power-ups too (one collected here in a prediction the server didn't have ends here), with what they switch on the
// ped (Player::CollectPowerUp, tick_down_powerups)
void ApplyPowerUps(PlayerPtr p, PedPtr ped, const net::EntityState& e)
{
    for (int k = 0; k < kPowerUps; k++)
    {
        const u16 now = (u16)e.f[kPlayerPowerUp + k];
        if (!p->mPowerUpTimers[k] != !now)
        {
            if (k == power_up_indices::Electrofingers_9)
            {
                now ? ped->SetElectrofingers() : ped->ClearElectrofingers();
            }
            else if (k == power_up_indices::Invisibility_11)
            {
                now ? ped->SetInvisible() : ped->SetVisible();
            }
            else if (k == power_up_indices::Invulnerability_6)
            {
                now ? ped->SetInvulnerable() : ped->ClearInvulnerable();
            }
        }
        p->mPowerUpTimers[k] = now;
    }
}

// The HUD's notice of a death the server had, as Ped::UpdateStatsForKiller gives it there: by a player, or else
// a suicide, but none for the police's (a client's own notices are off, gPortServerKillNotices)
void AnnounceServerKill(PlayerPtr victim, int killer)
{
    if (killer == kKillerLaw)
    {
        return;
    }
    PlayerPtr by = killer ? GetPlayer(killer - 1) : NULL;
    gPortServerKillNotices = false;
    gHud_2B00->mMpMessage.AnnounceKill(by ? by : victim, victim);
    gPortServerKillNotices = true;
}

// A death the server had and this game hasn't carried out: the game's own death, credited to the killer, where this
// game has the ped (the server has already respawned it: the next snapshot brings it there). True: carried out now
bool CarryOutDeath(int i, PlayerPtr p, PedPtr ped, const net::EntityState& e)
{
    if (i >= MAX_PLAYERS)
    {
        return false;
    }
    const uint8_t events = (uint8_t)e.f[kPlayerDeathEvents];
    if (!gNetDeaths.mKnown[i])
    {
        gNetDeaths.mKnown[i] = true;
        gNetDeaths.mDone[i] = events;
        return false;
    }
    if (events == gNetDeaths.mDone[i])
    {
        return false;
    }
    gNetDeaths.mDone[i] = events;
    AnnounceServerKill(p, e.f[kPlayerKiller]);
    if (ped->isDead() || p->mWastedOrBusted)
    {
        return false;
    }
    if (ped->mCar)
    {
        // Out of the car first, the way leaving one ends: the game kills a player at the wheel only with its car (and
        // clears the driver then); killed in its seat, the car kept the respawned ped as its driver, and a ped pulling
        // that "driver" out gave it a second char (left in the collision grid)
        ForceOutOfCar(ped, Raw(e.f[kPlayerX]), Raw(e.f[kPlayerY]), Raw(e.f[kPlayerZ]), Angle(e.f[kPlayerRot]));
    }
    // The snapshot's turn is past the server's respawn of it: the one this death makes here takes the server's zone
    ZoneTurnBack();
    KillCredited(ped, e.f[kPlayerKiller] == kKillerLaw ? -1 : e.f[kPlayerKiller] - 1);
    return true;
}

// The car it is going to get into, as the server has it, while it is still on its way (not at the door yet): in a jam
// the nearest car in front (CarManager::GetNearestFrontVehicle) can be another one here
void RetargetEntering(PedPtr ped, CarPtr serverTarget, const net::EntityState& e)
{
    if (serverTarget && serverTarget->mCarSprite && !ped->mCar && !ped->isDead() && !(e.f[kPlayerState] & kPlayerDead) &&
        ped->get_objective() == objectives_enum::enter_car_as_driver_35 && ped->mTargetObjectiveCar != serverTarget &&
        ped->mPedState1 != ped_state_1::entering_car_3)
    {
        StartEntering(ped, serverTarget);
    }
}

// In the server's car, or on foot as the server has it: predicted by this game's own input, put right here when both
// sides have settled (neither halfway into or out of a car, nobody dead) and not counting down to its respawn here
// (wasted): the ped waits at the restart zone in a plain state, and put into the server's car (respawned there
// already) its char went, which the respawn reads (Ped::ResetForPlayerRespawn)
void SettleCar(PlayerPtr p, PedPtr ped, const net::EntityState& e)
{
    const bool settled = !(e.f[kPlayerState] & (kPlayerTransition | kPlayerDead)) && !InCarTransition(ped) && !ped->isDead() &&
                         !p->mWastedOrBusted;
    if (!settled)
    {
        return;
    }
    CarPtr serverCar = RefCar(e.f[kPlayerCar]);
    if (serverCar && ped->mCar != serverCar)
    {
        const GridCheck check("forcing into a car", serverCar);
        ForceIntoCar(ped, serverCar);
    }
    else if (!e.f[kPlayerCar] && ped->mCar)
    {
        CarPtr was = ped->mCar;
        const GridCheck check("forcing out of a car", was);
        ForceOutOfCar(ped, Raw(e.f[kPlayerX]), Raw(e.f[kPlayerY]), Raw(e.f[kPlayerZ]), Angle(e.f[kPlayerRot]));
    }
}

// Its place: its car's, or its own on foot. True: a jump (its first snapshot, a respawn), which the camera follows at
// once instead of panning across the map, as PutInGame and the game's respawn place it: the server's is there too
bool MovePlayer(PedPtr ped, const net::EntityState& e)
{
    const Fix16 x = Raw(e.f[kPlayerX]), y = Raw(e.f[kPlayerY]), z = Raw(e.f[kPlayerZ]);
    const Ang16 rot = Angle(e.f[kPlayerRot]);
    const GridCheck check("moving a player", ped->mCar);
    SpritePtr was = PedSprite(ped);
    const bool jump = was && (abs(was->mXy.x.mValue - x.mValue) > (8 << 14) || abs(was->mXy.y.mValue - y.mValue) > (8 << 14));
    if (ped->mCar)
    {
        // A train's carriage is where its train puts it (trains.cpp): moved to a player the server has elsewhere, its
        // lead would leave the rails
        if (!ped->mCar->IsTrainModel())
        {
            MoveCar(ped->mCar, x, y, z, rot);
        }
    }
    else
    {
        MovePed(ped, x, y, z, rot);
    }
    return jump;
}

// The server's player on its way into or out of a car and this game's not: another player's key press came before
// the ticks this game resimulates, so its ped stood by the car until the server had it inside. Started here from the
// server's position, as the key starts it (Player::HandleControls)
void StartTransition(PlayerPtr p, PedPtr ped, CarPtr serverTarget, const net::EntityState& e)
{
    if ((e.f[kPlayerState] & (kPlayerTransition | kPlayerDead)) != kPlayerTransition || InCarTransition(ped) || ped->isDead() ||
        p->mWastedOrBusted)
    {
        return;
    }
    CarPtr car = ped->mCar;
    if (!car && serverTarget && serverTarget->mCarSprite && !(e.f[kPlayerState] & kPlayerLeaving) && ped->mGameObject)
    {
        StartEntering(ped, serverTarget);
    }
    else if (car && (e.f[kPlayerState] & kPlayerLeaving) && RefCar(e.f[kPlayerCar]) == car && car->CanExitCar())
    {
        StartLeaving(ped);
    }
}
// Leaving a car here while the server's is on foot and not leaving (its leave cut short there): over here too
void EndLeaving(PedPtr ped, const net::EntityState& e)
{
    if (e.f[kPlayerInCar] || (e.f[kPlayerState] & (kPlayerLeaving | kPlayerDead)) || ped->isDead() || !LeavingCar(ped))
    {
        return;
    }
    if (ped->mCar)
    {
        ForceOutOfCar(ped, Raw(e.f[kPlayerX]), Raw(e.f[kPlayerY]), Raw(e.f[kPlayerZ]), Angle(e.f[kPlayerRot]));
        return;
    }
    if (ped->mGameObject)
    {
        ped->SetObjective(objectives_enum::no_obj_0, 9999);
        ped->SetObjective2(objectives_enum::no_obj_0);
        CancelPhase(ped);
    }
}

// The cars the snapshot's players sit in (NoteSeats)
net::FixedVector<CarPtr, net::kMaxPlayers> gSeatsThere;

// At the door of a car another player sits in there, this game's jack (its pull predicted or not) the server's isn't
// getting into any more: called off, the victim put back in its seat by its own SettleCar
void CancelJack(PedPtr ped, const net::EntityState& e)
{
    CharPtr c = ped->mGameObject;
    CarPtr car = c ? c->mTargetCar : NULL;
    if ((e.f[kPlayerState] & (kPlayerTransition | kPlayerDead)) || ped->mCar || !car || ped->isDead() ||
        (c->mAnimationState != Char_Anim_state::Entering_Car_6 && c->mAnimationState != Char_Anim_state::Carjacking_9) ||
        RefCar(e.f[kPlayerCar]) == car || std::find(gSeatsThere.begin(), gSeatsThere.end(), car) == gSeatsThere.end())
    {
        return;
    }
    ped->SetObjective(objectives_enum::no_obj_0, 9999);
    ped->SetObjective2(objectives_enum::no_obj_0);
    CancelPhase(ped);
}
} // namespace

void net::engine::CapturePlayer(int i, Snapshot& out)
{
    PlayerPtr p = GetPlayer(i);
    PedPtr ped = InGamePed(i); // slots out of the game aren't sent
    SpritePtr s = ped ? PedSprite(ped) : NULL;
    if (!s)
    {
        return;
    }
    EntityState e = Entity(1 + i, kEntityPlayer);
    PutPosition(e, s);
    e.f[kPlayerInCar] = ped->mCar != NULL;
    // The controls the tick ran with (winmain.cpp's Net_Set_Local_Player_Inputs takes them from here; the
    // player's own copy, Player::mInputs, is zeroed once used): what clients predict this player with
    e.f[kPlayerButtons] = (int32_t)(PrevNetInputs().mInputs[i].mInputs & 0x3FFFFF);
    e.f[kPlayerHealth] = ped->mHealth;
    CountDeath(i, p, ped);
    e.f[kPlayerDeaths] = i < MAX_PLAYERS ? gDeaths[i] : 0;
    e.f[kPlayerDeathEvents] = i < MAX_PLAYERS ? gDeathEvents[i] : 0;
    e.f[kPlayerBonus] = i < MAX_PLAYERS ? gBonusCount[i] << 4 | gBonusVoice[i] : 0;
    e.f[kPlayerKiller] = i < MAX_PLAYERS ? gKiller[i] : 0;
    e.f[kPlayerWeapon] = p->mCurrWeaponIdx + 1;
    e.f[kPlayerFrags] = gGameSession->mFragsList[i];
    e.f[kPlayerPoints] = gGameSession->mPointsList[i];
    for (int w = 0; w < kPlayerWeapons; w++)
    {
        e.f[kPlayerAmmo0 + w] = p->mWeapons[w] ? p->mWeapons[w]->mAmmo : 0;
    }
    e.f[kPlayerCar] = CarRef(ped->mCar);
    e.f[kPlayerState] = (InCarTransition(ped) ? kPlayerTransition : 0) | (ped->isDead() ? kPlayerDead : 0) | (LeavingCar(ped) ? kPlayerLeaving : 0) |
                         (ped->mBf21C.bOnFire ? kPlayerOnFire : 0);
    e.f[kPlayerTarget] = ped->get_objective() == objectives_enum::enter_car_as_driver_35 ? CarRef(ped->mTargetObjectiveCar) : 0;
    PackName(p, e);
    PackChat(p, e);
    e.f[kPlayerWanted] = ped->mWantedPoints;
    e.f[kPlayerMoney] = p->mScores.mMoney.mValue;
    e.f[kPlayerMultiplier] = p->mMultipliers.mValue;
    for (int k = 0; k < kPowerUps; k++)
    {
        e.f[kPlayerPowerUp + k] = p->mPowerUpTimers[k];
    }
    e.f[kPlayerInvulnerable] = ped->mInvulnerability;
    WeaponPtr weapon = p->GetCurrPlayerWeapon();
    e.f[kPlayerReload] = weapon ? weapon->mReloadTimer : 0;
    CapturePhases(ped, e, kPlayerPhase);
    out.entities.push_back(e);
}

void net::engine::ApplySlots(const Snapshot& snap)
{
    // The slots the server has in the game, and only those (a join or a leave on the server: the same here)
    bool sent[MAX_PLAYERS] = {};
    for (const EntityState& e : snap.entities)
    {
        if (e.type == kEntityPlayer && e.id >= 1 && e.id <= MAX_PLAYERS)
        {
            sent[e.id - 1] = true;
            if (!SlotInGame((int)e.id - 1))
            {
                PutInGame((int)e.id - 1, false); // its place and score follow from the snapshot
            }
        }
    }
    for (int i = 0; i < PlayerCount() && i < MAX_PLAYERS; i++)
    {
        if (!sent[i] && SlotInGame(i))
        {
            TakeOutOfGame(i);
        }
    }
}

void net::engine::NoteSeats(const Snapshot& snap)
{
    gSeatsThere.clear();
    for (const EntityState& e : snap.entities)
    {
        CarPtr car = e.type == kEntityPlayer && e.f[kPlayerInCar] ? RefCar(e.f[kPlayerCar]) : NULL;
        if (car)
        {
            gSeatsThere.push_back(car);
        }
    }
}

// Again once the snapshot's cars are here (ApplyCarsAndPeds): a car new to this game wasn't when its player was applied
void net::engine::SettlePlayerCar(const EntityState& e)
{
    PlayerPtr p = GetPlayer((int)e.id - 1);
    if (p && p->mPlayerPed)
    {
        SettleCar(p, p->mPlayerPed, e);
    }
}

bool net::engine::ApplyPlayer(const EntityState& e)
{
    const int i = (int)e.id - 1;
    PlayerPtr p = GetPlayer(i);
    PedPtr ped = p ? p->mPlayerPed : NULL;
    if (!ped)
    {
        return false;
    }
    const std::string name = UnpackName(e);
    if (!name.empty() && NarrowName(p) != name)
    {
        SetPlayerName(i, name.c_str());
    }
    ApplyWeapons(p, e);
    ApplyPowerUps(p, ped, e);
    ped->mInvulnerability = (u16)e.f[kPlayerInvulnerable];
    // A guessed fire doesn't use the weapon (ClientPedMayFire): the server's timer keeps another player's shots on its ticks
    if (WeaponPtr weapon = p->GetCurrPlayerWeapon())
    {
        weapon->mReloadTimer = (u8)e.f[kPlayerReload];
    }
    ApplyFire(ped, (e.f[kPlayerState] & kPlayerOnFire) != 0);
    // Its wanted points, the server's: the HUD's cop heads, and the cops' AI here, which gave up the chase at 0 stars
    ped->mWantedPoints = (s16)e.f[kPlayerWanted];
    if (i != LocalPlayer())
    {
        UnpackChat(p, e); // the others' typing; ours is this game's (TakeLocalChat, PutLocalChat)
    }
    else
    {
        // Only a newer count: snapshots can come out of order
        const int count = e.f[kPlayerBonus] >> 4;
        const uint8_t ahead = (uint8_t)(count - gBonusSeen);
        if (gBonusSeen < 0 || (ahead && ahead < 128))
        {
            if (gBonusSeen >= 0)
            {
                ShowBonus(e.f[kPlayerBonus] & 15);
            }
            gBonusSeen = count;
        }
    }
    gDyingThere[i] = e.f[kPlayerHealth] <= 0;
    gNetDeaths.mHeld[i] = false;
    // First: a death carried out on a thrown ped takes at its landing, as the server's
    ApplyPhases(ped, e, kPlayerPhase, (e.f[kPlayerState] & kPlayerDead) != 0, e.f[kPlayerInCar] ? RefCar(e.f[kPlayerCar]) : NULL);
    if (CarryOutDeath(i, p, ped, e))
    {
        return false;
    }
    if (!ped->isDead())
    {
        // At least 1: a death here comes from the server's death count (above), whole; the health the server's dying
        // ped has (0) started a death of this game's own, undone by the next restore (a flicker of dying and living)
        ped->set_health((s16)(e.f[kPlayerHealth] > 0 ? e.f[kPlayerHealth] : 1));
    }
    EndLeaving(ped, e);
    CancelJack(ped, e);
    CarPtr serverTarget = RefCar(e.f[kPlayerTarget]);
    RetargetEntering(ped, serverTarget, e);
    SettleCar(p, ped, e);
    // Pulled out here ahead of the server's jack: where the pull put it, not in the seat the server's still has
    const bool pulledAhead = !ped->mCar && e.f[kPlayerInCar] && PhaseOf(ped) != kPhaseNone;
    const bool jump = !pulledAhead && MovePlayer(ped, e);
    StartTransition(p, ped, serverTarget, e);
    if (jump)
    {
        SnapCamera(p);
    }
    return true;
}

void net::engine::ApplyScores(const Snapshot& snap)
{
    for (const EntityState& e : snap.entities)
    {
        const int i = (int)e.id - 1;
        if (e.type == kEntityPlayer && i >= 0 && i < MAX_PLAYERS)
        {
            gGameSession->mFragsList[i] = (s16)e.f[kPlayerFrags];
            gGameSession->mPointsList[i] = e.f[kPlayerPoints];
            if (PlayerPtr p = GetPlayer(i)) // the HUD's money, frags and multiplier: the server's, as the scores
            {
                p->mScores.SetMoney(e.f[kPlayerMoney]);
                p->mScores.mMultiplayerFrags.SetValueClamped(e.f[kPlayerFrags]); // the HUD's own copy
                p->mMultipliers.SetValueClamped(e.f[kPlayerMultiplier]);
            }
        }
    }
}

void net::engine::NetDeaths_Memory(unsigned char** ppAddr, size_t* pSize)
{
    *ppAddr = (unsigned char*)&gNetDeaths;
    *pSize = sizeof(gNetDeaths);
}

void net::engine::KillCredited(PedPtr ped, int killerSlot)
{
    PlayerPtr killer = GetPlayer(killerSlot);
    ped->mKillerId = killer && killer->mPlayerPed ? killer->mPlayerPed->mId : 0;
    ped->mInvulnerability = 0;
    KillNow(ped);
}

namespace
{
bool gServerDeath; // in KillNow
} // namespace

int net::engine::gDeathsHeld;

int net::engine::ShownDeathAge(PedPtr ped)
{
    const ShownDeath* d = ped->isDead() ? FindShownDeath(ped) : NULL;
    const int32_t age = d ? (int32_t)(gpRng->get_cur_rng() - d->mCycle) : -1;
    return d && age < 0 ? 0 : age;
}

void net::engine::ForgetShownDeath(PedPtr ped)
{
    if (ShownDeath* d = FindShownDeath(ped))
    {
        d->mPedId = 0;
    }
}

void net::engine::KillNow(PedPtr ped)
{
    // Electrocuted or sinking to its death, it ends as the game ends them (Char::UpdateImmobilized): a charred corpse, a
    // sunk one, neither dropping its weapon
    CharPtr c = ped->mGameObject;
    const int32_t phase = PhaseOf(ped);
    if (phase == kPhaseShocked || phase == kPhaseSinking)
    {
        ped->mBf224.bDropsWeaponOnDeath = false;
    }
    if (phase == kPhaseShocked)
    {
        ped->mPedState1 = ped_state_1::walking_0;
        ped->mPedState2 = ped_state_2::ped2_walking_0;
        if (ped->mPlayer)
        {
            gRoot_sound->PlayVoice(voice_line::shocking_25);
            ped->mPlayer->SetDeathType(4);
        }
    }
    // Shown dead already (ShowDeath): the rest of Ped::Kill, its char's dying, cry and blood as they are
    const bool shown = ShownDeathAge(ped) >= 0;
    ForgetShownDeath(ped);
    const bool initPending = c && c->mStateInitPending;
    const s32 voice = ped->mVoiceEvent;
    const bool blood = bDo_blood;
    if (shown)
    {
        ped->mPedState1 = ped_state_1::walking_0;
        ped->mPedState2 = ped_state_2::ped2_walking_0;
        bDo_blood = false;
    }
    gServerDeath = true;
    ped->Kill();
    gServerDeath = false;
    if (shown && c)
    {
        c->mStateInitPending = initPending;
        ped->mVoiceEvent = voice;
        bDo_blood = blood;
    }
    // Knocked down (a blast threw it), the game keeps the ped's state until it gets up (Ped::ChangeNextPedState1), so
    // the server's death didn't take and the next snapshot carried it out again: its cry, its killer's points. A
    // thrown ped's death takes when it lands: the landing restores the dead_9 Ped::Kill stored
    if (!ped->isDead() && !ThrowOf(ped))
    {
        ped->mPedState1 = ped_state_1::dead_9;
        ped->mPedState2 = ped_state_2::ped2_dead_15;
    }
    if (c && phase == kPhaseShocked)
    {
        c->Set_F8_ped_state_1_433910(ped_state_1::dead_9);
        c->mPedState2 = ped_state_2::ped2_dead_15;
        c->mAnimationState = Char_Anim_state::Charred_Corpse_21;
        c->mCharState = Char_B4_state::Walking_1;
    }
    if (c && c->mSpritePtr && phase == kPhaseSinking)
    {
        c->mSpritePtr->set_z_lazy(Fix16(0));
    }
}

bool net::engine::ClientPedMayDie(PedPtr ped)
{
    if (gServerDeath || ped->mCar || !ped->mGameObject || ped->isDead() || !IsServerPed(ped))
    {
        return true; // in a car, its car's state (an explosion) is the server's; this game's own ped, its own
    }
    gDeathsHeld++;
    // An ambient ped dies to the eye at once, as Ped::Kill takes it (on its feet, or lying)
    if (!ped->mPlayer && !InCarTransition(ped) &&
        (ped->mPedState1 != ped_state_1::immobilized_8 || ped->mPedState2 == ped_state_2::lying_on_floor_22))
    {
        ShowDeath(ped);
        return false;
    }
    // Held: alive, and on its feet knocked down until the server's state says what became of it (getting into or out
    // of a car, it goes on: the door's states are the entering's and leaving's)
    ped->mHealth = ped->mHealth > 0 ? ped->mHealth : 1;
    if (ped->mPlayer && ped->mPlayer->mPlayerIdx < MAX_PLAYERS)
    {
        gNetDeaths.mHeld[ped->mPlayer->mPlayerIdx] = true;
    }
    if (ped->mPedState1 != ped_state_1::immobilized_8 && !InCarTransition(ped))
    {
        ped->ChangeNextPedState1(ped_state_1::immobilized_8);
        ped->ChangeNextPedState2(ped_state_2::lying_on_floor_22);
        ped->SetStateInitPending();
    }
    return false;
}

bool net::engine::ClientCharSolid(CharPtr c)
{
    PlayerPtr p = c->mpPed ? c->mpPed->mPlayer : NULL;
    return !p || p->mPlayerIdx >= MAX_PLAYERS || !gNetDeaths.mHeld[p->mPlayerIdx] || c->mpPed->mCar;
}

namespace
{
uint32_t gFireGuessed; // by player
} // namespace

void net::engine::SetFireGuessed(int player, bool guessed)
{
    const uint32_t bit = player >= 0 && player < 32 ? 1u << player : 0;
    gFireGuessed = guessed ? gFireGuessed | bit : gFireGuessed & ~bit;
}

bool net::engine::ClientPedMayFire(PedPtr ped)
{
    const int i = ped->mPlayer ? ped->mPlayer->mPlayerIdx : -1;
    return i < 0 || i >= 32 || !(gFireGuessed >> i & 1);
}

bool net::engine::InServerDeath()
{
    return gServerDeath;
}

void net::engine::SnapCamera(PlayerPtr p)
{
    p->mGameCamera.UpdateFollowPedCamera(p->mPlayerPed);
    p->mGameCamera.CommitPendingTarget();
    p->mGameCamera.ResetCameraSmoothing();
}

bool net::engine::PlayerOf(const EntityState& e, int* pPlayer, uint32_t* pButtons)
{
    if (e.type != kEntityPlayer)
    {
        return false;
    }
    *pPlayer = (int)e.id - 1;
    *pButtons = (uint32_t)e.f[kPlayerButtons];
    return true;
}

int net::engine::PlayerHealth(const EntityState& e)
{
    // 0 while dead: a player waiting to respawn already has its respawn's 100 (Ped::RespawnPed)
    return e.type == kEntityPlayer && !(e.f[kPlayerState] & kPlayerDead) ? e.f[kPlayerHealth] : 0;
}

bool net::engine::PlayerChat(const EntityState& e, ChatText* pLine)
{
    pLine->Clear();
    if (e.type != kEntityPlayer)
    {
        return false;
    }
    char line[79] = {};
    for (int n = 0; n < 78; n++)
    {
        line[n] = (char)(((uint32_t)e.f[kPlayerChat + n / 4] >> (8 * (n % 4))) & 0xFF);
        if (!line[n])
        {
            break;
        }
    }
    pLine->Set(line);
    return e.f[kPlayerChatting] != 0;
}

int net::engine::PlayerPoints(const EntityState& e)
{
    return e.type == kEntityPlayer ? e.f[kPlayerPoints] : 0;
}

int net::engine::PlayerMoney(const EntityState& e)
{
    return e.type == kEntityPlayer ? e.f[kPlayerMoney] : 0;
}

int net::engine::PlayerFrags(const EntityState& e)
{
    return e.type == kEntityPlayer ? e.f[kPlayerFrags] : 0;
}

uint32_t net::engine::PlayerCarId(const EntityState& e)
{
    return e.type == kEntityPlayer ? CarRefNetId(e.f[kPlayerCar]) : 0;
}

uint32_t net::engine::PlayerDoorCarId(const EntityState& e)
{
    if (e.type != kEntityPlayer)
    {
        return 0;
    }
    const int32_t door = (e.f[kPlayerPhase + kPhase] & 7) == kPhaseDoor ? e.f[kPlayerPhase + kPhaseCar] : 0;
    return CarRefNetId(door ? door : e.f[kPlayerTarget]);
}

int net::engine::PlayerWeapon(const EntityState& e)
{
    return e.type == kEntityPlayer ? e.f[kPlayerWeapon] - 1 : -1;
}

int net::engine::PlayerAmmo(const EntityState& e, int weapon)
{
    return e.type == kEntityPlayer && weapon >= 0 && weapon < kPlayerWeapons ? e.f[kPlayerAmmo0 + weapon] : 0;
}

int net::engine::PlayerDeaths(const EntityState& e)
{
    return e.type == kEntityPlayer ? e.f[kPlayerDeaths] : 0;
}

bool net::engine::PlayerPose(int player, float* pX, float* pY, float* pZ, int* pRot)
{
    PlayerPtr p = GetPlayer(player);
    SpritePtr s = p && p->mPlayerPed ? PedSprite(p->mPlayerPed) : NULL;
    if (!s)
    {
        return false;
    }
    *pX = s->mXy.x.ToFloat();
    *pY = s->mXy.y.ToFloat();
    *pZ = s->mZpos.ToFloat();
    *pRot = s->mRotation.rValue;
    return true;
}

bool net::engine::PlayerPosition(int player, float* pX, float* pY)
{
    float z;
    int rot;
    return PlayerPose(player, pX, pY, &z, &rot);
}

PedPtr net::engine::ViewedPed(PlayerPtr p)
{
    return p->mCameraMode == 2 && p->mAuxPed ? DeathViewPed(p, p->mAuxPed) : p->mPlayerPed;
}

void net::engine::SpawnKit(PlayerPtr p)
{
    p->AddWeaponWithAmmo(weapon_type::smg, 50);
    p->mPowerUpTimers[power_up_indices::Armor_3] = 10; // Player::CollectPowerUp's
}

s32 net::engine::KillCamTicks(PlayerPtr p, PlayerPtr killer)
{
    const bool cam = killer && killer != p && p->get_idx() < MAX_PLAYERS && killer->get_idx() < MAX_PLAYERS;
    if (p->get_idx() < MAX_PLAYERS)
    {
        gKillCamKiller[p->get_idx()] = cam ? (uint8_t)(killer->get_idx() + 1) : 0;
    }
    return kKillCamTicks;
}

// The killer's own view, not its kill cam: its corpse when it died meanwhile
PedPtr net::engine::DeathViewPed(PlayerPtr p, PedPtr auxPed, bool coming)
{
    const int killer = p->get_idx() < MAX_PLAYERS ? gKillCamKiller[p->get_idx()] : 0;
    const bool on = !p->mBusted && p->mWastedOrBusted && (coming || p->mDeathCountdown <= kKillCamTicks);
    PlayerPtr k = killer && on ? GetPlayer(killer - 1) : NULL;
    PedPtr ped = k ? (k->mCameraMode == 2 && k->mAuxPed ? k->mAuxPed : k->mPlayerPed) : NULL;
    return ped && PedSprite(ped) ? ped : auxPed;
}

// In the kill cam, a change of the ped followed (its start, the killer's respawn, a killer gone) cuts to one out of the
// view: the camera's own follow would cross the map slowly, through what no snapshot carries
PedPtr net::engine::DeathCamera(PlayerPtr p, PedPtr auxPed)
{
    PedPtr ped = DeathViewPed(p, auxPed);
    CameraView c = p->mAuxGameCamera;
    const bool killCam = p->mWastedOrBusted && !p->mBusted && p->mDeathCountdown <= kKillCamTicks;
    SpritePtr s = killCam && ped != c.GetFollowedPed() ? PedSprite(ped) : NULL;
    if (s)
    {
        const float dx = s->mXy.x.ToFloat() - c.mCurPos.mX.ToFloat(), dy = s->mXy.y.ToFloat() - c.mCurPos.mY.ToFloat();
        if (dx * dx + dy * dy > kKillCamCutBlocks * kKillCamCutBlocks)
        {
            c.UpdateFollowPedCamera(ped);
            c.CommitPendingTarget();
            c.ResetCameraSmoothing();
        }
    }
    return ped;
}

void net::engine::ForgetKillCams(int slot)
{
    for (int i = 0; i < MAX_PLAYERS; i++)
    {
        gKillCamKiller[i] = i == slot || gKillCamKiller[i] == slot + 1 ? 0 : gKillCamKiller[i];
    }
}

void net::engine::KillCam_Memory(unsigned char** ppAddr, size_t* pSize)
{
    *ppAddr = (unsigned char*)gKillCamKiller;
    *pSize = sizeof(gKillCamKiller);
}

net::engine::Foci net::engine::PlayerFoci(int player)
{
    Foci f;
    PlayerPtr p = GetPlayer(player);
    PedPtr const viewed = p ? ViewedPed(p) : NULL;
    PedPtr const peds[3] = {viewed, viewed && p->mCameraMode == 2 ? DeathViewPed(p, NULL, true) : NULL, p ? p->mPlayerPed : NULL};
    for (int k = 0; k < 3; k++)
    {
        SpritePtr s = peds[k] && (k == 0 || (peds[k] != peds[0] && (k < 2 || peds[k] != peds[1]))) ? PedSprite(peds[k]) : NULL;
        if (s)
        {
            f.x[f.count] = s->mXy.x.ToFloat();
            f.y[f.count] = s->mXy.y.ToFloat();
            f.count++;
        }
    }
    return f;
}

bool net::engine::PlayerWasted(int player)
{
    PlayerPtr p = GetPlayer(player);
    return p && p->mWastedOrBusted;
}

bool net::engine::PlayerInCar(int player)
{
    PedPtr ped = InGamePed(player);
    return ped && ped->mCar;
}

net::engine::NameText net::engine::PlayerName(int slot)
{
    PlayerPtr p = GetPlayer(slot);
    char name[17] = {};
    for (int k = 0; p && k < 16 && p->mPlayerName[k]; k++)
    {
        name[k] = (char)p->mPlayerName[k];
    }
    return NameText(name);
}

bool net::engine::PlayerDyingThere(PedPtr ped)
{
    const int i = ped->mPlayer ? ped->mPlayer->mPlayerIdx : -1;
    return i >= 0 && i < MAX_PLAYERS && gDyingThere[i];
}

void net::engine::ResetDeaths(int slot)
{
    if (slot >= 0 && slot < MAX_PLAYERS)
    {
        gDeaths[slot] = 0;
        gKiller[slot] = 0;
        gDyingThere[slot] = false;
    }
}

void net::engine::ResetDeathEvents()
{
    for (int i = 0; i < MAX_PLAYERS; i++)
    {
        gDeathEvents[i] = 0;
        gNetDeaths.mKnown[i] = false; // a client takes the new game's counts as it finds them
        gBonusCount[i] = 0;
    }
    gBonusSeen = -1;
}

bool net::engine::ScoreBonus(PlayerPtr p, s32 voice)
{
    const int i = p->mPlayerIdx;
    if (!gPortServerKillAwards && i >= 0 && i < MAX_PLAYERS && voice > 0 && voice < kBonusVoices)
    {
        gBonusCount[i]++; // a server's: sent with the player (a client shows the server's only)
        gBonusVoice[i] = (uint8_t)voice;
    }
    return false;
}

net::engine::LocalChat net::engine::TakeLocalChat()
{
    LocalChat c;
    if (PlayerPtr p = GetPlayer(LocalPlayer()))
    {
        c.chatting = p->mIsChatting;
        c.length = p->mChatTextIdx;
        memcpy(c.text, p->mChatText, sizeof(c.text));
    }
    return c;
}

void net::engine::PutLocalChat(const LocalChat& c)
{
    if (PlayerPtr p = GetPlayer(LocalPlayer()))
    {
        p->mIsChatting = c.chatting;
        p->mChatTextIdx = c.length;
        memcpy(p->mChatText, c.text, sizeof(c.text));
    }
}

void net::engine::SetPlayerName(int slot, const char* name)
{
    PlayerPtr p = GetPlayer(slot);
    if (!p)
    {
        return;
    }
    int k = 0;
    for (; k < 15 && name[k]; k++)
    {
        p->mPlayerName[k] = (wchar_t)(unsigned char)name[k];
    }
    p->mPlayerName[k] = 0;
    gGameSession->SetPlayerName((u16)slot, p->mPlayerName); // as Player.cpp sets it up
}
