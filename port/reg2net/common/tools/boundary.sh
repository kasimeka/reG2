#!/usr/bin/env bash
# Regenerate the game boundary (docs/boundary.md, "Regenerating it") from reG2's netcode and headers.
#   tools/boundary.sh REG2_CHECKOUT BUILD_DIR
# REG2_CHECKOUT: reG2 at client/upstream.json's commit, whose port/net is the netcode on reG2's own headers.
# BUILD_DIR: a build of it configured with CMake (its compile database is written there). Needs Python with
# libclang's bindings (clang.cindex). Writes the generated files in place: include/reg2client/game_generated.hpp and
# game_views.hpp, adapters/reg2/game_reg2.inc and game_reg2_tables.inc.
set -euo pipefail

reg2=$(cd "$1" && pwd) build=$2
common=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "${work}"' EXIT

cmake -S "${reg2}/port" -B "${build}" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >/dev/null
db=${build}/compile_commands.json
# What the netcode references (the uses), and reG2's game model (every record, enum, global and function the headers
# of model_headers.txt declare, parsed as Source/Game.cpp is compiled)
python3 "${common}/tools/netapi.py" "${db}" "${reg2}" "${work}/uses.json"
mapfile -t headers < <(grep -v '^#' "${common}/tools/model_headers.txt" | sed "s|^|${reg2}/|")
python3 "${common}/tools/game_model.py" "${db}" "${reg2}/Source/Game.cpp" "${headers[@]}" >"${work}/model.json"
python3 "${common}/tools/gen_boundary.py" "${work}/model.json" "${work}/uses.json" "${common}"
python3 "${common}/tools/gen_reg2_tables.py" "${common}" >"${common}/adapters/reg2/game_reg2_tables.inc"
