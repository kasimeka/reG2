// The network game's hooks (port/docs/netcode.md, "The game's code"): what the game's code (Source/, under GTA2_PORT),
// compat/ and port/src/ call or read for it, in one place; the netcode sets them (the packages' hooks,
// reg2client::gHooks: reg2net.hpp). Each is NULL, or the original's value, until a network game starts.
#pragma once
#include "types.hpp"
#include "reg2net.hpp"

class Car;
class Char;
class Explosion;
class Object;
class Ped;
class Player;
class gmp_map_zone;
class Sprite;
struct Frontend;

// The crash report (compat/src/main.cpp): installed for network games only, as it isn't signal-safe; the hook is called
// last, the network game's view of the game
void port_InstallCrashReport();
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortCrashHook> gPortCrashHook{};
// After a sprite moved (Sprite::InvalidateZColAndBBoxes, every setter of its place calls it); NULL but for a check
// (GTA2_NET_CHECKGRID: one moved off the map)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSpriteMovedHook> gPortSpriteMovedHook{};
// Before a sprite goes back to its pool (Sprite::PoolDeallocate); NULL but for a check (GTA2_NET_CHECKSTALE)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSpriteFreedHook> gPortSpriteFreedHook{};
// While the game waits for its next step: the netcode's polling, so a ping is answered at once and neither a step nor
// a frame wait adds to the round trip
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortIdleHook> gPortIdleHook{};
// A network client's: reG2's frame loop runs its game (winmain.cpp), frames drawn between the steps; a server and a
// replay run the original's, a step then a frame
inline auto& gPortNetFrameLoop = reg2client::gHooks.gPortNetFrameLoop;
// A network client's, live or replayed: its step is the netcode's frame hook, the tick, then this, before any draw.
// NULL (a server): the tick, then the hook
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortNetAfterTickHook> gPortNetAfterTickHook{};
// A network game's time between two steps in microseconds, apart from the step's game length (GetFrameDurationMs): a
// client's pacing, 0 for a replay (no waiting); negative: the step's length
inline auto& gPortNetPaceUs = reg2client::gHooks.gPortNetPaceUs;
// A headless dedicated server's: the original's frame path (winmain.cpp) runs no Game::Draw after a step, as nobody
// sees it and the steps don't depend on it (port/docs/netcode.md, "The game loop")
inline auto& gPortNoDraw = reg2client::gHooks.gPortNoDraw;

// No audio device for the game: sound_obj then doesn't run at all. A network server's: nobody hears it, and its
// listener follows slot 0's camera, whose ped (once that player left) can be any ped's, in any car
inline auto& gPortNoAudio = reg2client::gHooks.gPortNoAudio;
// Called in sound_obj::ServiceSoundEffects before (false) and after (true) the audio entities ask for their samples;
// NULL but on a network client, whose sound log notes them and adds what its resimulated ticks owe
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSoundRequestsHook> gPortSoundRequestsHook{};
// After the mixer starts a sample (compat/src/miles.cpp, miles3d.cpp: its handle); NULL but for a log (GTA2_NET_SFXLOG)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSampleStartHook> gPortSampleStartHook{};
// The sound's counters for a network client's log (port/net/engine/sound_diag.cpp), each an increment where sound_obj
// decides: what was asked for, by kind, and why it went unheard. Index 0 for a live frame, 1 for a resimulated tick
using PortSoundStats = reg2client::PortSoundStats; // the packages' counters
inline auto& gPortSoundStats = reg2client::gHooks.gPortSoundStats;
// A player's death cry (sound_obj::PortPlayerDeathCry): asked for, unheard, started, ended; NULL but for a log (GTA2_NET_SFXLOG)
struct sound_0x68;
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortDeathCryHook> gPortDeathCryHook{};
inline auto& gPortSoundSide = reg2client::gHooks.gPortSoundSide; // 1 while a network client's resimulated tick asks for its sounds
// The mixer's (compat/src/miles.cpp) since the last call, then reset
using PortMixerStats = reg2client::PortMixerStats;
void port_MixerStats(PortMixerStats* pOut);
// A dedicated server (--server), known before anything runs (compat/src/main.cpp): no message box, no setup, and none of
// the files only a player uses (the keyboard layout, the attract mode replays)
inline auto& gPortServer = reg2client::gHooks.gPortServer;
// No pad vibration from the game's events (rumble.cpp): a network server's, whose local player is slot 0's remote one,
// and a client's resimulation, whose hits and crashes were felt when those ticks were predicted
inline auto& gPortNoRumble = reg2client::gHooks.gPortNoRumble;
inline auto& gPortTrafficCap = reg2client::gHooks.gPortTrafficCap; // the ambient traffic cars per player: 16, or a network server's --traffic
// The players the ambient traffic and peds are for (Car.cpp, Char_Pool.cpp: the game's limits are for the whole game, and
// the first players' cameras took them all); 1 but on a network server
inline auto& gPortSpawnPlayers = reg2client::gHooks.gPortSpawnPlayers;
// The ambient traffic cars for the whole game (Car.cpp, in place of the original's 16)
inline s32 PortTrafficLimit()
{
    return gPortTrafficCap * gPortSpawnPlayers;
}
// Called in Game::UpdateGame after the players' tick (their cameras moved), before anything spawns; NULL but in a network
// game, whose ends give every player's cameras the same bounds: the network view, out to where its client already shows
// them (its lag ahead). What the game counts as on screen is then the same on both ends
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortAfterPlayersHook> gPortAfterPlayersHook{};
// Called in Game::BootGame after the map script's level start, before the players are set up: NULL but in a network
// game, whose players past the script's PLAYER_PEDs get a ped there
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortExtraPlayerPeds> gPortExtraPlayerPeds{};
// Asked as a ped (re)starts at a restart zone (Ped::SpawnCharInZone): true, and it starts on the block *x, *y at the
// level *z instead of the zone's first block with ground. NULL but in a network game: a block nobody stands on
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSpawnBlock> gPortSpawnBlock{};
// Called in CarManager::CarsService instead of the car pool's update: NULL but in a network game, whose cars move a
// car ahead of one following it first (port/net/engine/car_turns.cpp)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortUpdateCars> gPortUpdateCars{};
// Asked in Game::UpdateGame after the players' tick: true, and nothing else runs this tick but the HUD (a network
// game's results: the world stands still, the chat goes on)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortWorldStill> gPortWorldStill{};
// Asked as a car would blow up (Car::HandleCarExplosion): false, and it doesn't. NULL but on a network client, whose cars
// the server sends blow up when the server's do (a prediction can't be taken back)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortCarMayExplode> gPortCarMayExplode{};
// Car::TryHonkHorn's id, whose low bits pick the cars that honk and shout: NULL but on a network client, whose cars the
// server sends go by the server's id
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortCarHornId> gPortCarHornId{};
// Called as Object_5C::CreateObject makes an object, its model set: a network game keys the ones it predicts
// (port/net/engine/shots.cpp). NULL but in a network game
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortObjectMade> gPortObjectMade{};
// Asked as a blast hurts what is near it (Explosion::ApplyBlastDamage): false, and it doesn't. NULL but on a network
// client, whose blasts made from a snapshot already hurt on the server
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortBlastHurts> gPortBlastHurts{};
// Asked as a large blast would throw its burning debris (Explosion::UpdateExplosion_18_19_20_32_33): whether it does, seen
// or not. NULL but in a network game, whose ends see through different cameras
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortBlastDebris> gPortBlastDebris{};
// Asked as a ped would die (Ped::Kill): false, and it doesn't. NULL but on a network client, whose peds on foot die by
// the server's death only
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortPedMayDie> gPortPedMayDie{};
// Asked as a char would collide with a sprite (Char::ShouldCollideWithSprite): false, and it doesn't. NULL but on a network
// client, whose players held from a death of its own are as the dead to cars, peds and shots
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortCharSolid> gPortCharSolid{};
// Asked as a sprite's impact on another is queued for its sound (CollisionSoundQueue::AddCollision): false, and it isn't.
// NULL but on a network client, which hears a predicted run-over of another player once the server has it
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortImpactHeard> gPortImpactHeard{};
// Asked as a ped would use its weapon (Ped::ManageWeapon): false, and it does not. NULL but on a network client
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortPedMayFire> gPortPedMayFire{};
// Asked as a jacker's char pulls a driver out (Char::UpdateCharB4): false, and the jacker waits at the door. NULL but in
// a network test that holds the server's pull
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortMayPullOut> gPortMayPullOut{};
// Asked as a ped would be deallocated (Ped::Deallocate): false, and it stays. NULL but on a network client, whose peds of
// the server go when the snapshots no longer carry them
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortPedMayGo> gPortPedMayGo{};
// Asked for each command a script thread runs (ScriptThread::PreExecOpCode): false, and it is stepped over. NULL but on a
// network client, which runs its map script's level start for what only shows or sounds here (the server runs the rest)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortScriptCommandRuns> gPortScriptCommandRuns{};
// The frontend's network page (port/net/menu.cpp): set up after the game's own (SetupMenuStringsOptionsElements),
// and its input taken first (UpdatePageFromUserInput: true, the game's handling is skipped), then drawn over after the game
// drew it (its pictures)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortFrontendSetup> gPortFrontendSetup{};
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortFrontendInput> gPortFrontendInput{};
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortFrontendDraw> gPortFrontendDraw{};
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortFrontendScreen> gPortFrontendScreen{}; // the picture beside its pages (Frontend::UpdateMenuScreen)
// winmain.cpp, a network game over: the frontend page to go back to (a client that left), or -1 (the game's own)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortLeaveNetworkGame> gPortLeaveNetworkGame{};
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortDrawOverlay> gPortDrawOverlay{}; // drawn last in Game::Draw; NULL unless the netcode draws over the frame
// Called in Hud_PlayerStats::DrawPlayerStats in a network game, before the local player's frags or tag time: true, it
// drew the player's standing instead of them and of the list of the others. NULL but on a network client
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortDrawNetStandings> gPortDrawNetStandings{};
// Asked when a network game has ended (winmain.cpp): true to start the next one at once, without the frontend (a
// dedicated server's map change)
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortNextNetworkGame> gPortNextNetworkGame{};
// A network client's: its police are off (bSkip_police) but the server's wanted points stand, so Ped's tick neither
// zeroes them nor registers a criminal: zeroed each tick, the HUD would show no cop heads and the cops chasing a player
// would give up between snapshots
inline auto& gPortKeepWantedPoints = reg2client::gHooks.gPortKeepWantedPoints;
// A network client's: no bus of its own (PublicTransport::BusesService); its peds still go for the bus stops as the
// server's do (Ped::EnterPublicTransport, whose draw bSkip_buses would skip)
inline auto& gPortNoOwnBus = reg2client::gHooks.gPortNoOwnBus;
// A network client's: its cars count the ticks unseen as the server's do (Car::ManageDespawning), whose despawning
// it gets by the snapshots
inline auto& gPortServerDespawns = reg2client::gHooks.gPortServerDespawns;
// A network client's: the HUD's kill notices (Hud_MpMessage::AnnounceKill) are the server's deaths only, not the ones
// its prediction starts and a restore undoes
inline auto& gPortServerKillNotices = reg2client::gHooks.gPortServerKillNotices;
// A network client's: a kill's points and bonuses (PlayerScoreTracker::AwardPedKilledScore, with the multi-kill messages
// and voices) are the server's, whose scores come with its snapshots, not its prediction's
inline auto& gPortServerKillAwards = reg2client::gHooks.gPortServerKillAwards;
// A network game's: the tag game counts the fugitive's seconds (TagGame::ExecuteGamemodeTick) though the game has no
// time limit (the netcode ends the rounds), whose flag the original counts by
inline auto& gPortTagTimeCounts = reg2client::gHooks.gPortTagTimeCounts;
// A network game's: a new object (Object_3C::PoolAllocate) isn't airborne by its pool slot's previous one, which the
// server and a client don't share
inline auto& gPortGroundedObjects = reg2client::gHooks.gPortGroundedObjects;
// A network game's: a player cries out at its death (Ped::Kill's voice event 4) as the other peds do, which the original
// keeps for peds that aren't players (sound_obj::HandlePedVoiceEvent)
inline auto& gPortPlayersDeathCry = reg2client::gHooks.gPortPlayersDeathCry;
// A network game's: a sample asked for when the mixer's request queue is full is ranked among all the others
// (sound_obj::AddDetailsToRequestedOrderList); the original's search stops at the slot it takes, and the sample at that
// place in the order is lost
inline auto& gPortFullQueueRanked = reg2client::gHooks.gPortFullQueueRanked;
// A network server's: the character a player's client typed with the key <dik> this tick, in its keyboard's layout
// (0: none), for its chat line (Hud_ChatInput::HandleChatInputKey); the server's own table is a US keyboard's
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortChatChar> gPortChatChar{};
// A network client's: its players take no damage (Ped::TakeDamage), their health is the server's
inline auto& gPortProtectsPlayers = reg2client::gHooks.gPortProtectsPlayers;
// A scoring bonus (PlayerScoreTracker: a kill streak, a stunt...) with its voice line (voice_line.hpp): true, and this
// machine shows its message and plays the voice. NULL: the user's player's, as the original; in a network game the
// server sends each player its own and a client shows only those
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortScoreBonusHook> gPortScoreBonusHook{};
// Asked as a player is wasted (Player::Wasted), with the player who killed it (NULL: none): the ticks its death's
// countdown runs longer. NULL but in a network game, whose kill cam then shows the killer
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortKillCamTicks> gPortKillCamTicks{};
// Called as a player starts (Player::InitPlayerPed) and respawns: a network game's weapons and armour for it. NULL: none
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortSpawnKit> gPortSpawnKit{};
// The ped a wasted or busted player's view follows (Player::Service, camera mode 2) in place of its corpse or arrested
// self, pAuxPed. NULL but in a network game: the killer's during the kill cam
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortDeathViewPed> gPortDeathViewPed{};
// Called as a wasted player's corpse stays at its respawn as a dead pedestrian (Player::Wasted). NULL: it goes, as in
// the original; set in a network game
inline constexpr PortNet::Hook<&reg2client::Hooks::gPortCorpseKept> gPortCorpseKept{};
// A network client's round keys on the gamepad (port_NetRoundPad, compat/src/pad.cpp): 0 none (no network game), 1
// Back shows the scoreboard, 2 the round's results: also the d-pad and A as the arrows and Enter (a map)
inline auto& gPortNetRoundPad = reg2client::gHooks.gPortNetRoundPad;
