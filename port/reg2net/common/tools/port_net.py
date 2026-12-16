#!/usr/bin/env python3
"""Turn reG2's port/net code into reg2client's: the game reached through the boundary instead of reG2's headers.

port_net.py BOUNDARY_DIR FILE...

Rewrites each FILE in place, mechanically and nothing else (docs/boundary.md, "Rules"); comments and strings stay
reG2's:
- the game's headers (Source/) become reg2client/game.hpp, reG2's port layer (port/src, port/compat) the library's
  (hooks.hpp, host.hpp, rand/), and the file then uses namespace reg2client;
- the forward declarations of the game's classes go;
- a pointer to a game class (Ped*, const Car*) becomes its handle (PedPtr, CarPtr), a reference to one (Camera&) its
  view (CameraView), its size (sizeof(Player)) the host's (PlayerView::Size()), and its statics (Ped::X) its view's;
- a global game object (gGameSession, gTagGame) is reached with -> (it is a GlobalObject).
"""

from __future__ import annotations

import re
import sys
from collections.abc import Callable
from pathlib import Path

PORT_INCLUDES = {
    "port/src/net_hooks.hpp": "reg2client/hooks.hpp",
    "port/src/rand/owner.hpp": "reg2client/rand/owner.hpp",
    "port/src/rand/state.hpp": "reg2client/rand/state.hpp",
}
HOST = "reg2client/host.hpp"
GAME = "reg2client/game.hpp"
INCLUDE = re.compile(r'\s*#\s*include\s+"((?:\.\./)*(?:Source|port/src|port/compat|src)/[^"]+|Source/[^"]+)"')
PLATFORM_INCLUDE = re.compile(r"\s*#\s*include\s+<(SDL3/SDL\.h|windows\.h|mmsystem\.h)>")


def boundary_names(boundary: Path) -> tuple[set[str], set[str], set[str]]:
    """The view classes (by reG2's name as code spells them) and the global objects, from the generated headers."""
    views_text = (boundary / "include/reg2client/game_views.hpp").read_text()
    gen_text = (boundary / "include/reg2client/game_generated.hpp").read_text()
    views = set(re.findall(r"^using (\w+)Ptr = Handle<", gen_text, re.M))
    objects = set(re.findall(r"GlobalObject<\w+Ptr, &GlobalTable::(\w+)>", views_text))
    globals_ = set(re.findall(r"&GlobalTable::(\w+)>", views_text))
    return views, objects, globals_


def in_code(text: str, rewrite: Callable[[str], str]) -> str:
    """<rewrite> applied to the code only: comments, strings and character literals are left as they are."""
    out: list[str] = []
    code = ""
    i, n = 0, len(text)
    while i < n:
        c, nxt = text[i], text[i + 1 : i + 2]
        if c == "/" and nxt in ("/", "*"):
            end = text.find("\n", i) if nxt == "/" else text.find("*/", i + 2) + 2
            end = n if end <= 0 else end
        elif c in "\"'":
            end = i + 1
            while end < n and text[end] != c:
                end += 2 if text[end] == "\\" else 1
            end += 1
        else:
            code += c
            i += 1
            continue
        out.append(rewrite(code))
        code = ""
        out.append(text[i:end])
        i = end
    out.append(rewrite(code))
    return "".join(out)


def rewriter(views: set[str], objects: set[str]) -> Callable[[str], str]:
    names = "|".join(sorted((re.escape(v) for v in views), key=len, reverse=True))

    def rewrite(code: str) -> str:
        if not names:
            return code
        code = re.sub(r"\b(Pool|PoolBasic)<\s*(\w+)\s*,\s*(\d+)\s*>", r"\1_\2_\3", code)
        code = re.sub(rf"\bconst_cast<(?:const\s+)?({names})\s*\*\s*>", r"\1Ptr", code)
        code = re.sub(rf"\b(?:const\s+)?({names})\s*\*\s*\*", r"\1Ptr*", code)
        code = re.sub(
            rf"\b(?:const\s+)?({names})\s*\*(?!\*)(\s*)(?=(\w)?)",
            lambda m: f"{m.group(1)}Ptr" + (" " if m.group(3) else m.group(2)),
            code,
        )
        code = re.sub(
            rf"\b(?:const\s+)?({names})\s*&(?!&)(\s*)(?=(\w)?)",
            lambda m: f"{m.group(1)}View" + (" " if m.group(3) else m.group(2)),
            code,
        )
        code = re.sub(rf"\bsizeof\(\s*({names})\s*\)", r"\1View::Size()", code)
        code = re.sub(r"\((\w+Ptr)\)\s*NULL\b", r"\1()", code)
        code = re.sub(rf"(?<![\w:])({names})::(?=\w)", r"\1View::", code)
        for g in objects:
            code = re.sub(rf"\b{g}\.", f"{g}->", code)
        return code

    return rewrite


def convert(text: str, views: set[str], objects: set[str], globals_: set[str]) -> str:
    out: list[str] = []
    wants: list[str] = []
    for line in text.splitlines(keepends=True):
        m = INCLUDE.match(line)
        if m:
            path = re.sub(r"^(\.\./)+", "", m.group(1))
            path = "port/" + path if path.startswith("src/") else path
            target = GAME if path.startswith("Source/") else PORT_INCLUDES.get(path, HOST)
            if target not in wants:
                wants.append(target)
            continue
        if PLATFORM_INCLUDE.match(line):
            if HOST not in wants:
                wants.append(HOST)
            continue
        fwd = re.match(r"\s*(?:class|struct)\s+(\w+)\s*;\s*$", line)
        if fwd and fwd.group(1) in views:
            if GAME not in wants:
                wants.append(GAME)
            continue
        ext = re.match(r"\s*EXTERN_GLOBAL(?:_ARRAY)?\(.*?,\s*(\w+)\s*[,)]", line)
        if ext and ext.group(1) in globals_:
            continue
        out.append(line)
    body = "".join(out)
    if GAME in wants:  # only code that used the game's types: the bots' own Car isn't the game's
        body = in_code(body, rewriter(views, objects))
    if wants:
        lines = body.splitlines(keepends=True)
        at = 0
        for i, line in enumerate(lines):
            if re.match(r"\s*#\s*(include|pragma once)\b", line):
                at = i + 1
        lines.insert(at, "".join(f'#include "{w}"\n' for w in wants) + "using namespace reg2client;\n")
        body = "".join(lines)
    return body


def main() -> None:
    boundary = Path(sys.argv[1])
    views, objects, globals_ = boundary_names(boundary)
    for f in sys.argv[2:]:
        p = Path(f)
        before = p.read_text()
        after = convert(before, views, objects, globals_)
        if after != before:
            p.write_text(after)
            print(f"converted {p}")


if __name__ == "__main__":
    main()
