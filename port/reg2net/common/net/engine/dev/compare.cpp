// port/net engine dev (port/docs/netcode.md, "Checks"): the comparison check (GTA2_NET_COMPARE: the client's prediction against
// each snapshot, field by field), the divergence check (GTA2_NET_DIVERGE), and the ped and rand() dumps that go with them.
#include "../internal.hpp"
#include "dev.hpp"
#include <chrono>
#include <math.h>
// Android: bionic has backtrace() from API level 33 only, above the app's minimum.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <dlfcn.h>
#include <execinfo.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <numeric>
#include <set>
#include <string.h>
#include <string>
#include <unordered_map>
#include "reg2client/game.hpp"
#include "reg2client/rand/state.hpp"
using namespace reg2client;

namespace
{
using namespace net::engine;
using net::EntityState;
using net::Snapshot;
} // namespace

// --- The comparison check (port/docs/netcode.md, "Checks"): the client's prediction for a tick against the server's state
// at it, field by field. Called with the game restored to the snapshot's tick, before the snapshot is applied ---

namespace
{
struct FieldTally
{
    uint64_t compared = 0, differ = 0;
    double absSum = 0;
};
std::vector<std::vector<FieldTally>> gTally; // [type][field]
uint64_t gMissing[8]; // per type: in the snapshot, mapped, but not captured here
uint64_t gAsleepHere, gAsleepThere; // cars with physics on one side only (asleep on the other)
uint64_t gStreamSnaps, gStreamSame, gStreamCompared; // the world's random state (kWorldRand) against the server's

bool IsCop(PedPtr p)
{
    const s32 o = p->mOccupation;
    return (o >= ped_ocupation_enum::police && o <= ped_ocupation_enum::walking_army_guard_31) || o == ped_ocupation_enum::roadblock_cop_37;
}

bool IsParamedic(PedPtr p)
{
    return p->mOccupation == ped_ocupation_enum::paramedic_23;
}

// A car reference of this game's (CarRef) as the server's
template <class Map>
int32_t ServerCarRef(int32_t ref, const Map& toServer)
{
    auto it = toServer.find(ref);
    return it != toServer.end() ? it->second : ref ? -1 : 0;
}
} // namespace

namespace
{
// Each entity of <snap> with this game's state of it in <here> (its references as the server's ids): fn(server's, here's,
// group: 0, 1 a cop, 2 a paramedic); missing[type] counts those mapped but not in <here>, <tally> the cars asleep on one side
template <class Fn> void ForEachPair(const Snapshot& snap, const Snapshot& here, Fn fn, uint64_t* missing, bool tally)
{
    using namespace net::engine;
    // Static, cleared each time: a few hundred KB. <here> is at most a whole world's capture (its pools' 306 cars, 200
    // peds, and its pickups)
    static net::FixedMap<uint32_t, const EntityState*, 4096> byId;
    static net::FixedMap<int32_t, int32_t, 2 * kMaxCarsHere> carToServer; // this game's CarRef -> the server's
    static net::FixedMap<int32_t, int32_t, 2 * kMaxCarsHere> carIdToServer; // this game's net ids -> the server's
    static net::FixedMap<int32_t, int32_t, 2 * kMaxPeds> pedIdToServer;
    byId.clear();
    carToServer.clear();
    carIdToServer.clear();
    pedIdToServer.clear();
    for (const EntityState& e : here.entities)
    {
        byId[e.id] = &e;
    }
    for (const auto& kv : ReplicaCars())
    {
        carToServer[CarRef(kv.second)] = (int32_t)(kv.first - kCarIdBase) + 1;
        carIdToServer[(int32_t)(kCarIdBase + kv.second->mCarId)] = (int32_t)kv.first;
    }
    for (const auto& kv : ReplicaPeds())
    {
        pedIdToServer[(int32_t)(kPedIdBase + kv.second->mId)] = (int32_t)kv.first;
    }
    static std::vector<int> pedRefs, carRefs;
    if (pedRefs.empty())
    {
        PedStateRefFields(&pedRefs, &carRefs);
    }
    const auto toServer = [](int32_t id, const auto& map) {
        auto it = map.find(id);
        return id < (int32_t)kPedIdBase && id < (int32_t)kCarIdBase ? id : it != map.end() ? it->second : -1; // players: the same
    };
    for (const EntityState& s : snap.entities)
    {
        uint32_t local = s.id; // the world and players: the same ids
        int group = 0;
        if (s.type == kEntityCar)
        {
            CarPtr c = ReplicaCar(s.id);
            local = c ? kCarIdBase + (uint32_t)c->mCarId : 0;
        }
        else if (s.type == kEntityPed)
        {
            PedPtr p = ReplicaPed(s.id);
            local = p ? kPedIdBase + p->mId : 0;
            group = p && IsCop(p) ? 1 : p && IsParamedic(p) ? 2 : 0;
        }
        else if (s.type == kEntityObject || s.type == kEntityTrain || s.type == kEntityShot)
        {
            continue; // Pickups are matched by place (pickups.cpp), not compared here; nor trains (their carriages go by each end's own car ids), nor shots (their start)
        }
        if (EntityAge(s))
        {
            continue; // an older state of it, sent again (a busy area's budget): not this tick's, and not applied
        }
        if (!local && s.type != kEntityWorld)
        {
            continue; // not mapped (yet): nothing to compare
        }
        auto it = byId.find(local);
        if (it == byId.end())
        {
            missing[s.type]++;
            continue;
        }
        EntityState h = *it->second;
        if (tally && s.type == kEntityCar && CarHasPhysics(h) != CarHasPhysics(s))
        {
            (CarHasPhysics(s) ? gAsleepHere : gAsleepThere)++;
        }
        // References: this game's ids into the server's
        if (s.type == kEntityPlayer)
        {
            h.f[kPlayerCar] = ServerCarRef(h.f[kPlayerCar], carToServer);
            h.f[kPlayerTarget] = ServerCarRef(h.f[kPlayerTarget], carToServer);
        }
        else if (s.type == kEntityPed)
        {
            h.f[kPedCar] = ServerCarRef(h.f[kPedCar], carToServer);
            for (int f : pedRefs)
            {
                h.f[f] = h.f[f] ? toServer(h.f[f], pedIdToServer) : 0;
            }
            for (int f : carRefs)
            {
                h.f[f] = h.f[f] ? toServer(h.f[f], carIdToServer) : 0;
            }
        }
        fn(s, h, group);
    }
}

void EnsureTally(std::vector<std::vector<FieldTally>>& tally)
{
    const net::Schema& schema = net::engine::NetSchema();
    if (tally.empty())
    {
        tally.resize(schema.types.size() + 2); // then cops and paramedics, apart from the other peds
        for (size_t t = 0; t < schema.types.size(); t++)
        {
            tally[t].resize(schema.types[t].fields.size());
        }
        for (size_t t = schema.types.size(); t < tally.size(); t++)
        {
            tally[t].resize(schema.types[net::engine::kEntityPed].fields.size());
        }
    }
}
} // namespace

namespace
{
// Not the client's to predict: a player's deaths and last killer (a client counts its own, only to carry out each once),
// its points, money and multiplier (set from the snapshot after this comparison), its scoring bonuses (the server's
// count), the world's reach (the server's area)
bool Predicted(uint32_t type, size_t f)
{
    return !((type == kEntityPlayer && (f == kPlayerDeaths || f == kPlayerPoints || f == kPlayerMoney || f == kPlayerMultiplier ||
                                        f == kPlayerDeathEvents || f == kPlayerKiller || f == kPlayerBonus)) ||
             (type == kEntityWorld && f == kWorldReach));
}
} // namespace

// The players and the cars they sit in (and the world): what the user sees corrected, a few entities to capture. As
// ForEachPair pairs them, without its maps of every replica: a player's two car references are looked up among the
// replica cars as they come
bool net::engine::Differs(const Snapshot& snap)
{
    // This game's world, players and their cars: at most a world, kMaxPlayers players and a car each, its storage made once
    static Snapshot here = [] {
        Snapshot s;
        s.entities.reserve(1 + 2 * kMaxPlayers);
        return s;
    }();
    here.entities.clear();
    FixedVector<uint32_t, kMaxPlayers> cars; // the snapshot's players' cars
    for (const EntityState& e : snap.entities)
    {
        if (e.type == kEntityPlayer && PlayerCarId(e))
        {
            cars.push_back(PlayerCarId(e));
        }
    }
    CaptureWorld(here);
    for (int i = 0; i < PlayerCount(); i++)
    {
        CapturePlayer(i, here);
    }
    for (uint32_t id : cars)
    {
        if (CarPtr c = ReplicaCar(id))
        {
            CaptureCar(c, here);
        }
    }
    const auto serverCarRef = [](int32_t ref) -> int32_t {
        for (const auto& kv : ReplicaCars())
        {
            if (CarRef(kv.second) == ref)
            {
                return (int32_t)(kv.first - kCarIdBase) + 1;
            }
        }
        return ref ? -1 : 0;
    };
    const uint32_t self = (uint32_t)LocalPlayer() + 1;
    for (const EntityState& s : snap.entities)
    {
        const bool car = s.type == kEntityCar && std::find(cars.begin(), cars.end(), s.id) != cars.end();
        if ((s.type != kEntityWorld && s.type != kEntityPlayer && !car) || EntityAge(s))
        {
            continue;
        }
        CarPtr c = car ? ReplicaCar(s.id) : NULL;
        if (car && !c)
        {
            continue; // not mapped (yet): nothing to compare
        }
        const uint32_t local = car ? kCarIdBase + (uint32_t)c->mCarId : s.id; // the world and players: the same ids
        const auto found = std::find_if(here.entities.begin(), here.entities.end(), [local](const EntityState& h) { return h.id == local; });
        if (found == here.entities.end())
        {
            return true; // one it has that this game lacks
        }
        EntityState h = *found;
        if (s.type == kEntityPlayer)
        {
            h.f[kPlayerCar] = serverCarRef(h.f[kPlayerCar]);
            h.f[kPlayerTarget] = serverCarRef(h.f[kPlayerTarget]);
        }
        const size_t fields = NetSchema().types[s.type].fields.size();
        for (size_t f = 0; f < fields; f++)
        {
            // Not what a resimulation changes: the local player's buttons (it runs with its own)
            const bool kept = s.type == kEntityPlayer && s.id == self && f == kPlayerButtons;
            if (!kept && Predicted(s.type, f) && h.f[f] != s.f[f])
            {
                return true;
            }
        }
    }
    return false;
}

namespace
{
void RandMarker(uint32_t tick);
}

void net::engine::ComparePrediction(const Snapshot& snap)
{
    RandMarker(snap.tick);
    EnsureTally(gTally);
    Snapshot here;
    Capture(here);
    ForEachPair(snap, here, [&snap](const EntityState& s, const EntityState& h, int group) {
        if (s.type == kEntityWorld && gStreamSnaps++) // the first: drawn before this client had any of the server's
        {
            const bool same = h.f[kWorldRand] == s.f[kWorldRand];
            gStreamSame += same;
            gStreamCompared++;
            if (!same)
            {
                printf("net: the game's random stream isn't the server's at tick %u\n", snap.tick);
            }
        }
        std::vector<FieldTally>& tally = group ? gTally[NetSchema().types.size() + group - 1] : gTally[s.type];
        for (size_t f = 0; f < tally.size(); f++)
        {
            if (!Predicted(s.type, f))
            {
                continue;
            }
            tally[f].compared++;
            if (h.f[f] != s.f[f])
            {
                tally[f].differ++;
                tally[f].absSum += fabs((double)h.f[f] - (double)s.f[f]);
            }
        }
    }, gMissing, true);
}

// --- The divergence check (GTA2_NET_DIVERGE, port/docs/netcode.md "Checks"): the server's state applied once, then this
// game on its own. Per field, after how many ticks each entity first differed from the server's ---

namespace
{
const int kAgeBuckets = 9; // 0 (right after the apply), 1, 2-3, 4-7, ... 64-127, 128+
struct Divergence
{
    uint64_t first[kAgeBuckets] = {};
    bool seen = false;
    uint32_t exampleId = 0, exampleAge = 0;
    int32_t exampleThere = 0, exampleHere = 0;
};
std::vector<std::vector<Divergence>> gDiverged; // [type][field]
std::unordered_map<uint64_t, bool> gDivergedOnce; // (entity id, field): differed already
std::unordered_map<uint32_t, int> gComparedEntities; // per type, the entities compared at least once
uint64_t gDivergeMissing[8];

int AgeBucket(uint32_t age)
{
    int b = 0;
    while (b < kAgeBuckets - 1 && age >= (1u << b))
    {
        b++;
    }
    return b; // 0 -> 0, 1 -> 1, 2-3 -> 2, ...
}
} // namespace

void net::engine::CompareDivergence(const Snapshot& snap, uint32_t age)
{
    const Schema& schema = NetSchema();
    if (gDiverged.empty())
    {
        gDiverged.resize(schema.types.size() + 1);
        for (size_t t = 0; t < schema.types.size(); t++)
        {
            gDiverged[t].resize(schema.types[t].fields.size());
        }
        gDiverged.back().resize(schema.types[kEntityPed].fields.size());
    }
    const uint64_t missingBefore = gMissing[kEntityCar] + gMissing[kEntityPed];
    Snapshot here;
    Capture(here);
    ForEachPair(snap, here, [&](const EntityState& s, const EntityState& h, int group) {
        const size_t t = group == 1 ? gDiverged.size() - 1 : s.type;
        gComparedEntities[(uint32_t)t * 0x10000000u + (s.id & 0x0FFFFFFF)] = 1;
        std::vector<Divergence>& d = gDiverged[t];
        for (size_t f = 0; f < d.size(); f++)
        {
            const uint64_t key = ((uint64_t)s.id << 16) | f;
            if (h.f[f] != s.f[f] && !gDivergedOnce.count(key))
            {
                gDivergedOnce[key] = true;
                Divergence& x = d[f];
                if (!x.seen || age < x.exampleAge)
                {
                    x.seen = true, x.exampleId = s.id, x.exampleAge = age, x.exampleThere = s.f[f], x.exampleHere = h.f[f];
                }
                x.first[AgeBucket(age)]++;
            }
        }
    }, gMissing, true);
    gDivergeMissing[kEntityCar] += gMissing[kEntityCar] + gMissing[kEntityPed] - missingBefore; // Cars and peds together
    gMissing[kEntityCar] = gMissing[kEntityPed] = 0;
}

void net::engine::DumpPeds(uint32_t tick, bool server)
{
    static FILE* f = NULL;
    static uint32_t from = 0, to = 0xFFFFFFFF;
    static bool opened = false;
    if (!opened)
    {
        opened = true;
        if (const char* spec = getenv("GTA2_NET_DUMPPEDS"))
        {
            std::string path = spec;
            const size_t colon = path.find(':');
            if (colon != std::string::npos)
            {
                sscanf(path.c_str() + colon + 1, "%u:%u", &from, &to);
                path.resize(colon);
            }
            f = fopen(path.c_str(), "wb");
        }
    }
    if (!f || tick < from || tick > to)
    {
        return;
    }
    std::unordered_map<PedPtr, uint32_t> toServer;
    if (!server)
    {
        for (const auto& kv : ReplicaPeds())
        {
            toServer[kv.second] = kv.first;
        }
    }
    for (PedPtr p = gPedPool->mPool.mpPrev; p; p = p->mpNext)
    {
        uint32_t id = p->mPlayer ? 1 + p->mPlayer->mPlayerIdx : server ? kPedIdBase + p->mId : 0;
        if (!id)
        {
            auto it = toServer.find(p);
            id = it != toServer.end() ? it->second : 0;
        }
        if (!id)
        {
            continue; // one of this game's own
        }
        CharPtr c = p->mGameObject;
        SpritePtr s = c ? c->mSpritePtr : NULL;
        const uint32_t head[5] = {tick, id, (uint32_t)PedView::Size(), c ? (uint32_t)CharView::Size() : 0, s ? (uint32_t)SpriteView::Size() : 0};
        fwrite(head, sizeof(head), 1, f);
        fwrite(p, PedView::Size(), 1, f);
        if (c)
        {
            fwrite(c, CharView::Size(), 1, f);
        }
        if (s)
        {
            fwrite(s, SpriteView::Size(), 1, f);
        }
    }
    fflush(f);
}

namespace
{
FILE* gRandLog;
uint32_t gRandFrom, gRandTo;
void LogRand(void* caller, bool owned)
{
    const uint32_t cycle = (uint32_t)gpRng->get_cur_rng();
    if (cycle >= gRandFrom && cycle <= gRandTo)
    {
        uintptr_t base = 0;
        // the caller, and two above it (past the rng wrappers: rng::get_int and the like)
        void* up[5] = {NULL, NULL, caller, NULL, NULL};
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
        Dl_info info;
        base = dladdr(caller, &info) ? (uintptr_t)info.dli_fbase : 0;
        backtrace(up, 5); // not __builtin_return_address(n > 0): it follows frame pointers the game's code leaves out
#else
        up[3] = __builtin_return_address(2), up[4] = __builtin_return_address(3);
#endif
        fprintf(gRandLog, "%u %c 0x%lx 0x%lx 0x%lx\n", cycle, owned ? 'o' : 's', (unsigned long)((uintptr_t)caller - base),
                (unsigned long)((uintptr_t)up[3] - base), (unsigned long)((uintptr_t)up[4] - base));
    }
}
} // namespace

void net::engine::StartRandLog()
{
    const char* spec = getenv("GTA2_NET_RANDLOG");
    if (!spec || gRandLog)
    {
        return;
    }
    std::string path = spec;
    const size_t colon = path.find(':');
    if (colon != std::string::npos)
    {
        sscanf(path.c_str() + colon + 1, "%u:%u", &gRandFrom, &gRandTo);
        path.resize(colon);
    }
    gRandLog = fopen(path.c_str(), "w");
    PortRand::gLog = gRandLog ? LogRand : NULL;
}

namespace
{
// A client's line before the snapshot of <tick> is compared: the draws of that tick above it are the ones it compares
void RandMarker(uint32_t tick)
{
    net::engine::StartRandLog();
    if (gRandLog)
    {
        fprintf(gRandLog, "M %u\n", tick);
    }
}
} // namespace

void net::engine::PrintDivergence()
{
    const Schema& schema = NetSchema();
    int counts[16] = {};
    for (const auto& kv : gComparedEntities)
    {
        counts[kv.first / 0x10000000u]++;
    }
    printf("net: divergence, entities compared:");
    for (size_t t = 0; t < gDiverged.size(); t++)
    {
        printf(" %s %d", t == schema.types.size() ? "cop" : schema.types[t].name, counts[t]);
    }
    printf("; mapped but gone here %llu times\n", (unsigned long long)gDivergeMissing[kEntityCar]);
    printf("net: divergence, per field the entities that first differed after 0 | 1 | 2-3 | 4-7 | 8-15 | 16-31 | 32-63 | 64-127 | 128+ ticks:\n");
    for (size_t t = 0; t < gDiverged.size(); t++)
    {
        const bool cop = t == schema.types.size();
        for (size_t f = 0; f < gDiverged[t].size(); f++)
        {
            const Divergence& x = gDiverged[t][f];
            if (!x.seen)
            {
                continue;
            }
            printf("  %s.%s:", cop ? "cop" : schema.types[t].name, schema.types[cop ? kEntityPed : t].fields[f].name);
            for (int b = 0; b < kAgeBuckets; b++)
            {
                printf(" %llu", (unsigned long long)x.first[b]);
            }
            printf("  (first: entity %u after %u ticks, server %d, here %d)\n", x.exampleId, x.exampleAge, x.exampleThere, x.exampleHere);
        }
    }
    fflush(stdout);
}

void net::engine::PrintPredictionStats(uint32_t frame)
{
    const Schema& schema = NetSchema();
    struct Row
    {
        double share;
        std::string line;
    };
    std::vector<Row> rows, medics;
    uint64_t medicCompared = 0;
    for (size_t t = 0; t < gTally.size(); t++)
    {
        for (size_t f = 0; f < gTally[t].size(); f++)
        {
            const FieldTally& x = gTally[t][f];
            if (x.differ)
            {
                char line[160];
                const bool group = t >= schema.types.size();
                snprintf(line, sizeof(line), "%s.%s %.1f%% (%llu of %llu, %.1f off on average)",
                         !group ? schema.types[t].name : t == schema.types.size() ? "cop" : "medic", schema.types[group ? kEntityPed : t].fields[f].name,
                         100.0 * x.differ / x.compared, (unsigned long long)x.differ, (unsigned long long)x.compared, x.absSum / x.differ);
                (t == schema.types.size() + 1 ? medics : rows).push_back(Row{(double)x.differ / x.compared, line});
            }
        }
    }
    if (gTally.size() > schema.types.size() + 1)
    {
        medicCompared = gTally[schema.types.size() + 1][0].compared;
    }
    const auto byShare = [](const Row& a, const Row& b) { return a.share > b.share; };
    std::sort(rows.begin(), rows.end(), byShare);
    std::sort(medics.begin(), medics.end(), byShare);
    if (medicCompared)
    {
        printf("net: frame %u, paramedics against the server (%llu compared):", frame, (unsigned long long)medicCompared);
        for (size_t i = 0; i < medics.size() && i < 16; i++)
        {
            printf("%s %s", i ? ";" : "", medics[i].line.c_str());
        }
        printf("%s\n", medics.empty() ? " none" : "");
    }
    // The shots check's: anything that draws from the game's stream here and not there (a cosmetic) shows here
    printf("net: frame %u, the game's random stream as the server's at %llu of %llu snapshots\n", frame, (unsigned long long)gStreamSame,
           (unsigned long long)gStreamCompared);
    gStreamSame = gStreamCompared = 0;
    printf("net: frame %u, prediction against the server, the fields that differ most:", frame);
    for (size_t i = 0; i < rows.size() && i < 12; i++)
    {
        printf("%s %s", i ? ";" : "", rows[i].line.c_str());
    }
    printf("%s; not captured here: %llu cars, %llu peds; car physics asleep here only %llu, there only %llu\n", rows.empty() ? " none" : "",
           (unsigned long long)gMissing[kEntityCar], (unsigned long long)gMissing[kEntityPed], (unsigned long long)gAsleepHere, (unsigned long long)gAsleepThere);
    gTally.clear();
    memset(gMissing, 0, sizeof(gMissing));
    gAsleepHere = gAsleepThere = 0;
}

