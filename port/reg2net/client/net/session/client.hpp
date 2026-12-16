// port/net (port/docs/netcode.md, "How it works"): the client. It predicts its game ahead of the server's snapshots, sends
// its input, reconciles each snapshot (rolls back, applies it, runs the ticks since again) and shows the result.
#pragma once
#include "../core/protocol.hpp"
#include "../engine/engine.hpp"
#include "../transport/transport.hpp"
#include "../dev/client_probe.hpp"
#include "bot.hpp"
#include "link_state.hpp"
#include "link_warning.hpp"
#include "pacing.hpp"
#include "recording.hpp"
#include "round_flow.hpp"
#include "session.hpp"
#include <algorithm>
#include <array>
#include <bitset>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace net
{
struct ClientConfig
{
    std::string build; // port_BuildId: the server takes only its own
    std::string host = "127.0.0.1";
    uint16_t port = kDefaultPort;
    std::string name; // empty: the server gives one (PlayerName)
    std::string bot; // a bot brain plays instead of the controls ("simple"); empty: a person
    LinkShape link; // the link conditioner (tests)
};

// Corrections of what is shown, for the log
// The display error of a kind, in blocks
struct ShownError
{
    double sum = 0;
    uint32_t count = 0;
    float max = 0;
    void Add(float e)
    {
        sum += e;
        count++;
        max = e > max ? e : max;
    }
    float Mean() const
    {
        return count ? (float)(sum / count) : 0.0f;
    }
};

struct CorrectionStats
{
    uint32_t count = 0, jumps = 0;
    float sum = 0, max = 0;
    void Add(float blocks, bool jumped)
    {
        count++;
        sum += blocks;
        max = blocks > max ? blocks : max;
        jumps += jumped;
    }
    void Print(uint32_t frame, const char* what) const;
};

class Client
{
  public:
    Client(); // everything a session uses, allocated here
    // Connects and waits for the server's welcome (a few seconds at most): then the game to start is known
    bool Connect(const ClientConfig& config, engine::NetworkGame* pGame, std::string* error);
    // The same without waiting (the frontend's network page): PollConnect each frame, 1 welcomed, 0 not yet, -1 failed
    bool BeginConnect(const ClientConfig& config, std::string* error);
    int PollConnect(engine::NetworkGame* pGame, std::string* error);
    // No server: a recorded session (GTA2_NET_RECORD) played back frame for frame, as fast as the game runs
    bool StartReplay(const char* path, engine::NetworkGame* pGame, std::string* error);
    void Frame(); // before a tick: what arrived, our input, the snapshot, the commands
    void AfterTick(); // after it, before the frame is drawn
    void Leave(); // tells the server at once (a quit, a signal), not by its timeout seconds later
    const std::string& LeftWhy() const { return mLeftWhy; } // why we went back to the menu ("": the player left)
    void Idle(); // between frames: a pong timed as it arrives, the rest kept for the frame

  private:
    // A snapshot coming in parts, being put together: its pieces as they came, by index
    struct Assembly
    {
        uint32_t tick;
        int count;
        uint32_t have; // bit per index
        uint16_t sizes[kMaxParts];
        uint8_t pieces[kMaxParts][kMaxPayload];
    };
    // What this client did and saw at a tick (by tick % kRing)
    struct TickRecord
    {
        uint32_t tick = 0, buttons = 0; // the input used for the tick (tick: 0 until there is one)
        uint16_t typed = 0; // what its key press typed here (InputCmd::typed)
        uint32_t shownTick = 0; // the tick <predX>, <predY> and <shown> are for (0: none)
        float predX = 0, predY = 0; // where the local player was predicted to be
        engine::ReplicaList shown; // where the mapped cars and peds were shown (the display error)
        PerPlayer<engine::ReplicaPos> players; // and the players (id: player + 1)
    };
    // For the log, every 300 frames
    struct Stats
    {
        CorrectionStats players, cars;
        uint32_t reconciles = 0, changed = 0, resimTicks = 0; // changed: the snapshot differed from our prediction
        float maxError = 0; // the prediction error
        double shownErrorSum = 0;
        uint32_t shownErrorCount = 0;
        float shownErrorMax = 0;
        ShownError others, self; // the display error of the other players, and of the local player
        double restoreUs = 0, resimUs = 0, saveUs = 0, reconcileWorstUs = 0; // the reconciliations' time
        // The same, and the cars' corrections, split: within the local player's view and a block (InView), and beyond
        double shownViewSum[2] = {};
        uint32_t shownViewCount[2] = {};
        float shownViewMax[2] = {};
        CorrectionStats carsView[2];
        uint32_t carFrames = 0, carMismatch = 0; // frames x players, and those where in-car differs from the snapshot
        uint32_t jumps = 0, fastForwards = 0, plainApplies = 0; // Resync, FastForward, a snapshot taken without its save
        uint32_t staleRestores = 0; // a snapshot's save from before the last correction (Reconcile saved its tick no more)
    };
    void Step(); // the frame's work: what arrived, the input, the snapshot, the commands
    bool Steady() const; // the frames that must not allocate (dev/alloc_check.hpp)
    int InView(float x, float y) const; // 0: within the local player's view and a block, 1: beyond
    void Welcomed(const Welcome& welcome, engine::NetworkGame* pGame);
    bool OnWelcome(const TransportEvent& e, engine::NetworkGame* pGame, std::string* error);
    void OnSnapshot(BitReader& r);
    void ReportBadEntities(const SnapshotHeader& h, const Snapshot& base, const Snapshot& snap, const DeltaCheck& check);
    void OnSnapshotPart(BitReader& r);
    bool TakeEvents(const TransportEvent** pEvents, size_t* pCount, uint32_t* pRecordedInput);
    uint32_t ChooseInput(uint32_t recordedInput);
    void StartBot();
    void CountTestStats();
    void RecordTick();
    void HandleEvents(const TransportEvent* events, size_t count);
    void TakeSnapshot();
    bool Saved(uint32_t tick) const; // the save of that tick, to reconcile a snapshot of it
    void FastForward(int ticks); // the ticks a jump forward skips, run at once, saved
    void AnnounceRound();
    void OnMapChange(BitReader& r);
    // The server's game on <scr> (number <game>, of <players>, ours <slot>): this one ends after our <endTick> and that
    // one starts; false, and we left to the menu, if this machine hasn't the map's files as the server has them
    bool ChangeGame(const std::string& map, const std::string& gmp, const std::string& sty, const std::string& scr, const MapPrint& print,
                    int game, int players, int slot, uint32_t endTick);
    void StartOver(); // a new game (the next map): synced again from its first snapshot
    void ForgetSnapshots();
    void Resync(const Snapshot& snap);
    void Reconcile(const Snapshot& snap);
    void Resimulate(uint32_t s);
    void MeasureShownError(const Snapshot& snap);
    void TakePlayerStates(const Snapshot& snap);
    void Blend(engine::PoseList& shown); // sorts <shown> by id
    void RecordShown(); // what this tick shows, once its snapshot's correction is blended in (the display error)
    void PrintStats(const Snapshot& snap);
    int PacedTickUs();
    void SetNextInputs(uint32_t local);
    void SendCommands();
    uint32_t Lead() const; // ticks to run ahead of the newest snapshot
    void Reconnect(); // the connection dropped: a new one, now and then, until the server has us back
    void Rejoined(const Welcome& welcome);
    void LeaveToMenu(const char* why); // off the server, and the game back to the frontend's network page
    void SendLeave(const std::string& why); // tells the server why we go (before Leave)
    void ShowStatus(); // the ping, and an outage, over the frame
    void ActOnMenu(); // what the pause menu chose: leave, ready, a vote
    std::string NoAnswer() const; // a join's error when the server never answered
    // The round flow (session/round_flow.cpp), a client's part: its commands to the server, its keys, the panel
    void SendCommand(const char* text);
    void RoundKeys(uint32_t& local, uint32_t key); // F1 ready in the warmup, Y / N on an open vote
    void CompleteChat(uint32_t& local, uint32_t key); // Tab in a command line: completed (CompleteCommand)
    void WatchChat(); // a chat line typed to its end that starts with '/' goes as a command
    void KeepChatLines(); // the lines players ended, kept over the frame for a while (the game shows them while typed)
    void ShowRound(); // the warmup, countdown, results and an open vote over the frame
    // The scoreboard over the frame if <shown> (SCORES or the gamepad's Back held, the pause menu's PLAYERS <fromMenu>,
    // GTA2_NET_SCOREBOARD=1), else hidden
    void ShowScoreboard(const engine::PlayerRows& players, bool shown, bool fromMenu);
    engine::PanelLines mPanel; // ShowRound's
    engine::Scoreboard mBoard; // ShowScoreboard's
    int PeerPing(int slot) const; // PlayerRow::ping's: -1 unknown, -2 an arena bot
    void RoundCorner(engine::OverlayLine& out) const;
    void BotRound(); // a bot readies up and votes
    bool TakePong(const TransportEvent& e); // a pong (the ping's round trip measured): not for the frame
    void SendPing();

    bool Online() const
    {
        return link::IsOnline(mConnection);
    }
    bool HasLeft() const
    {
        return link::HasLeft(mConnection);
    }
    void SendHello(); // to the transport just connected: a join's, or a rejoin's with our session and token

    ClientConfig mConfig;
    std::unique_ptr<Transport> mTransport; // none while a reconnect waits for its next attempt, and once left
    link::State mConnection = link::Left{}; // until a join or a replay starts
    int mSlot = 0;
    int mNextSlot = 0; // ours in the next game, during a map change's pause (the slots are renumbered); else mSlot
    int mTickMs = 33;
    int mGameType = 1; // the welcome's: 1 frags, 2 points, 3 tag
    int mFragLimit = 0; // the welcome's: frags, or a points game's money (0: none)
    uint32_t mFrame = 0;

    // Snapshots by tick % kRing: the baselines
    Snapshot mReceived[kRing];
    std::optional<Assembly> mParts[4]; // snapshots coming in parts, by tick % 4
    uint8_t mWhole[kMaxParts * kMaxPayload]; // the last one put together
    uint32_t mLatestTick = 0;
    uint32_t mTakenTick = 0; // the newest snapshot this game took (our ack: the server counts us in the game by it)
    int mSlack = 0; // how many ticks early our commands reach the server (newest command - next tick)
    Pacer mPacer;
    std::optional<uint32_t> mLateSince; // the first snapshot of a run that said our commands were late
    uint32_t mLastCmdTick = 0; // the newest snapshot's last command of ours the server had
    bool mCmdsCame = false; // it had a newer one than the snapshot before
    bool mNewSnapshot = false;

    // Prediction: whether this game runs ahead of the server's snapshots yet (a new game, a rejoin: not until a
    // snapshot syncs it), its tick (the server tick it is predicting) and the game saved after each tick
    struct Unsynced
    {
    };
    struct Synced
    {
        uint32_t frame; // ours, at the sync
        uint32_t jumpTick; // our tick at the last jump
        bool slackKnown; // the server has heard of our ticks since that jump: mSlack is about them
    };
    std::variant<Unsynced, Synced> mSync = Unsynced{};
    bool IsSynced() const
    {
        return std::holds_alternative<Synced>(mSync);
    }
    bool SlackKnown() const
    {
        const Synced* s = std::get_if<Synced>(&mSync);
        return s && s->slackKnown;
    }
    uint32_t mTick = 0;
    static const int kSaves = 32; // ticks a snapshot may be behind and still be reconciled (about 1 s)
    std::array<std::unique_ptr<engine::SavedWorld>, kSaves> mSaves; // by tick % kSaves
    std::bitset<kSaves> mStale; // by mSaves' index: a resimulation went past its tick without saving it
    // How far a reconcile's saves reach: the next snapshot restores its tick's save, the one after the last as a rule, a
    // few on when snapshots come in bunches or are lost. Beyond the reach the live tick's save is left (stale: from
    // before the corrections since), so the reach is the widest gap between reconciled snapshots lately, up to kMax
    class SaveReach
    {
    public:
        SaveReach()
        {
            mGaps.fill(kMax);
        }
        void Note(uint32_t gap) // between a snapshot reconciled and the one taken before
        {
            mGaps[mNext] = (uint8_t)std::min<uint32_t>(gap, kMax);
            mNext = (mNext + 1) % kKeep;
        }
        uint32_t Ticks() const
        {
            return std::max<uint32_t>(1, *std::max_element(mGaps.begin(), mGaps.end()));
        }

    private:
        static const int kKeep = 64; // gaps: about 2 s
        static const uint8_t kMax = 4; // saves a resimulation makes at most (and until gaps are seen)
        std::array<uint8_t, kKeep> mGaps;
        int mNext = 0;
    };
    SaveReach mSaveReach;
    TickRecord mHist[kRing];
    PerPlayer<uint32_t> mRemote; // other players' last inputs, from snapshots
    PerPlayer<uint32_t> mRemoteSeen; // and as the newest snapshot had them
    // A reconcile's: what the frame would have shown before it, and what it shows after (Blend)
    engine::PoseList mPosesBefore, mPosesNow;
    Snapshot mIncoming; // a snapshot being read (OnSnapshot), before it is kept
    DeltaCheck mIncomingCheck;
    BitWriter mWriter; // a message being written
    ForwardedInputs mForwarded[kRing]; // the other players' controls after each snapshot's tick (its header's)
    ForwardedInputs mKnown; // those of the snapshot the game took last, for the ticks after <mKnownTick>
    uint32_t mKnownTick = 0;
    uint32_t mTakenAt = 0; // our tick when the game took the newest snapshot (a stall: the ticks since)
    uint32_t RemoteInput(int player, uint32_t tick, bool* pGuessed) const; // what we predict another player's tick with
    uint32_t PredictedInput(int player, uint32_t tick);

    std::unique_ptr<BotBrain> mBot;
    std::unique_ptr<ClientRecorder> mRecorder;
    std::unique_ptr<ClientReplay> mReplay;
    uint32_t mRtt = 0; // the round trip as the transport sees it (or the recording says)
    uint32_t mPingMs = 0; // the network's round trip: a ping to its pong, both answered between frames (a link conditioner's delay too)
    uint32_t mPingShown = 0;
    Pings mPings; // every player's, from the server's last kMsgPings
    // GTA2_NET_STATS: the connection over the last second, shown with the ping
    struct LinkStats
    {
        uint32_t fromTick = 0, snapshots = 0, reconciles = 0, resimTicks = 0;
    };
    LinkStats mLink;
    FixedText<64> mLinkShown;
    LinkWarning mWarning; // the bad connection icon
    LinkLevel mWarningShown = kLinkGood;
    long long mPingShownMs = 0, mLastSnapshotMs = 0, mPingSentMs = 0;
    // What came since the last frame (Idle's polls and the frame's own), for it; a replay's frame from its recording.
    // The slots' buffers trade places with the transport's (Poll swaps them), each reserved a payload at the start.
    // Full, the rest waits in the transport for the next frame
    static const int kMaxEvents = 64; // two seconds of a tick's snapshot and ping
    TransportEvent mEvents[kMaxEvents];
    int mEventCount = 0;
    std::vector<TransportEvent> mReplayEvents;
    void PollEvents();
    std::string mScr; // the map's script (a rejoin must find the same)
    uint32_t mSession = 0; // the server's run (a rejoin must find the same: a restarted server has another game)
    uint32_t mToken = 0; // our slot's (the welcome's): a rejoin's hello shows it to have the slot back as it was
    std::unique_ptr<engine::NavMap> mNavMap; // built once the game has its map
    BotView mBotView;
    std::vector<engine::PickupSpot> mBotPickups; // its game's weapon pickups, listed every 10 s
    int mMarks = 0; // mark key presses (F12 or the key under Esc) (ChooseInput)
    engine::Round mRound; // the last one announced
    int mGeneration = 0; // engine::GameGeneration's, of the game running
    std::optional<long long> mGameStartMs; // when this game started here (none: the join's game)
    uint32_t mGameJumps = 0, mGameCatchUps = 0; // this game's Resyncs and FastForwards
    std::optional<int> mServerGame; // the server's game we take snapshots of (the welcome's, the next after a map change)
    uint32_t mMarkFrame = 0;
    std::vector<std::string> mMaps; // what a map vote chooses from (the welcome's)
    std::vector<std::string> mMapTitles; // their names as players know them (MapTitle)
    std::vector<int> mMapPlayers; // the players each is made for (MapOwnPlayers), shown with it
    std::string mMapTitle; // the map being played's (MapTitle)
    struct ScoreRow
    {
        int slot, frags, deaths, tag, points, money; // tag: the seconds "it" in a tag game
    };
    std::optional<PerPlayer<ScoreRow>> mResults; // the scores as the results began, until the next game starts
    bool mWasChatting = false;
    uint32_t mChatTick = 0; // the snapshot KeepChatLines last looked at
    uint32_t mChatting = 0; // bit per player: typing a line in that snapshot
    uint32_t mRoundKeyFrame = 0, mBotSentFrame = 0;
    uint32_t mMapCursor = 0; // the results' map under the cursor (0-based): Enter, or a gamepad's A, chooses it
    std::string mLeftWhy;
    uint32_t mMenuKeyFrame = 0, mMenuKey = 0; // the pause menu's last key and its frame (held: once)
    PerPlayer<bool> mWasWasted; // the test log: deaths this game carried out per player
    PerPlayer<int> mLocalDeaths;
    Stats mStats;
    ClientProbe mProbe; // the checks and test logs (port/net/dev)
};
} // namespace net
