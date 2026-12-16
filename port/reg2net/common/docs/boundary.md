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

## Regenerating it

```sh
tools/boundary.sh REG2_CHECKOUT BUILD_DIR
```

Run with bash 4 or later (as `sync.sh`). `REG2_CHECKOUT` is reG2 at `client/upstream.json`'s commit: the netcode as reG2 had it in `port/net`, on reG2's own
headers. `BUILD_DIR` is a build of it configured with CMake; the script writes its compile database there. It needs
Python with libclang's bindings (`clang.cindex`; with Nix:
`nix shell --impure --expr '(import <nixpkgs> {}).python3.withPackages (p: [ p.libclang ])'`). A libclang other than
the compiler's may not find the C++ library's headers: `NETAPI_EXTRA` and `GAME_MODEL_EXTRA` add clang arguments to the
two parses (on macOS, `-isysroot $(xcrun --show-sdk-path) -isystem $(xcrun --show-sdk-path)/usr/include/c++/v1`).

The steps, each a tool here:

1. `netapi.py`: every game declaration the netcode references (each netcode file parsed with its compile command),
   with the files that use it: the uses.
2. `game_model.py`: reG2's game model, every record, enum, global and free function the headers of
   `tools/model_headers.txt` declare. The boundary has every enum of `Source/` the model has, so that list decides
   which: it is the set the committed files were made from.
3. `gen_boundary.py`: from the two, `include/reg2client/game_generated.hpp` (the enums, value types, handles and the
   tables a host fills), `game_views.hpp` (the views, globals and free functions by reG2's names) and reG2's layouts
   (`adapters/reg2/game_reg2.inc`). Only what the netcode uses goes in: a member the engine never names has no layout
   entry and no view field.
4. `gen_reg2_tables.py`: reG2's operations, globals and functions tables (`adapters/reg2/game_reg2_tables.inc`), from
   the generated header.

The generated files are committed, so building the packages needs none of this. The uses come from the pinned
netcode, not from `patches/`: an edit there that reaches a member the boundary lacks needs that member added to the
generated files by hand, which a regeneration drops. Making the uses come from the packages themselves removes that.

## Rules

- Engine changes are mechanical only: `Ped*` becomes `PedPtr`, includes become `reg2client/game.hpp`, and the few
  places that need the host's memory itself (the rollback set, pools) ask the host. Names stay reG2's.
- The library is built with `-fno-strict-aliasing`: views read the host's memory through the library's value types,
  which the host asserts are layout-identical to its own.
