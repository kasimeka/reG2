# reg2client: the game boundary

`reg2client` is reG2's network client (`net/`: protocol, transport, client session, sync engine) as a library any
GTA2 decomp can link. It never includes a game header. The host game hands it one `reg2client::Game` at start, and
gets back the hooks its own code consults. reG2 and gta2-re-android both fill the same `Game`.

## What the library is

- `net/core`, `net/transport`, `net/enet`: unchanged from reG2.
- `net/session`: the client (`client.cpp`) with pacing, recording, round flow, the link warning, the bots that can
  drive a client, and the client probe. No server.
- `net/engine`: the sync engine (snapshots, rollback, replicas, phases, shots, sound log). Its logic is reG2's line
  for line; only how it reaches the game changed (below).

`upstream.json` names the reG2 commit the code comes from.

## The boundary (`include/reg2client/game.hpp`)

| Part | What it is |
|---|---|
| Handles | `PedPtr`, `CarPtr`, `CharPtr`, `PlayerPtr`, `ObjectPtr`, `SpritePtr`, … : the host's objects, typed, nullable, compared and hashed by identity. The library never dereferences one. |
| Views | `ref->mField` and `ref->Method(…)` work as in reG2: a handle's `->` gives a view whose fields are references into the host's object, bound by its layout, and whose methods call the host's operations. |
| Layouts | Per class, the host's offset of every member the engine reads, by reG2's member name. |
| Operations | Per class, the game functions the engine calls, by reG2's name: function pointers taking handles and the library's value types. |
| Globals | The address of each game global the engine reads, by reG2's name. |
| Value types and enums | `Fix16`, `Ang16`, the points, the flag structs, the game's enums: reG2's definitions, shipped by the library. A host's own must have the same layout and values (`game_checks.hpp` asserts it). |
| Hooks | What the game's code asks the netcode (reG2's `port/src/net_hooks.hpp`): returned by `Init`, consulted by the host's game code. |
| Loop | The host's. It calls `BeforeTick`, `AfterTick` and `Idle`; pacing comes back as values. |

The boundary's files are generated (`tools/gen_boundary.py`) from reG2's headers and the engine's uses, so a new
reG2 commit regenerates it, and reG2's own adapter (`adapters/reg2`) is generated with it.

## Rules

- Engine changes are mechanical only: `Ped*` becomes `PedPtr`, includes become `reg2client/game.hpp`, and the few
  places that need the host's memory itself (the rollback set, pools) ask the host. Names stay reG2's.
- The library is built with `-fno-strict-aliasing`: views read the host's memory through the library's value types,
  which the host asserts are layout-identical to its own.
