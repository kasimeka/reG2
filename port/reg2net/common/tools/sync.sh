#!/usr/bin/env bash
# Rebuild the packages' net/ from reG2 (client/upstream.json), or record the hand edits made to them.
#   tools/sync.sh build  REG2_CHECKOUT   <package>/net/ = reG2's port/net (each package's files), converted (port_net.py),
#                                        patched
#   tools/sync.sh record REG2_CHECKOUT   patches/ = the difference between the packages' net/ as they are and as
#                                        converted, one patch per file (paths from port/reg2net), in patches/series
set -euo pipefail

mode=$1 reg2=$2
common=$(cd "$(dirname "$0")/.." && pwd)
root=$(cd "${common}/.." && pwd)
packages=(common client server)
# Each package's files in reG2's port/net (a directory: all of it)
common_files=(core transport enet engine session/bot.cpp session/bot.hpp session/bot_human.cpp session/bot_nav.cpp
    session/bot_nn.cpp session/env.cpp session/env.hpp session/recording.cpp session/recording.hpp
    session/round_flow.cpp session/round_flow.hpp session/session.hpp dev/jerk.hpp maps.cpp maps.hpp tests/check.hpp
    tests/test_encoder.cpp tests/test_rounds.cpp)
client_files=(session/client.cpp session/client.hpp session/link_warning.cpp session/link_warning.hpp
    session/pacing.cpp session/pacing.hpp dev/client_probe.cpp dev/client_probe.hpp tests/test_link_warning.cpp
    tests/test_pacing.cpp)
server_files=(session/server.cpp session/server.hpp dev/arena.cpp dev/arena.hpp dev/server_probe.cpp
    dev/server_probe.hpp)

converted() { # <dir>: reG2's files under <dir>/<package>/net, converted
    local dir=$1 package f
    for package in "${packages[@]}"; do
        local -n files="${package}_files"
        local net=${dir}/${package}/net
        for f in "${files[@]}"; do
            mkdir -p "${net}/$(dirname "${f}")"
            cp -R "${reg2}/port/net/${f}" "${net}/${f}"
        done
        mapfile -t sources < <(cd "${net}" && find . -path ./tests -prune -o \( -name '*.cpp' -o -name '*.hpp' \) -print |
            grep -v -E '^\./(core|transport|enet)/')
        (cd "${net}" && python3 "${common}/tools/port_net.py" "${common}" "${sources[@]}" >/dev/null)
    done
    cp "${reg2}/port/docs/netcode.md" "${dir}/common/net/netcode.md"
}

scratch=$(mktemp -d)
trap 'rm -rf "${scratch}"' EXIT
converted "${scratch}"

case ${mode} in
build)
    for package in "${packages[@]}"; do
        rm -rf "${root:?}/${package}/net"
        cp -R "${scratch}/${package}/net" "${root}/${package}/net"
    done
    while read -r p; do
        patch -d "${root}" -p1 -s <"${common}/patches/${p}"
    done <"${common}/patches/series"
    ;;
record)
    rm -f "${common}"/patches/*.patch "${common}/patches/series"
    mkdir -p "${common}/patches"
    for package in "${packages[@]}"; do
        { (cd "${scratch}" && find "${package}/net" -type f) && (cd "${root}" && find "${package}/net" -type f); }
    done | sort -u | while read -r f; do
        if ! cmp -s "${scratch}/${f}" "${root}/${f}"; then
            name=$(echo "${f}" | sed 's|/net/|/|' | tr '/' '-')
            from=${scratch}/${f} label=a/${f}
            [ -e "${from}" ] || from=/dev/null label=/dev/null
            diff -u "${from}" "${root}/${f}" | sed "1s|.*|--- ${label}|; 2s|.*|+++ b/${f}|" >"${common}/patches/${name}.patch" || true
            echo "${name}.patch" >>"${common}/patches/series"
        fi
    done
    ;;
*)
    echo "usage: $0 build|record REG2_CHECKOUT" >&2
    exit 2
    ;;
esac
