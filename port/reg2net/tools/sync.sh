#!/usr/bin/env bash
# Rebuild net/ from reG2 (upstream.json), or record the hand edits made to it.
#   tools/sync.sh build  REG2_CHECKOUT   net/ = reG2's port/net (the client's files), converted (port_net.py), patched
#   tools/sync.sh record REG2_CHECKOUT   patches/ = the difference between net/ as it is and net/ converted, one patch
#                                        per file, in patches/series
set -euo pipefail

mode=$1 reg2=$2
root=$(cd "$(dirname "$0")/.." && pwd)
files=(core transport enet engine session/client.cpp session/client.hpp session/bot.cpp session/bot.hpp
    session/bot_human.cpp session/bot_nav.cpp session/bot_nn.cpp session/env.cpp session/env.hpp
    session/link_warning.cpp session/link_warning.hpp session/pacing.cpp session/pacing.hpp session/recording.cpp
    session/recording.hpp session/round_flow.cpp session/round_flow.hpp session/session.hpp dev/client_probe.cpp
    dev/client_probe.hpp dev/jerk.hpp maps.cpp maps.hpp tests/check.hpp tests/test_encoder.cpp tests/test_pacing.cpp
    tests/test_rounds.cpp tests/test_link_warning.cpp)

converted() { # <dir>: reG2's files there, converted
    local dir=$1
    for f in "${files[@]}"; do
        mkdir -p "${dir}/$(dirname "${f}")"
        cp -R "${reg2}/port/net/${f}" "${dir}/${f}"
    done
    cp "${reg2}/port/docs/netcode.md" "${dir}/netcode.md"
    mapfile -t sources < <(cd "${dir}" && find engine session dev maps.cpp maps.hpp -name '*.cpp' -o -name '*.hpp')
    (cd "${dir}" && python3 "${root}/tools/port_net.py" "${root}" "${sources[@]}" >/dev/null)
}

scratch=$(mktemp -d)
trap 'rm -rf "${scratch}"' EXIT
converted "${scratch}/net"

case ${mode} in
build)
    rm -rf "${root}/net"
    cp -R "${scratch}/net" "${root}/net"
    while read -r p; do
        patch -d "${root}" -p1 -s <"${root}/patches/${p}"
    done <"${root}/patches/series"
    ;;
record)
    rm -f "${root}"/patches/*.patch "${root}/patches/series"
    mkdir -p "${root}/patches"
    { (cd "${scratch}" && find net -type f) && (cd "${root}" && find net -type f); } | sort -u | while read -r f; do
        if ! cmp -s "${scratch}/${f}" "${root}/${f}"; then
            name=$(echo "${f#net/}" | tr '/' '-')
            from=${scratch}/${f} label=a/${f}
            [ -e "${from}" ] || from=/dev/null label=/dev/null
            diff -u "${from}" "${root}/${f}" | sed "1s|.*|--- ${label}|; 2s|.*|+++ b/${f}|" >"${root}/patches/${name}.patch" || true
            echo "${name}.patch" >>"${root}/patches/series"
        fi
    done
    ;;
*)
    echo "usage: $0 build|record REG2_CHECKOUT" >&2
    exit 2
    ;;
esac
