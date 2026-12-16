// port/net (port/docs/netcode.md, "The client"): joins a server, starts the same network game, sends its input every frame
// (repeating the last few commands), and puts the server's snapshots into its game.
#include "client.hpp"
#include "env.hpp"
#include "../dev/alloc_check.hpp"
#include "../maps.hpp"
#include "reg2client/host.hpp"
#include <algorithm>
#include <ctype.h>
#include <chrono>
#include <math.h>
#include <set>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <thread>
#include <unordered_map>

namespace
{
const int kMaxFastForward = 8; // ticks our commands may come late and be caught up at once (FastForward); more: a jump
const uint32_t kMaxMapChangePause = 300; // ticks a map change's end may be off; further: a bad end tick
const uint32_t kLatePatience = 4; // server ticks our commands stay late before they are caught up
const int kMaxAhead = 20; // ticks our commands may be early beyond two before a jump back
const int kStallMs = 700; // no snapshot for this long: the connection is out (ENet drops it after 5 to 10 s)

long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

// The names a server (or a recording) gives its map's files: bare names in data/ only (BareFileName), else <error> says
// which, and nothing is opened by them
static bool PlainNames(const std::string& bad, const char* from, std::string* error)
{
    if (bad.empty())
    {
        return true;
    }
    *error = std::string(from) + "'s " + bad + " name isn't a plain file name in data/: refused";
    return false;
}

void net::CorrectionStats::Print(uint32_t frame, const char* what) const
{
    printf("net: frame %u, %s' corrections: %u, %.2f blocks on average, up to %.2f, %u over 2 blocks (jumped)\n", frame, what, count,
           count ? sum / count : 0.0f, max, jumps);
}

net::Client::Client()
{
    for (std::unique_ptr<engine::SavedWorld>& save : mSaves)
    {
        save = std::make_unique<engine::SavedWorld>();
    }
    for (Snapshot& s : mReceived)
    {
        s.entities.reserve(kMaxSnapshotEntities);
    }
    mIncoming.entities.reserve(kMaxSnapshotEntities);
    mIncomingCheck.bad.reserve(kMaxSnapshotEntities);
    mIncomingCheck.how.reserve(kMaxSnapshotEntities);
    for (TransportEvent& e : mEvents)
    {
        e.data.reserve(kMaxPayload);
    }
    mWriter.Reserve(kMaxPayload);
}

void net::Client::Welcomed(const Welcome& welcome, engine::NetworkGame* pGame)
{
    mSlot = welcome.slot;
    mNextSlot = welcome.slot;
    mSession = welcome.session;
    mToken = welcome.token;
    mServerGame = welcome.game; // during a map change's pause, the next game: the old one's snapshots aren't for us
    mConfig.name = welcome.name; // a reconnect asks for it: the server keeps our slot under it
    mMaps = welcome.maps;
    mMapTitles.clear();
    mMapPlayers.clear();
    for (const std::string& m : mMaps)
    {
        mMapTitles.push_back(MapTitle(m)); // every client has the maps (the data check)
        mMapPlayers.push_back(MapOwnPlayers(m));
    }
    pGame->players = welcome.players;
    pGame->localPlayer = welcome.slot;
    pGame->gameType = welcome.gameType;
    pGame->fragLimit = welcome.fragLimit;
    pGame->timeLimitMin = welcome.timeLimitMin;
    pGame->tickMs = welcome.tickMs;
    mTickMs = welcome.tickMs ? welcome.tickMs : 33;
    mPacer.Reset(mTickMs * 1000);
    mGameType = welcome.gameType;
    mFragLimit = (int)welcome.fragLimit;
    pGame->police = welcome.police;
    pGame->kit = welcome.kit;
    pGame->zoom = welcome.zoom;
    pGame->gmp = welcome.gmp;
    pGame->sty = welcome.sty;
    pGame->scr = welcome.scr;
    mScr = welcome.scr;
    mMapTitle = MapTitle(welcome.map);
    mProbe.Start();
}

// A map the game can start: one without a restart zone ends it with a fatal error (a server's checks leave such a map out)
static bool PlayableMap(const std::string& map, const std::string& gmp, std::string* error)
{
    if (net::Playable(map, gmp, NULL))
    {
        return true;
    }
    *error = "the server's map " + map + " has no restart zone (data/" + gmp + "): not playable";
    return false;
}

bool net::Client::StartReplay(const char* path, engine::NetworkGame* pGame, std::string* error)
{
    Welcome welcome;
    mReplay.reset(new ClientReplay());
    if (!mReplay->Open(path, &welcome, error))
    {
        return false;
    }
    if (!PlainNames(BadMapName(welcome), "the recording", error) || !PlayableMap(welcome.map, welcome.gmp, error))
    {
        return false;
    }
    Welcomed(welcome, pGame);
    mConnection = link::Online{}; // a recording's session: no connection to lose
    printf("net: replaying %s as player %d of %d, %s\n", path, mSlot, welcome.players, welcome.scr.c_str());
    return true;
}

bool net::Client::BeginConnect(const ClientConfig& config, std::string* error)
{
    mConfig = config;
    mTransport.reset(CreateClientTransport(config.host.c_str(), config.port, error));
    if (!mTransport)
    {
        return false;
    }
    if (config.link.Any())
    {
        mTransport.reset(CreateConditioner(mTransport.release(), config.link));
    }
    mConnection = link::Connecting{NowMs()};
    return true;
}

void net::Client::SendHello()
{
    Hello hello;
    hello.build = mConfig.build;
    hello.name = mConfig.name;
    hello.carInfo = engine::DataFileCrc("nyc.gci");
    hello.bot = !mConfig.bot.empty() && !Env().botVoteMap2;
    hello.session = mSession; // a rejoin's: the server gives us our slot back by them, with its score
    hello.token = mToken;
    BitWriter& w = mWriter;
    w.Clear();
    WriteHello(w, hello);
    mTransport->Send(0, kChannelReliable, w.Data().data(), w.ByteCount(), true);
    mTransport->Flush();
}

// With what to check: the port is written out, as a forgotten ":port" is a common cause
std::string net::Client::NoAnswer() const
{
    const std::string port = std::to_string(mConfig.port);
    return "no answer from " + mConfig.host + ":" + port + ": is the server running, is UDP " + port + " open?";
}

// The connection, our hello, the server's welcome: 1 welcomed (the game to start is in <pGame>), 0 not yet, -1 failed
int net::Client::PollConnect(engine::NetworkGame* pGame, std::string* error)
{
    TransportEvent e;
    while (mTransport->Poll(e))
    {
        const bool welcoming = std::holds_alternative<link::Welcoming>(mConnection);
        if (e.type == TransportEvent::kDisconnect)
        {
            *error = welcoming ? "the server closed the connection" : NoAnswer();
            mConnection = link::Next(mConnection, link::Dropped{}, NowMs());
            return -1;
        }
        if (e.type == TransportEvent::kConnect && !welcoming)
        {
            SendHello();
            mConnection = link::Next(mConnection, link::Connected{}, NowMs());
        }
        else if (e.type == TransportEvent::kReceive && welcoming && e.channel == kChannelReliable)
        {
            return OnWelcome(e, pGame, error) ? 1 : -1;
        }
    }
    if (link::JoinTimedOut(mConnection, NowMs()))
    {
        *error = std::holds_alternative<link::Welcoming>(mConnection) ? "the server didn't welcome us" : NoAnswer();
        mConnection = link::Next(mConnection, link::Leave{}, NowMs());
        return -1;
    }
    return 0;
}

bool net::Client::Connect(const ClientConfig& config, engine::NetworkGame* pGame, std::string* error)
{
    if (!BeginConnect(config, error))
    {
        return false;
    }
    int result = 0;
    while (!(result = PollConnect(pGame, error)))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return result > 0;
}

// A map this machine lacks ends the game with its fatal error at the first file it opens: <error> names it instead
static bool HaveMap(const std::string& gmp, const std::string& sty, const std::string& scr, std::string* error)
{
    const std::string missing = net::engine::MissingMapFile(gmp, sty, scr);
    if (missing.empty())
    {
        return true;
    }
    const std::string name = scr.substr(0, scr.rfind('.'));
    *error = "no map " + name + " here (data/" + missing + ")";
    return false;
}

// The same map as the server's, as far as the host checks (MapFiles::Differing), else <error> says which file differs
static bool SameMap(const std::string& map, const std::string& gmp, const std::string& sty, const std::string& scr, const net::MapPrint& print,
                    std::string* error)
{
    const char* differs = reg2client::MapFiles::Differing(gmp.c_str(), sty.c_str(), scr.c_str(), print.gmp, print.sty, print.scr);
    if (!differs)
    {
        return true;
    }
    *error = "your copy of " + map + " differs from the server's (data/" + differs + ")";
    return false;
}

bool net::Client::OnWelcome(const TransportEvent& e, engine::NetworkGame* pGame, std::string* error)
{
    BitReader r(e.data.data(), e.data.size());
    const uint32_t type = r.Bits(8);
    if (type == kMsgReject)
    {
        Reject reject;
        ReadReject(r, reject);
        *error = Printable(reject.reason);
        mConnection = link::Next(mConnection, link::Leave{}, NowMs());
        return false;
    }
    Welcome welcome;
    if (type != kMsgWelcome || !ReadWelcome(r, welcome) || welcome.version != kProtocolVersion)
    {
        *error = "a welcome we don't understand";
        mConnection = link::Next(mConnection, link::Leave{}, NowMs());
        return false;
    }
    if (!PlainNames(BadMapName(welcome), "the server", error) || !HaveMap(welcome.gmp, welcome.sty, welcome.scr, error) || !SameMap(welcome.map, welcome.gmp, welcome.sty, welcome.scr, welcome.print, error) ||
        !PlayableMap(welcome.map, welcome.gmp, error))
    {
        SendLeave(*error);
        Leave();
        mConnection = link::Next(mConnection, link::Leave{}, NowMs());
        return false;
    }
    Welcomed(welcome, pGame);
    mConnection = link::Next(mConnection, link::Welcomed{}, NowMs());
    // GTA2_NET_RECORD=on (recordings/session-<n>.rec) or <file>; off by default
    const char* record = Env().record;
    const std::string path = !record || !strcmp(record, "off") ? "" : !strcmp(record, "on") ? NextRecordingPath() : record;
    if (!path.empty())
    {
        mRecorder.reset(new ClientRecorder());
        if (!mRecorder->Open(path.c_str(), welcome))
        {
            printf("net: can't record to %s\n", path.c_str());
            mRecorder.reset();
        }
        else
        {
            printf("net: recording to %s (F12 or the key under Esc marks a moment)\n", path.c_str());
        }
    }
    printf("net: joined %s:%u as player %d of %d, %s\n", mConfig.host.c_str(), mConfig.port, mSlot, welcome.players, welcome.scr.c_str());
    return true;
}

void net::Client::OnSnapshotPart(BitReader& r)
{
    uint32_t tick = 0;
    int index = 0, count = 0;
    uint8_t piece[kMaxPayload];
    size_t size = 0;
    if (!ReadSnapshotPart(r, &tick, &index, &count, piece, sizeof(piece), &size) || tick <= mLatestTick)
    {
        return;
    }
    std::optional<Assembly>& p = mParts[tick % 4];
    if (!p || p->tick != tick || p->count != count)
    {
        p.emplace(); // a newer snapshot's: one that never came whole is dropped
        p->tick = tick;
        p->count = count;
        p->have = 0;
    }
    if (p->have >> index & 1)
    {
        return; // had it
    }
    memcpy(p->pieces[index], piece, size);
    p->sizes[index] = (uint16_t)size;
    p->have |= 1u << index;
    if (p->have != (1u << count) - 1)
    {
        return;
    }
    size_t length = 0;
    for (int i = 0; i < count; i++)
    {
        memcpy(mWhole + length, p->pieces[i], p->sizes[i]);
        length += p->sizes[i];
    }
    p.reset();
    BitReader whole(mWhole, length);
    if (whole.Bits(8) == kMsgSnapshot)
    {
        OnSnapshot(whole);
    }
}

// GTA2_NET_SNAPCHECK on the server: the entities this client read wrong, each with how it came and its fields against
// the baseline's, each entity's first; the server prints what it sent (ReportSent): port/net/scripts/snapdiff.py pairs them
void net::Client::ReportBadEntities(const SnapshotHeader& h, const Snapshot& base, const Snapshot& snap, const DeltaCheck& check)
{
    // Each entity's first: it stays wrong after (an unchanged field carries the wrong value on), and the first is how
    static std::set<uint32_t> sReported;
    static const char* const kHow[] = {"carried from the baseline", "updated", "created"};
    const Schema& schema = engine::NetSchema();
    for (size_t k : check.bad)
    {
        const EntityState& e = snap.entities[k];
        if (sReported.size() >= 20 || !sReported.insert(e.id).second)
        {
            continue;
        }
        const EntityState* was = NULL;
        for (const EntityState& b : base.entities)
        {
            was = b.id == e.id ? &b : was;
        }
        printf("net: CHECK frame %u: snapshot %u (baseline %u%s): entity %u (%s) is wrong, %s:%s\n", mFrame, h.tick, h.baseTick,
               h.baseTick == h.tick ? ", none" : "", e.id, schema.types[e.type].name, kHow[check.how[k]], DescribeFields(schema, e, was).c_str());
        // The server prints its own (session/server.cpp, OnCommand): the two side by side say which field
        FixedText<64> command;
        command.Format("/snapbad %u %u %u", h.tick, h.baseTick, e.id);
        SendCommand(command.c_str());
    }
}

// The fuzz test (GTA2_NET_FUZZ): what a hostile server could send in each field, its width's every value, the edges
// most often
static void Fuzz(net::Snapshot& snap)
{
    using namespace net;
    static uint32_t sRng = Env().fuzz;
    auto next = [] {
        sRng ^= sRng << 13;
        sRng ^= sRng >> 17;
        sRng ^= sRng << 5;
        return sRng;
    };
    for (EntityState& e : snap.entities)
    {
        const EntityType& t = engine::NetSchema().types[e.type];
        for (size_t i = 0; i < t.fields.size(); i++)
        {
            if (next() % 1000 >= Env().fuzzRate)
            {
                continue;
            }
            const FieldDesc& d = t.fields[i];
            const uint32_t mask = d.bits >= 32 ? 0xFFFFFFFFu : (1u << d.bits) - 1;
            const uint32_t pick = next() % 6;
            uint32_t v = pick == 0 ? 0 : pick == 1 ? mask : pick == 2 ? mask >> 1 : pick == 3 ? (mask >> 1) + 1 : pick == 4 ? e.f[i] + 1 : next();
            v &= mask;
            if (d.isSigned && d.bits < 32 && (v >> (d.bits - 1)) & 1)
            {
                v |= ~mask; // as the reader sign-extends
            }
            e.f[i] = (int32_t)v;
        }
    }
}

void net::Client::OnSnapshot(BitReader& r)
{
    SnapshotHeader h;
    if (!ReadSnapshotHeader(r, h) || h.tick <= mLatestTick)
    {
        return; // malformed, or older than what we have
    }
    static const Snapshot kEmpty;
    const Snapshot* base = &kEmpty;
    if (h.baseTick != h.tick)
    {
        base = &mReceived[h.baseTick % kRing];
        if (base->tick != h.baseTick)
        {
            return; // a baseline we no longer have: the server sends a full one once our ack is old
        }
    }
    Snapshot& snap = mIncoming;
    if (!ReadDelta(r, engine::NetSchema(), *base, snap, &mIncomingCheck, kMaxSnapshotEntities))
    {
        return;
    }
    if (!mIncomingCheck.bad.empty())
    {
        ReportBadEntities(h, *base, snap, mIncomingCheck);
    }
    if (Env().fuzz)
    {
        Fuzz(snap);
    }
    engine::SanitizeSnapshot(snap);
    snap.tick = h.tick;
    // Kept by trading storage with the slot's old one, which reads the next (both reserved kMaxSnapshotEntities)
    std::swap(mReceived[h.tick % kRing], snap);
    mForwarded[h.tick % kRing] = h.forwarded;
    mLatestTick = h.tick;
    mWarning.OnSnapshot(NowMs(), h.tick);
    mLink.snapshots++;
    mSlack = (int)h.lastCmdTick - (int)(h.tick + 1);
    mCmdsCame = h.lastCmdTick != mLastCmdTick;
    mLastCmdTick = h.lastCmdTick;
    if (Synced* s = std::get_if<Synced>(&mSync))
    {
        s->slackKnown = h.lastCmdTick > s->jumpTick; // it has heard of the ticks since our last jump
    }
    mPacer.OnSnapshot(engine::GameNowUs(), h.tick);
    if (SlackKnown())
    {
        mPacer.OnSlack(mSlack);
    }
    mNewSnapshot = true;
    mLastSnapshotMs = NowMs();
}

uint32_t net::Client::Lead() const
{
    // Half the round trip in ticks, and two to spare: our command for a tick should arrive just before it runs
    return (mRtt / 2 + mTickMs - 1) / mTickMs + 2;
}

int net::Client::InView(float x, float y) const
{
    const engine::Foci foci = engine::PlayerFoci(mSlot);
    if (!foci.count)
    {
        return 1;
    }
    const float dx = x - foci.x[0], dy = y - foci.y[0];
    const float r = engine::PlayerViewRadius(mSlot) + 1.0f;
    return dx * dx + dy * dy <= r * r ? 0 : 1;
}

// The display error: what tick S showed of the cars, peds and players against the server's S
void net::Client::MeasureShownError(const Snapshot& snap)
{
    const TickRecord& rec = mHist[snap.tick % kRing];
    if (rec.shownTick != snap.tick)
    {
        return;
    }
    auto error = [&](const engine::ReplicaPos& shown, float* pError) {
        for (const EntityState& e : snap.entities) // sorted by id
        {
            if (e.id == shown.id)
            {
                if (engine::EntityAge(e))
                {
                    return false; // only against new state: an aged entry carries what the client had, from ticks before
                }
                const float dx = engine::Blocks(e.f[0]) - shown.x, dy = engine::Blocks(e.f[1]) - shown.y;
                *pError = sqrtf(dx * dx + dy * dy);
                return true;
            }
            if (e.id > shown.id)
            {
                break;
            }
        }
        return false;
    };
    float e = 0;
    for (const engine::ReplicaPos& shown : rec.shown)
    {
        if (error(shown, &e))
        {
            mStats.shownErrorSum += e;
            mStats.shownErrorCount++;
            mStats.shownErrorMax = e > mStats.shownErrorMax ? e : mStats.shownErrorMax;
            const int v = InView(shown.x, shown.y);
            mStats.shownViewSum[v] += e;
            mStats.shownViewCount[v]++;
            mStats.shownViewMax[v] = e > mStats.shownViewMax[v] ? e : mStats.shownViewMax[v];
        }
    }
    for (const engine::ReplicaPos& shown : rec.players)
    {
        if (error(shown, &e) && e <= 2) // further: a respawn or a car entered, which jumps
        {
            (shown.id == (uint32_t)mSlot + 1 ? mStats.self : mStats.others).Add(e);
        }
    }
}

void net::Client::RecordShown()
{
    TickRecord& rec = mHist[mTick % kRing];
    if (rec.tick != mTick)
    {
        return;
    }
    engine::ReplicaPositions(rec.shown);
    rec.players.clear();
    for (int i = 0; i < engine::PlayerCount(); i++)
    {
        float x, y;
        if (engine::PlayerPosition(i, &x, &y))
        {
            int32_t ox, oy, orot; // as drawn
            engine::DrawnOffset((uint32_t)i + 1, &ox, &oy, &orot);
            rec.players.push_back(engine::ReplicaPos{(uint32_t)i + 1, x + engine::Blocks(ox), y + engine::Blocks(oy)});
        }
    }
    rec.shownTick = mTick;
}

// The other players' inputs (we predict them with these), the marker, and the prediction error: where we had ourselves
// at S against where the server has us
void net::Client::TakePlayerStates(const Snapshot& snap)
{
    const TickRecord& rec = mHist[snap.tick % kRing];
    mKnown = Env().noForward ? ForwardedInputs() : mForwarded[snap.tick % kRing];
    mKnownTick = snap.tick;
    for (const EntityState& e : snap.entities)
    {
        int player = 0;
        uint32_t buttons = 0;
        if (!engine::PlayerOf(e, &player, &buttons) || player < 0 || player >= (int)mRemote.size())
        {
            continue;
        }
        // Past the controls the server forwarded, the last of them is held, a turn only if the one before had it too
        const uint32_t turn = kBtnLeft | kBtnRight;
        const int n = player < kMaxForwardSlots ? mKnown.count[player] : 0;
        const uint32_t last = n ? mKnown.controls[player][n - 1] : buttons;
        const uint32_t before = n > 1 ? mKnown.controls[player][n - 2] : n ? buttons & 0xFFF : mRemoteSeen[player];
        mRemote[player] = (last & ~turn) | (last & before & turn);
        if (Env().fwdLog && player != mSlot)
        {
            printf("net: FWD snap %u at %u p%d buttons 0x%x n %d:", snap.tick, mTick, player, buttons, n);
            for (int i = 0; i < n; i++)
            {
                printf(" 0x%x", mKnown.controls[player][i]);
            }
            printf("\n");
        }
        mRemoteSeen[player] = buttons;
        if (player == mSlot)
        {
            mProbe.Marker(e);
        }
        if (player == mSlot && rec.tick == snap.tick)
        {
            const float dx = engine::Blocks(e.f[0]) - rec.predX, dy = engine::Blocks(e.f[1]) - rec.predY;
            const float err = sqrtf(dx * dx + dy * dy);
            mStats.maxError = err > mStats.maxError ? err : mStats.maxError;
        }
    }
}

// The server's forwarded controls for that tick if it sent them, else the held input (let go 10 ticks into a stall), its
// fire a guess: the pose shows, the shots come from the forwarded ticks only (PredictedInput)
uint32_t net::Client::RemoteInput(int player, uint32_t tick, bool* pGuessed) const
{
    const uint32_t k = tick - mKnownTick - 1;
    *pGuessed = false;
    if (player < kMaxForwardSlots && tick > mKnownTick && k < mKnown.count[player])
    {
        return mKnown.controls[player][k];
    }
    const int stalled = IsSynced() && !Env().holdAll ? (int)(tick - mTakenAt) : 0;
    if (stalled == 11 && tick == mTick + 1 && mRemote[player])
    {
        printf("net: frame %u, no snapshot for 10 ticks: player %d's held input 0x%x let go\n", mFrame, player, mRemote[player]);
    }
    const uint32_t held = stalled > 10 ? 0 : stalled > 5 ? mRemote[player] & ~(uint32_t)kBtnAttack : mRemote[player];
    *pGuessed = !Env().holdFire && (held & kBtnAttack);
    return held;
}

// Another player's input for a tick about to run, its weapon kept from a guessed fire
uint32_t net::Client::PredictedInput(int player, uint32_t tick)
{
    bool guessed;
    const uint32_t b = RemoteInput(player, tick, &guessed);
    engine::SetFireGuessed(player, guessed && player != mSlot);
    return b;
}

// A snapshot of tick S: back to the game as it was after S, the server's state on top, then the ticks since then
// again with the inputs we used (other players: their last known input)
void net::Client::Reconcile(const Snapshot& snap)
{
    const uint32_t s = snap.tick;
    if (s > mTakenTick)
    {
        mSaveReach.Note(s - mTakenTick);
    }
    MeasureShownError(snap);
    TakePlayerStates(snap);
    engine::SavedWorld* saved = s <= mTick && s + kSaves > mTick ? mSaves[s % kSaves].get() : NULL;
    if (mProbe.Alone())
    {
        mProbe.CompareAlone(snap, saved, *mSaves[mTick % kSaves]);
        return;
    }
    const bool restore = saved && saved->valid && saved->tick == s && engine::Restorable(*saved);
    if (!saved)
    {
        engine::Apply(snap); // too old (or too new) to reconcile: take it as it is
        mProbe.AfterPlainApply(snap);
        mStats.plainApplies += IsSynced();
        engine::ApplyScores(snap);
        return;
    }
    engine::PoseList& before = mPosesBefore; // what this frame would have shown, to blend the correction in
    engine::Poses(before);
    engine::NoteShownDead();
    const engine::LocalChat chat = engine::TakeLocalChat();
    using Clock = std::chrono::steady_clock;
    const auto us = [](Clock::time_point a, Clock::time_point b) {
        return (double)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count();
    };
    const Clock::time_point start = Clock::now();
    if (restore)
    {
        mStats.staleRestores += mStale[s % kSaves];
        engine::RestoreGame(*saved);
        mProbe.AfterRestore(snap);
        mStats.changed += engine::Differs(snap);
    }
    else
    {
        // Its save lost (a jump) or taken with another rollback set: the server's state on the game as it is, and its
        // ticks since run again, so the game stays at our tick
        engine::ResimFrom(s);
        mStats.plainApplies += IsSynced();
    }
    engine::Apply(snap);
    if (!restore)
    {
        mProbe.AfterPlainApply(snap);
    }
    engine::ApplyScores(snap); // the resimulated ticks and their saves carry the server's scores
    mProbe.AfterApply(snap, mTick);
    Clock::time_point mark = Clock::now();
    mStats.restoreUs += us(start, mark);
    Resimulate(s);
    mark = Clock::now();
    const double total = us(start, mark);
    mStats.reconcileWorstUs = total > mStats.reconcileWorstUs ? total : mStats.reconcileWorstUs;
    engine::PutLocalChat(chat);
    mStats.reconciles++;
    mLink.reconciles++;
    engine::ApplyScores(snap);
    Blend(before);
    if (Env().smoothMs > 0)
    {
        engine::GlideDead();
    }
}

// The ticks after <s> again, to ours, with the inputs we used (other players: their last known input)
void net::Client::Resimulate(uint32_t s)
{
    using Clock = std::chrono::steady_clock;
    const auto us = [](Clock::time_point a, Clock::time_point b) {
        return (double)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count();
    };
    Clock::time_point mark = Clock::now();
    // Only the ticks the next snapshots restore (SaveReach; a save is 3 MB, most of a rollback's time): the later ones
    // keep their save of before, still a world of that tick, which a snapshot after a few lost ones restores
    const std::optional<int>& fixed = Env().resimSaves;
    const uint32_t reach = !fixed ? mSaveReach.Ticks() : *fixed > 0 ? (uint32_t)*fixed : (uint32_t)kSaves;
    PerPlayer<uint32_t> buttons = mRemote;
    for (uint32_t t = s + 1; t <= mTick; t++)
    {
        for (size_t i = 0; i < buttons.size(); i++)
        {
            buttons[i] = PredictedInput((int)i, t);
        }
        buttons[mSlot] = mHist[t % kRing].tick == t ? mHist[t % kRing].buttons : 0;
        engine::ResimTick(buttons.data(), (int)buttons.size());
        mProbe.AfterResim();
        const Clock::time_point ticked = Clock::now();
        mStats.resimUs += us(mark, ticked);
        if (t <= s + reach)
        {
            engine::SaveGame(*mSaves[t % kSaves], t);
            mStale[t % kSaves] = false;
        }
        else
        {
            mStale[t % kSaves] = true;
        }
        mark = Clock::now();
        mStats.saveUs += us(ticked, mark);
        mStats.resimTicks++;
        mLink.resimTicks++;
    }
    engine::ResimStepStart();
}

// A correction drawn in steps: another's drawn where it was shown, then eased out (GTA2_NET_SMOOTH_MS), up to a block
// off; the local player's a part of the way each tick (GTA2_NET_BLEND_SELF; its car in the live tick, the saves keep
// the corrected state), up to 2 blocks off (a respawn, a car entered jumps).
void net::Client::Blend(engine::PoseList& shown)
{
    const SessionEnv& env = Env();
    const float ease = env.smoothMs > 0 ? env.smoothMs / (float)mTickMs : 0.0f;
    if (!ease && (env.blendSelf >= 1 || env.blendSelf <= 0))
    {
        return;
    }
    engine::PoseList& now = mPosesNow;
    engine::Poses(now);
    // By id (one pose each: a player's slot, a replica's car or ped), to find each one's pose before: sorted in place,
    // no map of them
    const auto byId = [](const engine::Pose& a, const engine::Pose& b) { return a.id < b.id; };
    std::sort(shown.begin(), shown.end(), byId);
    const auto before = [&](uint32_t id) -> const engine::Pose* {
        const engine::Pose* at = std::lower_bound(shown.begin(), shown.end(), engine::Pose{id, 0, 0, 0, 0}, byId);
        return at != shown.end() && at->id == id ? at : nullptr;
    };
    const int32_t kFar = 2 << 14;
    // Another's error drawn further than a block off would read as a glide, not its walk or drive: it jumps
    const int32_t kSmoothFar = 1 << 14;
    uint32_t selfCar = 0; // the car the local player drives, as the newest snapshot has it
    for (const EntityState& e : mReceived[mLatestTick % kRing].entities)
    {
        if (e.id == (uint32_t)mSlot + 1)
        {
            selfCar = engine::PlayerCarId(e);
        }
    }
    const auto turn = [](int32_t r) { return (r % 1440 + 1440 + 720) % 1440 - 720; }; // the short way round
    for (const engine::Pose& n : now)
    {
        const engine::Pose* was = before(n.id);
        if (!was)
        {
            continue;
        }
        const engine::Pose& b = *was;
        const int32_t dx = n.x - b.x, dy = n.y - b.y, dz = n.z - b.z;
        const int32_t dr = turn(n.rot - b.rot);
        const bool jumped = abs(dx) > kFar || abs(dy) > kFar;
        if (dx || dy)
        {
            CorrectionStats* stats = engine::IsPlayerId(n.id) ? &mStats.players : engine::IsCarId(n.id) ? &mStats.cars : NULL;
            if (stats)
            {
                stats->Add(sqrtf((float)dx * dx + (float)dy * dy) / 16384.0f, jumped);
            }
            if (stats == &mStats.cars)
            {
                mStats.carsView[InView(engine::Blocks(n.x), engine::Blocks(n.y))].Add(sqrtf((float)dx * dx + (float)dy * dy) / 16384.0f, jumped);
            }
        }
        mProbe.Correction(mFrame, n, dx, dy, dr, mReceived[mLatestTick % kRing]);
        const bool self = n.id == (uint32_t)mSlot + 1 || (selfCar && n.id == selfCar);
        if (!self || !engine::IsCarId(n.id))
        {
            // Drawn only: the game keeps the corrected place (a blended ped's could be inside a block, a slope's or a
            // fall's height carried over its edge)
            int32_t ox, oy, orot;
            engine::DrawnOffset(n.id, &ox, &oy, &orot);
            const int32_t ex = b.x + ox - n.x, ey = b.y + oy - n.y, er = turn(b.rot + orot - n.rot);
            const bool off = self ? env.blendSelf <= 0 || env.blendSelf >= 1 : !ease;
            const int32_t far = self ? kFar : kSmoothFar;
            const bool snap = off || jumped || abs(ex) > far || abs(ey) > far || abs(dz) > kFar;
            const float keep = snap ? 0.0f : self ? 1.0f - env.blendSelf : 1.0f;
            engine::SetDrawnOffset(n.id, (int32_t)(ex * keep), (int32_t)(ey * keep), (int32_t)(er * keep), self ? 0.0f : ease);
            continue;
        }
        const float alpha = env.blendSelf;
        if (jumped || abs(dz) > kFar || (!dx && !dy && !dz && !dr) || alpha >= 1 || alpha <= 0)
        {
            continue; // the corrected state as it is
        }
        const engine::Pose p = {n.id, b.x + (int32_t)(dx * alpha), b.y + (int32_t)(dy * alpha), b.z + (int32_t)(dz * alpha),
                                ((b.rot + (int32_t)(dr * alpha)) % 1440 + 1440) % 1440};
        engine::SetPose(p);
    }
}

// What arrives this frame: from the network, or the recording (false: the recording is over)
bool net::Client::TakeEvents(const TransportEvent** pEvents, size_t* pCount, uint32_t* pRecordedInput)
{
    if (mReplay)
    {
        uint32_t recordedFrame = 0;
        const bool more = mReplay->Frame(&recordedFrame, &mRtt, pRecordedInput, mReplayEvents);
        *pEvents = mReplayEvents.data();
        *pCount = mReplayEvents.size();
        return more;
    }
    PollEvents();
    mRtt = mTransport ? mTransport->RoundTripMs(0) : 0;
    *pEvents = mEvents;
    *pCount = (size_t)mEventCount;
    return true;
}

// Into the next free slot until the transport has none or the slots are full; a pong is taken at once
void net::Client::PollEvents()
{
    while (mTransport && mEventCount < kMaxEvents && mTransport->Poll(mEvents[mEventCount]))
    {
        mEventCount += !TakePong(mEvents[mEventCount]);
    }
}

// Between frames: polled every millisecond or so, so a pong is timed when it comes, not at the next frame
void net::Client::Idle()
{
    const alloc::Scope scope("Idle", Steady());
    if (!mReplay)
    {
        PollEvents();
    }
}

bool net::Client::TakePong(const TransportEvent& e)
{
    if (e.type != TransportEvent::kReceive || e.channel != kChannelUnreliable || e.data.empty() || e.data[0] != kMsgPong)
    {
        return false;
    }
    BitReader r(e.data.data(), e.data.size());
    r.Bits(8);
    const uint32_t sent = r.Bits(32);
    const uint32_t sample = (uint32_t)(e.receivedMs ? e.receivedMs : NowMs()) - sent; // reg2client: as it came
    if (sample < 10000) // A pong from before a reconnect or a clock wrap, dropped
    {
        mPingMs = mPingMs ? (mPingMs * 3 + sample) / 4 : sample;
    }
    return true;
}

// Twice a second: our clock to the server, which sends it straight back
void net::Client::SendPing()
{
    const long long now = NowMs();
    if (!mTransport || now - mPingSentMs < 500)
    {
        return;
    }
    mPingSentMs = now;
    BitWriter& w = mWriter;
    w.Clear();
    w.Bits(kMsgPing, 8);
    w.Bits((uint32_t)now, 32);
    w.Bits(std::min<uint32_t>(mPingMs, kPingMax), 16);
    mTransport->Send(0, kChannelUnreliable, w.Data().data(), w.ByteCount(), false);
    mTransport->Flush();
}

void net::Client::StartBot()
{
    mBot = CreateBotBrain(mConfig.bot);
    mNavMap.reset(new engine::NavMap());
    engine::BuildNavMap(*mNavMap);
    LabelNavParts(*mNavMap);
    if (Env().navDump)
    {
        engine::DumpNavMap(*mNavMap, Env().navDump);
    }
}

// This frame's input: the controls', the recording's, or the bot's. First thing: a restore would overwrite the game's
// input buffers
uint32_t net::Client::ChooseInput(uint32_t recordedInput)
{
    uint32_t local = mReplay ? recordedInput : engine::LocalInput();
    if (!mConfig.bot.empty() && engine::GameRunning())
    {
        [[maybe_unused]] const alloc::Exempt brain;
        if (!mBot)
        {
            StartBot();
        }
        FillBotView(mBotView, mReceived[mLatestTick % kRing], mSlot, mFrame, mNavMap.get());
        if (mBotPickups.empty() || mFrame % 300 == 0)
        {
            engine::WeaponPickups(mBotPickups);
        }
        mBotView.pickups = &mBotPickups;
        // The keyboard's key events go with a bot's controls: Escape and the leave prompt, the chat (GTA2_INPUT in tests)
        const uint32_t bot = mBot ? mBot->Think(mBotView) : 0;
        const bool idle = mTick >= Env().botIdleFrom && mTick < Env().botIdleTo;
        local = (idle ? 0 : bot) | (local & kKeyEventBits);
    }
    local &= 0x3FFFFF;
    if (((local >> 12) & 0x1FF) > 0xFF) // no key (a replay's or GTA2_INPUT's): KeyboardLayout::GetKey's table has 256
    {
        local &= ~kKeyEventBits;
    }
    // F12, or the key under Esc (` or §: keyboards without F12), keys the game doesn't use (here as their DirectInput
    // codes and the key-down bit: Source/input_bits.hpp), mark the moment, in play and in its replay alike
    const uint32_t kKeyDown = 0x200000, kMarkF12 = 0x58, kMarkGrave = 0x29; // DIK_F12, DIK_GRAVE
    const uint32_t key = (local >> 12) & 0x1FF;
    if ((local & kKeyDown) && (key == kMarkF12 || key == kMarkGrave))
    {
        if (mFrame != mMarkFrame + 1) // held: one mark
        {
            printf("net: mark %d at frame %u, tick %u\n", ++mMarks, mFrame, mTick);
        }
        mMarkFrame = mFrame;
    }
    // Escape, and every key while the pause menu shows, are this client's: the menu, over the game going on (MenuKey).
    // Neither the game here nor the server gets them: the game's own pause and quit prompt are on its player, which the
    // snapshots and resimulations set again, and the server's quit ended everyone's game. While the menu shows the
    // player stands still: no controls go. While a chat line is typed, Escape is the line's (dropped: the game has no
    // use for it there)
    const uint32_t kKeyBits = 0x1FF000, kEscape = 0x01; // DIK_ESCAPE
    const bool menu = engine::MenuOpen();
    const bool chatting = !menu && engine::TakeLocalChat().chatting;
    if (!mReplay && (local & kKeyDown) && (key == kEscape || menu))
    {
        if ((mFrame != mMenuKeyFrame + 1 || key != mMenuKey) && !chatting) // held: once
        {
            engine::MenuKey(key, engine::TypedChar(local));
        }
        mMenuKeyFrame = mFrame;
        mMenuKey = key;
        local &= ~(kKeyDown | kKeyBits);
    }
    if (!mReplay && engine::MenuOpen())
    {
        local = 0;
    }
    ActOnMenu();
    if (!mReplay && (local & kKeyDown))
    {
        CompleteChat(local, key);
        RoundKeys(local, key);
    }
    if (InputsHeld(engine::CurrentRound().phase))
    {
        local &= kKeyEventBits; // as the server has it: held in the results and the countdown, the chat goes on
    }
    mProbe.Input(mFrame, local);
    return local;
}

void net::Client::ActOnMenu()
{
    switch (engine::TakeMenuChoice())
    {
        case engine::kMenuLeave:
            printf("net: frame %u, left the game\n", mFrame);
            LeaveToMenu("");
            break;
        case engine::kMenuReady:
            SendCommand("/ready");
            break;
        case engine::kMenuYes:
            SendCommand("/yes");
            break;
        case engine::kMenuNo:
            SendCommand("/no");
            break;
        default:
            break;
    }
}

// For the test log: the deaths this game carried out, and how often it had a player in or out of a car otherwise than
// the newest snapshot
void net::Client::CountTestStats()
{
    mWasWasted.resize(mRemote.size());
    mLocalDeaths.resize(mRemote.size());
    for (size_t i = 0; i < mRemote.size(); i++)
    {
        const bool w = engine::PlayerWasted((int)i);
        mLocalDeaths[i] += w && !mWasWasted[i];
        mWasWasted[i] = w;
    }
    for (const EntityState& e : mReceived[mLatestTick % kRing].entities)
    {
        int p = 0;
        uint32_t b = 0;
        if (engine::PlayerOf(e, &p, &b))
        {
            mStats.carFrames++;
            mStats.carMismatch += (engine::PlayerCarId(e) != 0) != engine::PlayerInCar(p);
        }
    }
}

// The last tick run: saved, and what it showed
void net::Client::RecordTick()
{
    mTick++;
    engine::SaveGame(*mSaves[mTick % kSaves], mTick);
    mStale[mTick % kSaves] = false;
    TickRecord& rec = mHist[mTick % kRing];
    engine::PlayerPosition(mSlot, &rec.predX, &rec.predY);
    rec.shownTick = 0; // until RecordShown
}

void net::Client::HandleEvents(const TransportEvent* events, size_t count)
{
    for (const TransportEvent& e : std::span(events, count))
    {
        if (e.type == TransportEvent::kReceive && e.channel == kChannelUnreliable)
        {
            BitReader r(e.data.data(), e.data.size());
            const uint32_t type = r.Bits(8);
            if (type == kMsgSnapshot)
            {
                OnSnapshot(r);
            }
            else if (type == kMsgSnapshotPart)
            {
                OnSnapshotPart(r);
            }
            else if (type == kMsgPings)
            {
                Pings pings;
                if (ReadPings(r, pings))
                {
                    mPings = pings;
                }
            }
        }
        else if (e.type == TransportEvent::kReceive)
        {
            BitReader r(e.data.data(), e.data.size());
            const uint32_t type = r.Bits(8);
            Welcome welcome;
            Reject reject;
            if (type == kMsgMapChange)
            {
                OnMapChange(r);
            }
            else if (type == kMsgWelcome && std::holds_alternative<link::Lost>(mConnection) && ReadWelcome(r, welcome))
            {
                Rejoined(welcome);
            }
            else if (type == kMsgNotice)
            {
                std::string text;
                if (ReadText(r, text))
                {
                    engine::ShowHudMessage(engine::PadMode() ? PadNotice(text).c_str() : text.c_str());
                    printf("net: frame %u, notice: %s\n", mFrame, Printable(text).c_str());
                }
            }
            else if (type == kMsgReject && Online() && ReadReject(r, reject))
            {
                printf("net: frame %u, the server put us out: %s\n", mFrame, Printable(reject.reason).c_str());
                const bool shown = reject.reason == "kicked by vote" || reject.reason == "the server closed" || reject.reason == "a player took your slot";
                LeaveToMenu(shown ? reject.reason.c_str() : "the server put us out");
            }
            else if (type == kMsgReject && !Online() && ReadReject(r, reject))
            {
                printf("net: frame %u, the server won't have us back: %s\n", mFrame, Printable(reject.reason).c_str());
                if (reject.reason != "the server is full")
                {
                    LeaveToMenu(Printable(reject.reason).c_str()); // another build, kicked: no use trying again
                    return;
                }
                mTransport.reset(); // and try again: it may be full only for now
            }
        }
        else if (e.type == TransportEvent::kConnect && !Online() && mTransport)
        {
            SendHello();
            mConnection = link::Next(mConnection, link::Connected{}, NowMs());
        }
        else if (e.type == TransportEvent::kDisconnect)
        {
            if (Online())
            {
                printf("net: frame %u, lost the server\n", mFrame);
                std::fill(mRemote.begin(), mRemote.end(), 0u); // the others stand still meanwhile
                mKnown = ForwardedInputs();
            }
            mConnection = link::Next(mConnection, link::Dropped{}, NowMs());
            mTransport.reset();
        }
    }
}

// The server's next map: this game ends at the server's end tick, as the server's does, and the next starts on it
void net::Client::OnMapChange(BitReader& r)
{
    MapChange m;
    if (ReadMapChange(r, m))
    {
        // Not synced, our ticks don't run: at once
        const uint32_t end = IsSynced() ? std::min(m.endTick, mTick + kMaxMapChangePause) : 0;
        ChangeGame(m.map, m.gmp, m.sty, m.scr, m.print, m.game, m.players, m.slot, end);
    }
}

bool net::Client::ChangeGame(const std::string& map, const std::string& gmp, const std::string& sty, const std::string& scr, const MapPrint& print,
                             int game, int players, int slot, uint32_t endTick)
{
    std::string missing;
    if (players <= slot)
    {
        missing = "the server's next game has " + std::to_string(players) + " players, not enough for us (player " + std::to_string(slot) + ")";
    }
    if (!missing.empty() || !PlainNames(BadMapName(map, gmp, sty, scr), "the server", &missing) || !HaveMap(gmp, sty, scr, &missing) || !SameMap(map, gmp, sty, scr, print, &missing) ||
        !PlayableMap(map, gmp, &missing))
    {
        printf("net: frame %u, %s\n", mFrame, missing.c_str());
        SendLeave(missing);
        LeaveToMenu(missing.c_str());
        return false;
    }
    printf("net: frame %u, tick %u (%lld ms), the next map: %s%s\n", mFrame, mTick, NowMs(), scr.c_str(), slot != mSlot ? (", as player " + std::to_string(slot)).c_str() : "");
    engine::ChangeMap(gmp, sty, scr, players, slot, mTick, endTick);
    mNextSlot = slot;
    mScr = scr;
    mMapTitle = MapTitle(map);
    mServerGame = game; // from now on: the old game's snapshots would put its things into the next map's
    return true;
}

// Every snapshot and part had, their storage kept
void net::Client::ForgetSnapshots()
{
    for (Snapshot& s : mReceived)
    {
        s.tick = 0;
        s.entities.clear();
    }
    for (std::optional<Assembly>& p : mParts)
    {
        p.reset();
    }
}

void net::Client::StartOver()
{
    mGeneration = engine::GameGeneration();
    mSlot = mNextSlot;
    mSync = Unsynced{};
    mWarning.Reset();
    mNewSnapshot = false;
    mTakenTick = 0;
    // The old game ran on through the map change's pause into the new one's first ticks: its inputs (sent as commands
    // again), predicted positions and shown entities are not this game's
    for (TickRecord& rec : mHist)
    {
        rec = TickRecord();
    }
    ForgetSnapshots();
    mRemote.assign(engine::PlayerCount(), 0); // the new game's players
    mRemoteSeen.assign(engine::PlayerCount(), 0);
    mKnown = ForwardedInputs();
    mKnownTick = 0;
    mBot.reset(); // and its map of the old one
    mNavMap.reset();
    mGameStartMs = NowMs();
    mGameJumps = mGameCatchUps = 0;
    printf("net: frame %u, tick %u (%lld ms), a new game\n", mFrame, mTick, *mGameStartMs);
    engine::PrintSoundDiag(("frame " + std::to_string(mFrame) + ", the new game").c_str());
}

// Not running ahead of the server (yet, or any more), or far off: jump to where we should be
bool net::Client::Saved(uint32_t tick) const
{
    const engine::SavedWorld* saved = tick <= mTick && tick + kSaves > mTick ? mSaves[tick % kSaves].get() : NULL;
    return saved && saved->valid && saved->tick == tick && engine::Restorable(*saved);
}

// Our commands came late: the ticks they lack, as live ticks with the input held now (sent as commands for them), each
// saved, as the frame loop runs a few steps at once after a stall
void net::Client::FastForward(int ticks)
{
    const uint32_t local = mHist[mTick % kRing].tick == mTick ? mHist[mTick % kRing].buttons : 0;
    PerPlayer<uint32_t> buttons;
    buttons.resize(mRemote.size());
    for (int i = 0; i < ticks; i++)
    {
        for (size_t p = 0; p < buttons.size(); p++)
        {
            buttons[p] = (int)p == mSlot ? local : PredictedInput((int)p, mTick + 1); // as a live tick would have them
        }
        SetNextInputs(local);
        engine::ResimTick(buttons.data(), (int)buttons.size());
        RecordTick();
    }
    Synced& synced = std::get<Synced>(mSync); // FastForward follows a reconcile of a synced game only (TakeSnapshot)
    synced.slackKnown = false; // until a snapshot answers commands for the new ticks
    synced.jumpTick = mTick;
    mStats.fastForwards++;
    mGameCatchUps++;
    mWarning.OnCatchUp(NowMs());
    printf("net: frame %u, our commands came late: %d ticks run at once\n", mFrame, ticks);
}

void net::Client::Resync(const Snapshot& snap)
{
    const Synced* was = std::get_if<Synced>(&mSync);
    const int off = SlackKnown() ? mSlack - 2 : 0;
    const uint32_t before = mTick;
    const bool back = was && mLatestTick <= mTick && off > 0;
    mTick = !was || mLatestTick > mTick ? mLatestTick + Lead() : mTick - off;
    if (was)
    {
        mStats.jumps++;
        mGameJumps++;
        mWarning.OnCatchUp(NowMs());
        printf("net: frame %u, a jump to tick %u (our commands %d ticks off two early)\n", mFrame, mTick, off);
    }
    else
    {
        printf("net: frame %u, synced at tick %u, server %u (%lld ms, %lld after this game's start)\n", mFrame, mTick, snap.tick, NowMs(),
               mGameStartMs ? NowMs() - *mGameStartMs : 0);
    }
    // The slack unknown until a snapshot answers commands for the new ticks. Back: the server keeps the newest command
    // it had, ours from before the jump, and its slack would have us jump back again: known once our commands go past
    // those
    mSync = Synced{was ? was->frame : mFrame, back ? before + 1 : mTick, false};
    mTakenAt = mTick;
    for (size_t i = 0; i < mSaves.size(); i++)
    {
        mSaves[i]->valid = false;
    }
    engine::Apply(snap);
    engine::ApplyScores(snap);
    if (mTick > snap.tick && mTick - snap.tick < (uint32_t)kSaves)
    {
        engine::ResimFrom(snap.tick); // on to our tick: the saves from here on are worlds of their ticks
        Resimulate(snap.tick);
    }
}

// When time is short, on the HUD (who won is the server's notice)
void net::Client::AnnounceRound()
{
    const engine::Round& now = engine::CurrentRound();
    FixedText<32> line;
    if (now.number == mRound.number && now.secondsLeft < mRound.secondsLeft && (now.secondsLeft == 60 || now.secondsLeft == 10))
    {
        line.Format("%d seconds left", now.secondsLeft);
    }
    if (!line.empty())
    {
        engine::ShowHudMessage(line.c_str());
        printf("net: frame %u, %s\n", mFrame, line.c_str());
    }
    mRound = now;
}

void net::Client::TakeSnapshot()
{
    const Snapshot& snap = mReceived[mLatestTick % kRing];
    const int game = engine::SnapshotGame(snap);
    if (!mServerGame && game >= 0)
    {
        mServerGame = game;
    }
    if ((mServerGame && game != *mServerGame) || engine::MapChangePending())
    {
        mNewSnapshot = false; // the old map's (the server's pause, or this game ending): not for this one
        return;
    }
    // How far our commands are from two ticks early. ENet's round trip doesn't see a link conditioner, and the server's
    // word is better anyway: it says which tick's command it had last. Late by a few ticks: the snapshot reconciles on
    // its save and the ticks the commands lack are run at once, so the saves go on; else a jump (Resync), which loses
    // every save and with them the prediction until snapshots of the new ticks come. Far ahead is paced back slowly
    const int off = SlackKnown() ? mSlack - 2 : 0;
    mTakenAt = mTick; // before the resimulation: its ticks have this snapshot's news
    // Late and still coming: a link's stall stops our commands, so running ahead then gains nothing, and once it ends they
    // come at once, on time again. Caught up only when that lasts; a stall's lost inputs are left to the reconcile
    const bool late = IsSynced() && mLatestTick <= mTick && off < -3 && mCmdsCame;
    mLateSince = !late ? std::nullopt : mLateSince && *mLateSince <= mLatestTick ? mLateSince : std::optional<uint32_t>(mLatestTick);
    const bool behind = late && mLatestTick - *mLateSince >= kLatePatience;
    if (!mProbe.Alone() && behind && -off <= kMaxFastForward && Saved(mLatestTick))
    {
        Reconcile(snap);
        FastForward(-off);
    }
    else if (!mProbe.Alone() && (!IsSynced() || mLatestTick > mTick || behind || off > kMaxAhead))
    {
        Resync(snap);
    }
    else
    {
        Reconcile(snap);
    }
    mTakenTick = mLatestTick;
    mNewSnapshot = false;
    if (mFrame % 300 == 0 || mFrame < 3)
    {
        PrintStats(snap);
    }
}

void net::Client::PrintStats(const Snapshot& snap)
{
    mProbe.PrintStats(mFrame);
#ifdef REG2CLIENT_ALLOC_CHECK
    printf("net: frame %u, %llu heap allocations in the steady state so far\n", mFrame, (unsigned long long)alloc::Count());
#endif
    int cars = 0, peds = 0;
    float drift = 0;
    engine::ReplicaStats(snap, &cars, &peds, &drift);
    const Stats& st = mStats;
    // Until the server answers our commands for the ticks since the sync, its slack is about older ones (none at a join)
    FixedText<32> slack;
    if (SlackKnown())
    {
        slack.Format("%d ticks early", mSlack);
    }
    else
    {
        slack.Set("not answered yet");
    }
    printf("net: frame %u, tick %u (server %u, our commands %s), %zu entities (%d cars, %d peds), %u snapshots reconciled "
           "(%u changed, %u unchanged), %.1f ticks resimulated each, prediction error up to %.2f blocks, cars and peds shown %.2f blocks off (up to %.2f)\n",
           mFrame, mTick, mLatestTick, slack.c_str(), snap.entities.size(), cars, peds, st.reconciles, st.changed, st.reconciles - st.changed,
           st.reconciles ? (float)st.resimTicks / st.reconciles : 0.0f,
           st.maxError, st.shownErrorCount ? (float)(st.shownErrorSum / st.shownErrorCount) : 0.0f, st.shownErrorMax);
    printf("net: frame %u, players shown off the server's: the others %.3f blocks on average (up to %.2f), ourselves %.3f (up to %.2f)\n",
           mFrame, st.others.Mean(), st.others.max, st.self.Mean(), st.self.max);
    if (st.reconciles)
    {
        printf("net: frame %u, a reconciliation takes %.2f ms on average (worst %.2f): restore and apply %.2f, %.1f ticks resimulated %.2f, "
               "their saves %.2f\n",
               mFrame, (st.restoreUs + st.resimUs + st.saveUs) / st.reconciles / 1000, st.reconcileWorstUs / 1000, st.restoreUs / st.reconciles / 1000,
               (float)st.resimTicks / st.reconciles, st.resimUs / st.reconciles / 1000, st.saveUs / st.reconciles / 1000);
    }
    if (st.jumps || st.fastForwards || st.plainApplies || st.staleRestores)
    {
        printf("net: frame %u, %u jumps, %u catch-ups at once, %u snapshots taken without their save, %u on a save from before a correction\n",
               mFrame, st.jumps, st.fastForwards, st.plainApplies, st.staleRestores);
    }
    printf("net: frame %u, frags/deaths(health)", mFrame);
    for (const EntityState& e : snap.entities) // as Scoreboard(snap) has them, without its string
    {
        int p = 0;
        uint32_t b = 0;
        if (engine::PlayerOf(e, &p, &b))
        {
            printf(" %d:%d/%d(%d)@%.0f,%.0f", p, engine::PlayerFrags(e), engine::PlayerDeaths(e), engine::PlayerHealth(e), engine::Blocks(e.f[0]),
                   engine::Blocks(e.f[1]));
        }
    }
    printf("; deaths shown here:");
    for (int deaths : mLocalDeaths)
    {
        printf(" %d", deaths);
    }
    printf("\n");
    if (!mReplay) // a replay has no network
    {
        printf("net: frame %u, ping %u ms (ENet's %u)\n", mFrame, mPingMs, mRtt);
    }
    int poolCars = 0, poolPeds = 0, poolChars = 0, sent = 0, driven = 0, same = 0, traffic = 0, trafficHere = 0;
    engine::PrintReplicaLog();
    FixedText<32> when;
    when.Format("frame %u", mFrame);
    engine::PrintSoundDiag(when.c_str());
    engine::PoolUse(&poolCars, &poolPeds, &poolChars);
    engine::DriverStats(snap, &sent, &driven, &same);
    engine::TrafficDriverStats(snap, &traffic, &trafficHere);
    printf("net: frame %u, drivers: %d peds in the snapshot, %d of their cars driven here, %d by the same ped; %d traffic cars, %d "
           "with the traffic driver here\n",
           mFrame, sent, driven, same, traffic, trafficHere);
    int sprites = 0, shapes = 0, unheld = 0;
    engine::ShapeUse(&sprites, &shapes, &unheld);
    printf("net: frame %u, this game has %d cars, %d peds, %d chars, %d sprites, %d of 5031 sprite shapes (%d held by no sprite); in "
           "or out of a car differently from the newest snapshot: %.1f%% of player frames\n",
           mFrame, poolCars, poolPeds, poolChars, sprites, shapes, unheld, st.carFrames ? 100.0 * st.carMismatch / st.carFrames : 0.0);
    if (mBot)
    {
        [[maybe_unused]] const alloc::Exempt brain;
        printf("net: frame %u, bot %s\n", mFrame, mBot->Describe().c_str());
    }
    st.players.Print(mFrame, "players");
    st.cars.Print(mFrame, "cars");
    st.carsView[0].Print(mFrame, "cars in view");
    st.carsView[1].Print(mFrame, "cars beyond the view");
    for (int v = 0; v < 2; v++)
    {
        printf("net: frame %u, cars and peds %s shown %.3f blocks off (up to %.2f, %u compared)\n", mFrame, v ? "beyond the view" : "in view",
               st.shownViewCount[v] ? (float)(st.shownViewSum[v] / st.shownViewCount[v]) : 0.0f, st.shownViewMax[v], st.shownViewCount[v]);
    }
    mStats = Stats();
}

// Our ticks at the server's measured rate, slower or faster as our commands are early or late (pacing.hpp)
int net::Client::PacedTickUs()
{
    const int us = mPacer.NextUs(SlackKnown());
    if (Env().paceLog && mTick % 30 == 0)
    {
        printf("net: frame %u, pace: our commands %d ticks early (%.2f on average%s), the server's tick %.2f ms, ours %.2f ms\n", mFrame,
               mSlack, mPacer.SlackAverage(), mPacer.SlackKnown() ? "" : ", not counted", mPacer.ServerTickUs() / 1000, us / 1000.0);
    }
    return us;
}

// The next tick's inputs: ours (predicted and sent), the others' last known
void net::Client::SetNextInputs(uint32_t local)
{
    const uint32_t next = mTick + 1;
    mHist[next % kRing].tick = next;
    mHist[next % kRing].buttons = local;
    mHist[next % kRing].typed = engine::TypedChar(local);
    for (size_t i = 0; i < mRemote.size(); i++)
    {
        engine::SetPlayerInput((int)i, (int)i == mSlot ? local : PredictedInput((int)i, next));
    }
}

// The commands for the last ticks, consecutive, up to the next one
void net::Client::SendCommands()
{
    const uint32_t next = mTick + 1;
    InputCmd cmds[kMaxCmdsPerPacket];
    int n = 0;
    for (uint32_t t = next >= (uint32_t)kMaxCmdsPerPacket ? next - kMaxCmdsPerPacket + 1 : 1; t <= next; t++)
    {
        if (mHist[t % kRing].tick == t)
        {
            cmds[n].tick = t;
            cmds[n].buttons = mHist[t % kRing].buttons;
            cmds[n].typed = mHist[t % kRing].typed;
            n++;
        }
        else
        {
            n = 0; // only consecutive ticks
        }
    }
    if (mTransport)
    {
        BitWriter& w = mWriter;
        w.Clear();
        // The ack is the newest snapshot this game took, not the newest that came: loading the next map, the client
        // ignores the new game's snapshots, and an ack of them would count it in and start the countdown unseen
        WriteCommands(w, mTakenTick, cmds, n);
        mTransport->Send(0, kChannelUnreliable, w.Data().data(), w.ByteCount(), false);
        mTransport->Flush();
    }
}

void net::Client::Reconnect()
{
    const long long now = NowMs();
    if (link::GaveUp(mConnection, now))
    {
        printf("net: frame %u, no answer from the server after %d attempts\n", mFrame, std::get<link::Lost>(mConnection).attempts);
        LeaveToMenu("lost the server");
        return;
    }
    if (mTransport || !link::AttemptDue(mConnection, now))
    {
        return; // connecting (the hello follows its kConnect: HandleEvents), or not yet
    }
    mConnection = link::Next(mConnection, link::Attempt{}, now);
    printf("net: frame %u, connecting to %s:%u again (attempt %d)\n", mFrame, mConfig.host.c_str(), mConfig.port,
           std::get<link::Lost>(mConnection).attempts);
    std::string error;
    mTransport.reset(CreateClientTransport(mConfig.host.c_str(), mConfig.port, &error));
    if (mTransport && mConfig.link.Any())
    {
        mTransport.reset(CreateConditioner(mTransport.release(), mConfig.link));
    }
}

// Back in: the same game goes on from the server's next snapshot, if it is the same server's run (a restarted one has
// another game, whatever its map) and it has us as the same player on the same map
void net::Client::Rejoined(const Welcome& welcome)
{
    if (welcome.session != mSession)
    {
        printf("net: frame %u, the server was restarted: its game isn't this one\n", mFrame);
        LeaveToMenu("the server was restarted");
        return;
    }
    // The server's game went on to another (a round's fresh game, another map) while we were away: that one here too,
    // in the slot it has us in (a map change renumbers them)
    const bool otherGame = welcome.scr != mScr || (mServerGame && welcome.game != *mServerGame);
    if (welcome.version != kProtocolVersion || (!otherGame && welcome.slot != mNextSlot))
    {
        printf("net: frame %u, the server has us back as player %d, not %d: start the game again to play on\n", mFrame, welcome.slot, mNextSlot);
        LeaveToMenu("the server has us back as another player");
        return;
    }
    if (otherGame && !ChangeGame(welcome.map, welcome.gmp, welcome.sty, welcome.scr, welcome.print, welcome.game, welcome.players, welcome.slot, 0))
    {
        return;
    }
    printf("net: frame %u, back in as player %d\n", mFrame, welcome.slot);
    mToken = welcome.token; // a new one if the server had forgotten us
    mConfig.name = welcome.name;
    mConnection = link::Next(mConnection, link::Welcomed{}, NowMs());
    mSync = Unsynced{};
    mNewSnapshot = false;
    mLatestTick = 0;
    mServerGame = welcome.game;
    mLastSnapshotMs = NowMs();
    mWarning.Reset();
    ForgetSnapshots();
}

// While a round is played: its clock and goal ("9:42   FIRST TO 10"), a line of its own; empty otherwise
void net::Client::RoundCorner(engine::OverlayLine& out) const
{
    out.Clear();
    const engine::Round& r = engine::CurrentRound();
    if (r.phase != kPhasePlaying || !Online())
    {
        return;
    }
    if (r.secondsLeft > 0)
    {
        out.Format("%d:%02d", r.secondsLeft / 60, r.secondsLeft % 60);
    }
    if (mFragLimit > 0 && mGameType != 3)
    {
        out.Format("%sFIRST TO %s%d", out.empty() ? "" : "   ", mGameType == 2 ? "$" : "", mFragLimit);
    }
    if (!out.empty())
    {
        out.Append("\n");
    }
}

void net::Client::ShowStatus()
{
    const long long now = NowMs();
    if (now - mPingShownMs >= 1000) // a number that holds still long enough to read
    {
        mPingShown = mPingMs;
        mPingShownMs = now;
        if (Env().stats)
        {
            // The server sends a snapshot every tick: the ones missing since the last second are lost (or came too late)
            const uint32_t sent = mLink.fromTick && mLatestTick > mLink.fromTick ? mLatestTick - mLink.fromTick : 0;
            const uint32_t lost = sent > mLink.snapshots ? sent - mLink.snapshots : 0;
            mLinkShown.Clear();
            mLinkShown.Format("loss %u%%  snap %u/s  ahead %d  resim %.1f\n", sent ? (lost * 100 + sent / 2) / sent : 0, mLink.snapshots,
                              (int)(mTick - mLatestTick), mLink.reconciles ? (float)mLink.resimTicks / mLink.reconciles : 0.0f);
            mLink = LinkStats();
            mLink.fromTick = mLatestTick;
        }
    }
    const char* centre = std::visit(
        [&](const auto& state) -> const char* {
            using S = std::decay_t<decltype(state)>;
            if constexpr (std::is_same_v<S, link::Left>)
            {
                return "";
            }
            else if constexpr (std::is_same_v<S, link::Online>)
            {
                return IsSynced() && now - mLastSnapshotMs > kStallMs ? "Connection interrupted" : "";
            }
            else
            {
                return "Lost the server, reconnecting";
            }
        },
        mConnection);
    FixedText<256> corner;
    engine::OverlayLine round;
    RoundCorner(round);
    corner.Set(round.c_str());
    if (Online() && mPingShown)
    {
        corner.Append(mLinkShown.c_str());
        corner.Format("ping %u", mPingShown);
    }
    engine::SetNetStatus(corner.c_str(), centre);
    const LinkLevel level = HasLeft() ? kLinkGood : mWarning.Update(now, Online(), IsSynced(), mPingMs);
    if (level != mWarningShown)
    {
        printf("net: frame %u, link warning %d (ping %u, usual %u)\n", mFrame, (int)level, mPingMs, mWarning.Baseline());
        mWarningShown = level;
    }
    engine::SetNetWarning(level);
}

void net::Client::SendLeave(const std::string& why)
{
    if (mTransport)
    {
        BitWriter w;
        WriteText(w, kMsgLeave, why);
        mTransport->Send(0, kChannelReliable, w.Data().data(), w.ByteCount(), true);
        mTransport->Flush();
        // A disconnect after it, not at once: the server drops what came with an abrupt one (enet_peer_reset_queues)
        mTransport->Disconnect(0);
        TransportEvent e;
        for (const long long until = NowMs() + 500; NowMs() < until && !(mTransport->Poll(e) && e.type == TransportEvent::kDisconnect);)
        {
            mTransport->Flush();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

void net::Client::Leave()
{
    mTransport.reset(); // its destructor disconnects (enet_peer_disconnect_now)
}

void net::Client::LeaveToMenu(const char* why)
{
    mConnection = link::Next(mConnection, link::Leave{}, NowMs()); // no reconnecting
    mLeftWhy = why;
    Leave();
    engine::LeaveForMenu(); // and the frontend's network page (port/net/net_main.cpp, LeaveNetworkGame)
}

void net::Client::Frame()
{
    using Clock = std::chrono::steady_clock;
    static Clock::time_point sLast;
    const Clock::time_point start = Clock::now();
    const double reconcileUs = mStats.restoreUs + mStats.resimUs + mStats.saveUs;
    const uint32_t resimTicks = mStats.resimTicks;
    {
        const alloc::Scope scope("Frame", Steady());
        Step();
    }
    if (Env().frameLog)
    {
        const auto us = [](Clock::time_point a, Clock::time_point b) {
            return (long)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count();
        };
        printf("net: FRAME %u tick %u cycle %u: since the last %ld us, step %ld us, reconcile %.0f us, %u ticks resimulated\n", mFrame, mTick,
               engine::GameCycle(), us(sLast, start), us(start, Clock::now()), mStats.restoreUs + mStats.resimUs + mStats.saveUs - reconcileUs,
               mStats.resimTicks - resimTicks);
        sLast = start;
    }
    engine::GuardPeds(); // again: the snapshot this frame applied comes before the next tick
}

// Synced a while, on a map no change is pending for: nothing is set up any more, every buffer has its size
bool net::Client::Steady() const
{
    const uint32_t kSettleFrames = 90;
    const Synced* synced = std::get_if<Synced>(&mSync);
    return Online() && synced && !mReplay && mFrame >= synced->frame + kSettleFrames && !engine::MapChangePending();
}

void net::Client::AfterTick()
{
    const alloc::Scope scope("AfterTick", Steady());
    engine::GuardFatalPhases(); // a fatal throw of the frame's last tick is drawn knocked down
    engine::AnchorAttachments(); // the frame is drawn next
    engine::ShotVisFrame();
    mProbe.FrameEnd();
    mProbe.Comfort(mFrame, mTick + 1, mSlot, IsSynced() && Online()); // the tick just run: RecordTick counts it next frame
}

void net::Client::Step()
{
    mFrame++;
    engine::KeepMapChange(mTick);
    if (engine::GameGeneration() != mGeneration)
    {
        StartOver();
    }
    mProbe.Frame(mFrame, mRemote);
    uint32_t recordedInput = 0;
    static int sOn = Env().replayOn;
    const TransportEvent* events = nullptr;
    size_t count = 0;
    if (!TakeEvents(&events, &count, &recordedInput) && sOn-- <= 0)
    {
        printf("net: the replay ends at frame %u\n", mFrame);
        fflush(stdout);
        _Exit(0); // not exit: its destructors ran under the audio and GL threads still going (freed memory read on Linux)
    }
    const uint32_t local = ChooseInput(recordedInput);
    if (mRecorder)
    {
        mRecorder->Frame(mFrame, mRtt, local, events, count);
    }
    engine::ClientModeFrame();
    if (mRemote.empty()) // the first frame: the join's game has its players
    {
        mRemote.assign((size_t)engine::PlayerCount(), 0);
        mRemoteSeen.assign((size_t)engine::PlayerCount(), 0);
    }
    CountTestStats();
    mProbe.AfterTick();
    if (IsSynced())
    {
        RecordTick();
    }
    HandleEvents(events, count);
    mEventCount = 0;
    if (!mReplay)
    {
        ShowStatus();
        ShowRound();
        WatchChat();
        KeepChatLines();
        mProbe.Say(mFrame, Online(), [this](const std::string& command) { SendCommand(command.c_str()); });
        BotRound();
    }
    if (!Online())
    {
        if (std::holds_alternative<link::Lost>(mConnection))
        {
            Reconnect();
        }
        SetNextInputs(local); // the game goes on here meanwhile: ours, the others' standing still
        return;
    }
    if (mNewSnapshot)
    {
        TakeSnapshot();
        AnnounceRound();
    }
    const Synced* synced = std::get_if<Synced>(&mSync);
    if (synced && mFrame == synced->frame + 90)
    {
        printf("net: frame %u, 90 frames after the sync: tick %u, server %u, our commands %d ticks early; %u jumps, %u catch-ups at once since\n", mFrame,
               mTick, mLatestTick, synced->slackKnown ? mSlack : -99, mGameJumps, mGameCatchUps);
    }
    if (synced)
    {
        RecordShown();
    }
    mProbe.Jerk(mFrame, mSlot, synced, mReceived[mLatestTick % kRing], mReceived[(mLatestTick - 1) % kRing]);
    engine::SetTickMs(mTickMs); // every frame: a restore brings back the game's tick length too
    engine::SetPaceUs(mReplay ? 0 : PacedTickUs()); // the server's tick length in the game, only the wait paced
    SetNextInputs(local);
    if (synced)
    {
        SendCommands();
    }
    if (!mReplay)
    {
        SendPing();
    }
}

// --- The round flow, a client's part (port/docs/netcode.md, "Playing") ---

void net::Client::SendCommand(const char* text)
{
    if (mReplay || !mTransport || !Online())
    {
        return;
    }
    BitWriter& w = mWriter;
    w.Clear();
    WriteText(w, kMsgCommand, text);
    mTransport->Send(0, kChannelReliable, w.Data().data(), w.ByteCount(), true);
    printf("net: frame %u, command %s\n", mFrame, text);
}

// F1 in the warmup (ready), else while a vote is open (yes); Y or N, as the keyboard's layout types them, while a vote
// is open; in the results, the number keys, or Up, Down and Enter, choose the next map. A gamepad's d-pad and A in the
// results are the arrows and Enter (SetRoundPad); its ready and votes are the pause menu's. Not while typing a chat
// line, whose keys they are then. The keys go to neither the game here nor the server
void net::Client::RoundKeys(uint32_t& local, uint32_t key)
{
    const uint32_t kKeyDown = 0x200000, kKeyBits = 0x1FF000, kF1 = 0x3B; // DIK_F1
    const uint32_t kUp = 0xC8, kDown = 0xD0, kEnter = 0x1C, kPadEnter = 0x9C; // DIK_UP, DIK_DOWN, DIK_RETURN, DIK_NUMPADENTER
    const engine::Round& round = engine::CurrentRound();
    const int typed = tolower(engine::TypedChar(local) & 0xFF);
    const bool voteOpen = round.voteKind != kVoteNone && !(mSlot < kRoundSlots && ((round.voteYes | round.voteNo) >> mSlot & 1));
    const bool unready = round.phase == kPhaseWarmup && round.minPlayers && !(mSlot < kRoundSlots && (round.ready >> mSlot & 1));
    const bool ready = key == kF1 && (unready || (round.phase == kPhaseWarmup && round.minPlayers && !voteOpen));
    const bool yes = round.voteKind != kVoteNone && (typed == 'y' || (key == kF1 && !ready));
    const bool no = round.voteKind != kVoteNone && typed == 'n';
    const bool results = round.phase == kPhaseResults && !mMaps.empty();
    const bool move = results && (key == kUp || key == kDown);
    // In the results, 1-9 chooses the next map (DIK_1 is 2 .. DIK_9 is 10), Enter the one under the cursor
    uint32_t map = key >= 0x02 && key <= 0x0A && results && key - 1 <= mMaps.size() ? key - 1 : 0;
    map = results && (key == kEnter || key == kPadEnter) ? mMapCursor + 1 : map;
    if ((!ready && !yes && !no && !map && !move) || engine::TakeLocalChat().chatting)
    {
        return;
    }
    if (mFrame != mRoundKeyFrame + 1) // held: once
    {
        if (move)
        {
            mMapCursor = (mMapCursor + (key == kDown ? 1 : (uint32_t)mMaps.size() - 1)) % (uint32_t)mMaps.size();
        }
        else
        {
            FixedText<16> command(ready ? "/ready" : map ? "/map " : yes ? "/yes" : "/no");
            if (!ready && map)
            {
                command.Format("%u", map);
            }
            SendCommand(command.c_str());
        }
    }
    mRoundKeyFrame = mFrame;
    local &= ~(kKeyDown | kKeyBits);
}

// Tab in a chat line starting with '/': its last word completed (CompleteCommand), the options over the frame when
// several fit. The key goes to neither the game here nor the server; the others see the line as the server typed it
void net::Client::CompleteChat(uint32_t& local, uint32_t key)
{
    const uint32_t kKeyDown = 0x200000, kKeyBits = 0x1FF000, kTab = 0x0F; // DIK_TAB
    engine::LocalChat chat = engine::TakeLocalChat();
    if (key != kTab || !chat.chatting)
    {
        return;
    }
    local &= ~(kKeyDown | kKeyBits);
    std::string line;
    for (int i = 0; i < chat.length && i < 79; i++)
    {
        line += (char)(chat.text[i] & 0xFF);
    }
    std::vector<std::string> names, options;
    for (int i = 0; i < engine::PlayerCount(); i++)
    {
        if (engine::SlotInGame(i))
        {
            names.push_back(engine::PlayerName(i).c_str());
        }
    }
    const std::string done = CompleteCommand(line, mMaps, names, options);
    chat.length = (int)(done.size() < 78 ? done.size() : 78);
    for (int i = 0; i < 79; i++)
    {
        chat.text[i] = i < chat.length ? (short)(unsigned char)done[i] : 0;
    }
    engine::PutLocalChat(chat);
    if (!options.empty())
    {
        std::string list;
        for (const std::string& o : options)
        {
            list += (list.empty() ? "" : ",  ") + o;
        }
        engine::ShowHudMessage(list.c_str());
    }
}

void net::Client::WatchChat()
{
    const engine::LocalChat chat = engine::TakeLocalChat();
    if (mWasChatting && !chat.chatting)
    {
        char line[80] = {};
        for (int i = 0; i < chat.length && i < 79; i++)
        {
            line[i] = (char)(chat.text[i] & 0x7F);
        }
        const auto is = [&line](const char* word) {
            size_t i = 0;
            for (; word[i] && tolower((unsigned char)line[i]) == word[i]; i++)
            {
            }
            return !word[i] && !line[i];
        };
        if (is("/help"))
        {
            // Here, not the server's: the commands it takes, as chat lines (the chat shows engine::kChatLines)
            static const char* const kHelp[] = {"/ready: you are ready to play (in the warmup)", "/start: a vote to start the round now",
                                                "/map 2, or /map and its name: a vote for that map", "/kick and a name: a vote to kick that player",
                                                "/yes or /no: your vote"};
            static_assert(sizeof(kHelp) / sizeof(kHelp[0]) <= engine::kChatLines);
            for (const char* help : kHelp)
            {
                engine::AddChatLine(help);
            }
        }
        else if (line[0] == '/')
        {
            SendCommand(line);
        }
    }
    mWasChatting = chat.chatting != 0;
}

// A line ends in a received snapshot (a resimulated one would end it again); commands stay out
void net::Client::KeepChatLines()
{
    if (mLatestTick == mChatTick)
    {
        return;
    }
    mChatTick = mLatestTick;
    uint32_t chatting = 0;
    for (const EntityState& e : mReceived[mLatestTick % kRing].entities)
    {
        int p = 0;
        uint32_t b = 0;
        engine::ChatText line;
        if (!engine::PlayerOf(e, &p, &b) || p < 0 || p >= 32)
        {
            continue;
        }
        if (engine::PlayerChat(e, &line))
        {
            chatting |= 1u << p;
        }
        else if ((mChatting >> p & 1) && !line.empty() && line[0] != '/')
        {
            engine::OverlayLine said(engine::PlayerName(p).c_str());
            said.Append(": ");
            said.Append(line.c_str());
            engine::AddChatLine(said.c_str());
        }
    }
    mChatting = chatting;
}

void net::Client::ShowRound()
{
    const engine::Round& r = engine::CurrentRound();
    const Snapshot& snap = mReceived[mLatestTick % kRing];
    PerPlayer<ScoreRow> rows;
    for (const EntityState& e : snap.entities)
    {
        int p = 0;
        uint32_t b = 0;
        if (engine::PlayerOf(e, &p, &b))
        {
            rows.push_back(ScoreRow{p, engine::PlayerFrags(e), engine::PlayerDeaths(e), engine::TagSeconds(p), engine::PlayerPoints(e), engine::PlayerMoney(e)});
        }
    }
    // The results show the scores the round ended with: the game goes on meanwhile, and so do the frags. They stay up
    // through the map change's pause, till the next game starts. A round that ended with nobody in it has none to show
    const bool results = r.phase == kPhaseResults || (mResults && !mResults->empty() && engine::MapChangePending());
    if (r.phase == kPhaseResults && (!mResults || mResults->empty()))
    {
        mResults = rows;
    }
    else if (!results)
    {
        mResults.reset();
    }
    auto bits = [](unsigned v) {
        int n = 0;
        for (; v; v &= v - 1)
        {
            n++;
        }
        return n;
    };
    if (r.phase != kPhaseResults)
    {
        mMapCursor = 0;
    }
    engine::SetRoundPad(r.phase == kPhaseResults && !mMaps.empty());
    // The touch controls first: they may drive a virtual gamepad (reG2's), whose buttons aren't on the screen
    const bool touch = engine::TouchMode(); // no keys to name: its buttons, and chat commands
    const bool pad = !touch && engine::PadMode();
    engine::OverlayLine banner;
    const bool hidden = !Online() || engine::MenuOpen(); // the pause menu alone over the frame
    if (r.phase == kPhaseCountdown && !hidden && !results)
    {
        // Large, in the middle; 0: the server waits for everyone to load the map
        if (r.phaseLeft)
        {
            banner.Format("Round %d in %d", r.number, r.phaseLeft);
        }
        else
        {
            banner.Set("Waiting for players");
        }
    }
    engine::SetNetBanner(banner.c_str());
    engine::PanelLines& lines = mPanel;
    lines.clear();
    if (hidden)
    {
        // nothing: the connection's own lines show
    }
    else if (r.phase == kPhaseWarmup)
    {
        int in = 0, ready = 0; // the server's own bots left out, as the round flow counts
        for (const ScoreRow& row : rows)
        {
            const bool counts = PeerPing(row.slot) != -2;
            in += counts;
            ready += counts && row.slot < kRoundSlots && (r.ready >> row.slot & 1);
        }
        lines.push_back("Warmup");
        if (in < r.minPlayers)
        {
            lines.emplace_back().Format("Waiting for players: %d of %d", in, r.minPlayers);
        }
        else
        {
            engine::OverlayLine& line = lines.emplace_back();
            line.Format("%d of %d ready", ready, in);
            if (r.phaseLeft)
            {
                line.Format(", the round starts in %d s anyway", r.phaseLeft);
            }
        }
        if (mSlot < kRoundSlots && (r.ready >> mSlot & 1))
        {
            lines.push_back("You are ready");
        }
        lines.push_back(pad     ? "Start: ready   Back: scores"
                        : touch ? "Ready: say /ready in the chat   /help: the commands"
                                : "F1 ready   F10 chat   Esc menu   /help in the chat: the commands");
    }
    else if (results)
    {
        engine::OverlayLine& heading = lines.emplace_back();
        heading.Format("Round %d: ", r.number - 1);
        if (r.winner)
        {
            heading.Format("%s wins", engine::PlayerName(r.winner - 1).c_str());
        }
        else
        {
            heading.Append("a draw");
        }
        PerPlayer<ScoreRow> board = *mResults;
        const bool tag = mGameType == 3; // the longest "it" wins
        const bool points = mGameType == 2; // the most money wins
        std::sort(board.begin(), board.end(), [tag, points](const ScoreRow& a, const ScoreRow& b) {
            return tag ? a.tag > b.tag : points ? a.points > b.points : a.frags > b.frags;
        });
        lines.push_back("");
        // tables: the overlay lines up rows with tabs
        lines.push_back(tag ? "Player\tTime IT\tFrags\tDeaths" : points ? "Player\tPoints\tFrags\tDeaths" : "Player\tFrags\tDeaths");
        for (const ScoreRow& row : board)
        {
            engine::OverlayLine& line = lines.emplace_back();
            line.Format("%s\t", engine::PlayerName(row.slot).c_str());
            if (tag)
            {
                line.Format("%d:%02d\t", row.tag / 60, row.tag % 60);
            }
            else if (points)
            {
                line.Format("$%d\t", row.points);
            }
            line.Format("%d\t%d", row.frags, row.deaths);
        }
        lines.push_back("");
        if (r.phase == kPhaseResults)
        {
            lines.emplace_back().Format("The next round in %d s", r.phaseLeft);
        }
        else
        {
            lines.emplace_back().Format("The next round: %s", mMapTitle.c_str());
        }
        lines.push_back("");
        // The header short: the table is as wide as its widest row, and a narrow screen shrinks it to fit
        lines.push_back("\tNext map\tVotes\t");
        for (size_t m = 0; m < mMaps.size(); m++)
        {
            int votes = 0;
            for (int i = 0; i < kRoundSlots; i++)
            {
                votes += r.mapChoice[i] == m + 1;
            }
            const bool mine = mSlot < kRoundSlots && r.mapChoice[mSlot] == m + 1;
            const bool under = m == mMapCursor; // in brackets: the font has no '>'
            engine::OverlayLine& line = lines.emplace_back();
            line.Format("%zu\t%s%s", m + 1, under ? "(" : "", mMapTitles[m].c_str());
            if (mMapPlayers[m])
            {
                line.Format(" %dp", mMapPlayers[m]);
            }
            line.Append(under ? ")\t" : "\t");
            if (votes)
            {
                line.Format("%d", votes);
            }
            else
            {
                line.Append("-");
            }
            line.Append(mine ? "\tyou" : "\t");
        }
        lines.push_back(pad     ? "Choose with the d-pad, vote with A"
                        : touch ? "Choose with the arrows, vote with OK"
                                : "Vote with its number, or the arrows and Enter");
    }
    engine::OverlayLine what;
    if (r.voteKind == kVoteStart)
    {
        what.Set("start the round");
    }
    else if (r.voteKind == kVoteMap)
    {
        what.Format("change to %s", r.voteArg < mMapTitles.size() ? mMapTitles[r.voteArg].c_str() : "a map");
    }
    else if (r.voteKind != kVoteNone)
    {
        what.Format("kick %s", engine::PlayerName(r.voteArg).c_str());
    }
    const bool mine = mSlot < kRoundSlots && ((r.voteYes | r.voteNo) >> mSlot & 1);
    // The scoreboard, by score (ties in slot order, as the snapshot lists them); our own ping as we measure it, the
    // others' as the server last sent them
    engine::PlayerRows players;
    for (const ScoreRow& row : rows)
    {
        const int score = mGameType == 3 ? row.tag : mGameType == 2 ? row.points : row.frags;
        const bool you = row.slot == mSlot;
        const bool ready = r.phase == kPhaseWarmup && r.minPlayers && row.slot < kRoundSlots && (r.ready >> row.slot & 1);
        const int ping = !you ? PeerPing(row.slot) : Online() && mPingShown ? (int)mPingShown : -1;
        players.push_back({row.slot, engine::PlayerName(row.slot), score, row.money, row.frags, row.deaths, ping, you, engine::PlayerWasted(row.slot),
                           row.slot < 32 && (mChatting >> row.slot & 1), ready});
    }
    std::sort(players.begin(), players.end(), [](const engine::PlayerRow& a, const engine::PlayerRow& b) {
        return a.score != b.score ? a.score > b.score : a.slot < b.slot;
    });
    engine::SetStandings(players, mGameType);
    if (engine::MenuOpen())
    {
        const bool ready = mSlot < kRoundSlots && (r.ready >> mSlot & 1);
        engine::OverlayLine vote;
        if (r.voteKind != kVoteNone && !mine)
        {
            vote.Format("Vote to %s", what.c_str());
        }
        engine::OfferMenu(r.phase == kPhaseWarmup && r.minPlayers ? (ready ? 2 : 1) : 0, vote.c_str());
    }
    // Held, or the pause menu's PLAYERS
    const bool fromMenu = Online() && engine::MenuOnPlayers();
    ShowScoreboard(players, fromMenu || (!hidden && (Env().scoreboard || engine::ScoresHeld())), fromMenu);
    if (r.voteKind != kVoteNone && !hidden)
    {
        lines.push_back("");
        engine::OverlayLine& line = lines.emplace_back();
        line.Format("Vote: %s   %d yes, %d no   %d s%s", what.c_str(), bits(r.voteYes), bits(r.voteNo), (int)r.voteLeft,
                    mine ? "" : pad ? "   Start: vote" : touch ? "   say /yes or /no" : "   Y / N");
    }
    engine::SetNetPanel(lines);
}

int net::Client::PeerPing(int slot) const
{
    const uint16_t ms = slot >= 0 && slot < kMaxPlayers ? mPings.ms[slot] : kPingNone;
    return ms == kPingNone ? -1 : ms == kPingBot ? -2 : (int)ms;
}

void net::Client::ShowScoreboard(const engine::PlayerRows& players, bool shown, bool fromMenu)
{
    if (!shown)
    {
        engine::SetScoreboard(NULL);
        return;
    }
    const engine::Round& r = engine::CurrentRound();
    engine::Scoreboard& board = mBoard;
    board.title.Set(mMapTitle.c_str());
    engine::OverlayLine& game = board.lines[0];
    game.Set(mGameType == 3 ? "Tag" : mGameType == 2 ? "Points" : "Frags");
    if (mFragLimit > 0 && mGameType != 3)
    {
        game.Format(", first to %s%d", mGameType == 2 ? "$" : "", mFragLimit);
    }
    game.Append("   ");
    if (r.phase == kPhaseWarmup)
    {
        game.Append("warmup");
    }
    else if (r.phase == kPhaseCountdown)
    {
        game.Format("round %d starting", r.number);
    }
    else if (r.phase == kPhaseResults)
    {
        game.Format("round %d over", r.number - 1);
    }
    else
    {
        game.Format("round %d", r.number);
        if (r.secondsLeft > 0)
        {
            game.Format(", %d:%02d left", r.secondsLeft / 60, r.secondsLeft % 60);
        }
    }
    // The server's address until servers have a name
    board.lines[1].Set("");
    board.lines[1].Format("%zu of %d players   %s:%u", players.size(), engine::PlayerCount(), mConfig.host.c_str(), (unsigned)mConfig.port);
    // What the round panel it hides would have asked of this player
    const bool touch = engine::TouchMode();
    const bool pad = !touch && engine::PadMode();
    const bool unready = r.phase == kPhaseWarmup && r.minPlayers && !(mSlot < kRoundSlots && (r.ready >> mSlot & 1));
    const bool vote = r.voteKind != kVoteNone && !(mSlot < kRoundSlots && ((r.voteYes | r.voteNo) >> mSlot & 1));
    board.hint.Set(fromMenu  ? (pad ? "B: back" : touch ? "BACK: back" : "Esc: back")
                   : vote    ? (pad ? "Vote in the Start menu" : touch ? "Vote: say /yes or /no" : "Vote: Y / N")
                   : unready ? (pad ? "Ready in the Start menu" : touch ? "Ready: say /ready" : "F1: ready")
                             : (touch ? "/help in the chat: the commands" : "F10 chat, /help: the commands"));
    board.scoreHeading = mGameType == 3 ? "Time IT" : mGameType == 2 ? "Points" : "Frags";
    board.clock = mGameType == 3;
    board.money = mGameType != 2;
    board.frags = mGameType != 1;
    board.rows = players;
    engine::SetScoreboard(&board);
}

void net::Client::BotRound()
{
    // Not synced: the round is the last game's still, its flags by the slots before a map change renumbered them
    if (!mBot || !Online() || !IsSynced() || mFrame < mBotSentFrame + 90)
    {
        return;
    }
    const engine::Round& r = engine::CurrentRound();
    const bool ready = mSlot < kRoundSlots && (r.ready >> mSlot & 1);
    if (r.phase == kPhaseWarmup && r.minPlayers && !ready)
    {
        SendCommand("/ready");
    }
    else if (Env().botVoteMap2 && r.phase == kPhaseResults && !mMaps.empty() && mSlot < kRoundSlots && !r.mapChoice[mSlot])
    {
        FixedText<16> command;
        command.Format("/map %d", (int)mMaps.size() >= Env().botVoteMap ? Env().botVoteMap : 1);
        SendCommand(command.c_str());
    }
    else if (Env().botVoteMap2 && r.voteKind != kVoteNone && mSlot < kRoundSlots && !((r.voteYes | r.voteNo) >> mSlot & 1))
    {
        SendCommand(r.voteKind == kVoteKick && r.voteArg == mSlot ? "/no" : "/yes"); // anything but its own kick
    }
    else
    {
        return;
    }
    mBotSentFrame = mFrame;
}

