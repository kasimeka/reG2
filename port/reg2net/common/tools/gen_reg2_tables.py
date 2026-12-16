#!/usr/bin/env python3
"""Write reG2's operations, globals and functions tables from the boundary's declarations.

gen_reg2_tables.py BOUNDARY_DIR > adapters/reg2/game_reg2_tables.inc

The boundary (include/reg2client/game_generated.hpp) names every operation, global and free function by reG2's own
name, so reG2's entry for each calls the member, global or function of that name: handles become reG2's pointers, the
library's value types reG2's (layout-identical, CastVal), and back for what they return. The layouts are
gen_boundary.py's (game_reg2.inc).
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

# The library's value types reG2 has under the same name and layout
VALUES = {"Fix16", "Ang16", "Fix16_Point"}
DECL = re.compile(r"\s*(.+?) \(\*(\w+)\)\((.*)\);")
POOL = re.compile(r"^(Pool|PoolBasic)_(\w+)_(\d+)$")
# Operations the boundary has for every pool that reG2's pool of that class can't instantiate (its Pool template's
# DeAllocate needs a PoolDeallocate member) and the engine never calls: left unset
UNSET = {("ScriptThread", "DeAllocate"), ("ScriptThread", "FindAndDeAllocate")}


def split_params(text: str) -> list[str]:
    return [p.strip() for p in text.split(",")] if text.strip() else []


def host_class(name: str) -> str:
    """reG2's class for a boundary class name: a pool instance is the template's."""
    m = POOL.match(name)
    return f"{m.group(1)}<{m.group(2)}, {m.group(3)}>" if m else name


def to_host(ptype: str, arg: str) -> str:
    if ptype.endswith("Ptr") and " " not in ptype:
        return f"ToHost<{host_class(ptype[:-3])}>({arg})"
    if ptype in VALUES:
        return f"CastVal<::{ptype}>({arg})"
    m = re.fullmatch(r"(const )?(\w+)([*&])", ptype)
    if m and m.group(2) in VALUES | {"gmp_block_info", "gmp_map_zone", "car_info", "SCR_CMD_HEADER", "SoundObject"}:
        return f"reinterpret_cast<{m.group(1) or ''}::{m.group(2)}{m.group(3)}>({arg})"
    return arg


def from_host(rtype: str, expr: str) -> str:
    if rtype == "void":
        return expr
    if rtype.endswith("Ptr") and " " not in rtype:
        return f"reg2client::{rtype}(const_cast<void*>(static_cast<const void*>({expr})))"
    if rtype in VALUES:
        return f"CastVal<reg2client::{rtype}>({expr})"
    m = re.fullmatch(r"(const )?(\w+)\*", rtype)
    if m and m.group(2) in VALUES | {"gmp_block_info", "gmp_map_zone", "car_info", "SCR_CMD_HEADER", "SoundObject"}:
        return f"reinterpret_cast<{m.group(1) or ''}reg2client::{m.group(2)}*>({expr})"
    return expr


def lib_type(t: str) -> str:
    """A boundary type as the adapter spells it, outside namespace reg2client."""
    return re.sub(r"\b(\w+Ptr|\w+View|Fix16|Ang16|Fix16_Point|gmp_block_info|gmp_map_zone|car_info|SCR_CMD_HEADER|SoundObject)\b",
                  r"reg2client::\1", t)


def entry(name: str, rtype: str, params: list[str], call: str) -> str:
    args = ", ".join(f"{lib_type(p)} a{i}" for i, p in enumerate(params))
    body = from_host(rtype, call)
    ret = "" if rtype == "void" else "return "
    return f"        .{name} = []({args}) -> {lib_type(rtype)} {{ {ret}{body}; }},"


def ops(text: str) -> list[str]:
    out = ["static const reg2client::OpsTable kReg2Ops = {"]
    for m in re.finditer(r"struct (\w+)Ops\n\{\n(.*?)\n\};", text, re.S):
        cls = m.group(1)
        lines = []
        decls = [d for d in (DECL.match(line) for line in m.group(2).splitlines()) if d]
        names = {d.group(2) for d in decls}
        pool = POOL.match(cls)
        for d in decls:
            rtype, name, params = d.group(1), d.group(2), split_params(d.group(3))
            if pool and (pool.group(2), name) in UNSET:
                lines.append(f"        .{name} = nullptr, // reG2's pool of {pool.group(2)} can't, and the engine never asks")
                continue
            # An overload the boundary tells apart by a suffix (AccumulateDamage_2): reG2's own name
            overload = re.fullmatch(r"(\w+)_\d", name)
            method = overload.group(1) if overload and overload.group(1) in names else name
            if params and params[0] == f"{cls}Ptr":
                args = ", ".join(to_host(p, f"a{i}") for i, p in enumerate(params) if i > 0)
                call = f"ToHost<{host_class(cls)}>(a0)->{method}({args})"
            else:  # a static member
                args = ", ".join(to_host(p, f"a{i}") for i, p in enumerate(params))
                call = f"{host_class(cls)}::{method}({args})"
            lines.append(entry(name, rtype, params, call))
        out.append(f"    .{cls} = {{")
        out.extend(lines)
        out.append("    },")
    out.append("};")
    return out


def globals_(text: str) -> list[str]:
    body = re.search(r"struct GlobalTable\n\{\n(.*?)\n\};", text, re.S).group(1)
    out = ["static const reg2client::GlobalTable kReg2Globals = {"]
    for line in body.splitlines():
        m = re.match(r"\s*void\* (\w+);", line)
        if m:
            out.append(f"    .{m.group(1)} = (void*)&{m.group(1)},")
    out.append("};")
    return out


def functions(text: str) -> list[str]:
    body = re.search(r"struct FunctionTable\n\{\n(.*?)\n\};", text, re.S).group(1)
    out = ["static const reg2client::FunctionTable kReg2Functions = {"]
    for line in body.splitlines():
        d = DECL.match(line)
        if d:
            rtype, name, params = d.group(1), d.group(2), split_params(d.group(3))
            args = ", ".join(to_host(p, f"a{i}") for i, p in enumerate(params))
            out.append(entry(name, rtype, params, f"::{name}({args})").replace("        .", "    .", 1))
    out.append("};")
    return out


def main() -> None:
    text = (Path(sys.argv[1]) / "include/reg2client/game_generated.hpp").read_text()
    head = [
        "// reG2's operations, globals and functions: generated by tools/gen_reg2_tables.py, do not edit. Include after",
        "// the game's headers, reg2client/game.hpp, and the ToHost and CastVal helpers.",
        "// clang-format off",
    ]
    print("\n".join(head + ops(text) + globals_(text) + functions(text)))


if __name__ == "__main__":
    main()
