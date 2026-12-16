#!/usr/bin/env python3
"""Pair one decomp's names with another's: fields by declaration order, methods by address or name.

name_map.py FROM_MODEL TO_MODEL USES > map.json

FROM and TO are game_model.py outputs of two decomps of the same game (reG2's and a host's); USES limits the pairing to
the records and members the netcode reaches. Fields pair by position, and each pair must agree on offset and size.
Methods pair by the original's address in their names (_4C6F80), else by the same name, else by the name without an
address; what stays unpaired is listed for a human.
"""

from __future__ import annotations

import json
import re
import sys
from collections import defaultdict

ADDRESS = re.compile(r"_([0-9A-F]{6})$")


def base(name: str) -> str:
    return ADDRESS.sub("", name)


def address(name: str) -> str | None:
    m = ADDRESS.search(name)
    return m.group(1) if m else None


def pair_fields(a: dict, b: dict) -> tuple[dict, list[str]]:
    out, problems = {}, []
    fa, fb = a["fields"], b["fields"]
    if len(fa) != len(fb):
        problems.append(f"{a['name']}: {len(fa)} fields here, {len(fb)} there")
    for x, y in zip(fa, fb):
        if x["offset_bits"] != y["offset_bits"] or x["size"] != y["size"] or x["bitfield"] != y["bitfield"]:
            problems.append(
                f"{a['name']}.{x['name']} @{x['offset_bits'] // 8}/{x['size']} vs {y['name']} @{y['offset_bits'] // 8}/{y['size']}"
            )
        out[x["name"]] = y["name"]
    return out, problems


def pair_methods(a: dict, b: dict, wanted: set[str]) -> tuple[dict, list[str]]:
    by_addr = defaultdict(list)
    by_name = defaultdict(list)
    by_base = defaultdict(list)
    for m in b["methods"]:
        if address(m["name"]):
            by_addr[address(m["name"])].append(m["name"])
        by_name[m["name"]].append(m["name"])
        by_base[base(m["name"])].append(m["name"])
    out, missing = {}, []
    for name in sorted(wanted):
        hit = (
            (address(name) and by_addr.get(address(name)))
            or by_name.get(name)
            or by_base.get(base(name))
        )
        if hit:
            out[name] = sorted(set(hit))
        else:
            missing.append(name)
    return out, missing


def main() -> None:
    src, dst, uses = (json.load(open(p)) for p in sys.argv[1:4])
    want_fields = defaultdict(set)
    want_methods = defaultdict(set)
    for u in uses["uses"]:
        parts = u["name"].split("::")
        owner, member = "::".join(parts[:-1]), parts[-1]
        if u["kind"] == "FIELD_DECL":
            want_fields[owner].add(member)
        elif u["kind"] in ("CXX_METHOD", "CONSTRUCTOR"):
            want_methods[owner].add(member)
    result = {"fields": {}, "methods": {}, "problems": [], "unpaired_methods": {}, "missing_records": []}
    for owner in sorted(set(want_fields) | set(want_methods)):
        a, b = src["records"].get(owner), dst["records"].get(owner)
        if a is None:
            continue
        if b is None:
            result["missing_records"].append(owner)
            continue
        fields, problems = pair_fields(a, b)
        result["fields"][owner] = {k: v for k, v in fields.items() if k in want_fields[owner]}
        result["problems"] += [p for p in problems if any(f".{w} " in p or p.startswith(f"{owner}:") for w in want_fields[owner])]
        methods, missing = pair_methods(a, b, want_methods[owner])
        result["methods"][owner] = methods
        if missing:
            result["unpaired_methods"][owner] = missing
    json.dump(result, sys.stdout, indent=1)
    n_f = sum(len(v) for v in result["fields"].values())
    n_m = sum(len(v) for v in result["methods"].values())
    n_u = sum(len(v) for v in result["unpaired_methods"].values())
    print(
        f"fields paired {n_f}, problems {len(result['problems'])}; methods paired {n_m}, unpaired {n_u}; "
        f"records missing there {len(result['missing_records'])}",
        file=sys.stderr,
    )


if __name__ == "__main__":
    main()
