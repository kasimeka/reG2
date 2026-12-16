#!/usr/bin/env python3
"""List every game declaration reG2's netcode references, through libclang: the boundary's uses.

netapi.py COMPILE_DB REG2_ROOT OUT.json

REG2_ROOT is reG2 at client/upstream.json's commit, whose port/net is the netcode as reG2 had it, on its own headers;
COMPILE_DB its build's compile_commands.json. Every netcode file but ENet's and the tests' is parsed with its own
command, and each reference to a declaration in Source/, port/src/ or port/compat/ is listed once, with the netcode
files that make it (gen_boundary.py's USES). NETAPI_EXTRA adds clang arguments to every parse.
"""

from __future__ import annotations

import json
import os
import shlex
import sys
from collections import defaultdict
from multiprocessing import Pool
from pathlib import Path

from clang import cindex

REFS = {
    cindex.CursorKind.MEMBER_REF_EXPR,
    cindex.CursorKind.DECL_REF_EXPR,
    cindex.CursorKind.MEMBER_REF,
    cindex.CursorKind.TYPE_REF,
    cindex.CursorKind.TEMPLATE_REF,
    cindex.CursorKind.NAMESPACE_REF,
    cindex.CursorKind.OVERLOADED_DECL_REF,
    cindex.CursorKind.CALL_EXPR,
}
EXTRA = shlex.split(os.environ.get("NETAPI_EXTRA", ""))


def under(path: str, dirs: list[Path]) -> Path | None:
    try:
        resolved = Path(path).resolve()
    except OSError:
        return None
    return resolved if any(resolved.is_relative_to(d) for d in dirs) else None


def qualname(c: cindex.Cursor) -> str:
    parts = []
    while c is not None and c.kind != cindex.CursorKind.TRANSLATION_UNIT:
        if c.spelling:
            parts.append(c.spelling)
        c = c.semantic_parent
    return "::".join(reversed(parts))


def parse_args(entry: dict) -> list[str]:
    """The entry's compile command without the compiler, its output and its source"""
    src = Path(entry["file"]).resolve()
    args = entry.get("arguments") or shlex.split(entry["command"])
    keep, skip = [], False
    for a in args[1:]:
        if skip:
            skip = False
        elif a in ("-o", "-c"):
            skip = a == "-o"
        elif a != entry["file"] and Path(a).name != src.name:
            keep.append(a)
    return keep + EXTRA


def one(job: tuple[dict, Path, Path]) -> tuple[str, list[str], list[dict]]:
    """One netcode file's references into the game"""
    entry, root, net = job
    game_dirs = [(root / d).resolve() for d in ("Source", "port/src", "port/compat")]
    src = Path(entry["file"]).resolve()
    tu = cindex.Index.create().parse(str(src), args=parse_args(entry))
    fatal = [d.spelling for d in tu.diagnostics if d.severity >= cindex.Diagnostic.Error]
    found = []
    for top in tu.cursor.get_children():
        if top.location.file is None or not Path(top.location.file.name).resolve().is_relative_to(net):
            continue
        for c in top.walk_preorder():
            ref = c.referenced if c.kind in REFS else None
            if ref is None or ref.location.file is None:
                continue
            decl = under(ref.location.file.name, game_dirs)
            if decl is not None:
                found.append({"kind": ref.kind.name, "name": qualname(ref), "type": ref.type.spelling,
                              "decl": f"{decl.relative_to(root)}:{ref.location.line}"})
    return str(src.relative_to(net)), fatal[:3], found


def main() -> None:
    db, root, out = Path(sys.argv[1]), Path(sys.argv[2]).resolve(), Path(sys.argv[3])
    net = (root / "port/net").resolve()
    entries = [e for e in json.loads(db.read_text())
               if Path(e["file"]).resolve().is_relative_to(net) and "/enet/" not in e["file"] and "/tests/" not in e["file"]]
    uses: dict[str, dict] = {}
    errors = []
    with Pool() as pool:
        for rel, fatal, found in pool.imap_unordered(one, [(e, root, net) for e in entries]):
            if fatal:
                errors.append((rel, fatal))
            for f in found:
                u = uses.setdefault(f"{f['kind']}|{f['name']}", {**f, "files": set(), "count": 0})
                u["files"].add(rel)
                u["count"] += 1
    for u in uses.values():
        u["files"] = sorted(u["files"])
    out.write_text(json.dumps({"uses": sorted(uses.values(), key=lambda u: (u["kind"], u["name"])), "errors": errors}, indent=1))
    kinds: dict[str, int] = defaultdict(int)
    for u in uses.values():
        kinds[u["kind"]] += 1
    print(f"{len(uses)} game declarations referenced; parse errors in {len(errors)} files")
    for kind, n in sorted(kinds.items(), key=lambda x: -x[1]):
        print(f"  {kind}: {n}")
    for rel, fatal in errors[:5]:
        print("parse error", rel, fatal)


if __name__ == "__main__":
    main()
