#!/usr/bin/env python3
"""Generate reg2client's game boundary from reG2's game model and the engine's uses of it.

gen_boundary.py MODEL USES OUT_DIR

MODEL: game_model.py over reG2's headers. USES: the engine's references into the game (netapi.json: one record per
declaration, with the netcode files using it). Writes, under OUT_DIR:

- include/reg2client/game_generated.hpp: the game's enums, the value types, the handles, and the tables the host
  fills (layouts, operations, globals, functions);
- include/reg2client/game_views.hpp: the views (a handle's `->`), the globals and the free functions by reG2's names;
- adapters/reg2/game_reg2.inc: reG2's tables, from its own classes.
"""

from __future__ import annotations

import json
import re
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

# Written by hand (fix16.hpp, ang16.hpp: reG2's own, copied): their operators are the engine's arithmetic.
HAND_VALUES = {"Fix16", "Ang16"}
# Value types the engine copies: every member, in the game's order (the host's must match). Plain records reached
# by value from a used member join them (values()).
VALUES = {
    "BitSet32",
    "CameraPos",
    "CarAIFlags32",
    "Fix16_Point",
    "Fix16_Point_POD",
    "Fix16_Vec",
    "Network_InputData",
    "PedFlags32",
    "PedFlags8",
    "SoundPos",
    "WorldRect",
    "car_info",
    "gmp_block_info",
    "gmp_map_zone",
    "SCR_CMD_HEADER",
    "Vert",
}
# Function pointer typedefs the model doesn't resolve (Source/gbh_graphics.hpp), by what they spell
ALIASES = {
    "T_gbh_DrawQuad": "void (*)(s32, STexture *, Vert *, s32)",
    "T_gbh_DrawFlatRect": "s32 (*)(Vert *, s32)",
}
# Globals the engine defines or declares itself (engine/netplay.cpp defines gNetPlay; engine/dev/checks.cpp declares
# the grid's pools), which are the host's
EXTRA_GLOBALS = {
    "gNetPlay": "NetPlay",
    "gGridCell_Pool": "GridCell_Pool *",
    "gGridSpriteLink_Pool": "GridSpriteLink_Pool *",
    "gNumDummyChars": "u8",
    "gLightGrid": "Light **",
}
# Records the engine only sizes or allocates (engine/sound_pool.cpp): a view with its size alone
EXTRA_VIEWS = {"SoundPosEntry"}
# Default arguments the model can't read: methods a macro declares (Source/Pool.hpp's PORT_POOL_ROOM)
DEFAULTS = {("PortFree", "upTo"): "PoolSize", ("PortRoom", "n"): "1"}
# The hooks reG2's port/src/net_hooks.cpp doesn't start at zero
HOOK_DEFAULTS = {"gPortNetPaceUs": "-1", "gPortTrafficCap": "16", "gPortSpawnPlayers": "1"}
# reG2's port layer (port/src): the netcode's own state or host services, not the game's (hooks.hpp, host.hpp).
PORT_RECORDS = {"PortGlobal", "PortMixerStats", "PortRand::Scope", "PortSoundStats", "PortUiCentred"}
SCALARS = {
    "bool": "bool",
    "char": "char",
    "signed char": "int8_t",
    "unsigned char": "uint8_t",
    "short": "int16_t",
    "unsigned short": "uint16_t",
    "int": "int32_t",
    "unsigned int": "uint32_t",
    "long": "long",
    "unsigned long": "unsigned long",
    "long long": "int64_t",
    "unsigned long long": "uint64_t",
    "float": "float",
    "double": "double",
    "wchar_t": "wchar_t",
    "void": "void",
    "s8": "int8_t",
    "u8": "uint8_t",
    "s16": "int16_t",
    "u16": "uint16_t",
    "s32": "int32_t",
    "u32": "uint32_t",
    "f32": "float",
    "f64": "double",
    "char_type": "char",
    "wchar_type": "wchar_t",
    "DWORD": "uint32_t",
    "BYTE": "uint8_t",
    "WORD": "uint16_t",
    "BOOL": "int32_t",
    "size_t": "size_t",
    "int8_t": "int8_t",
    "uint8_t": "uint8_t",
    "int16_t": "int16_t",
    "uint16_t": "uint16_t",
    "int32_t": "int32_t",
    "uint32_t": "uint32_t",
    "int64_t": "int64_t",
    "uint64_t": "uint64_t",
}
NETCODE_DIRS = ("engine", "session", "core", "transport", "dev")


def anon(name: str) -> str:
    """An anonymous record's name without its folder (one decomp's header path spelled two ways is one record)."""
    return re.sub(r"\((anonymous \w+|unnamed \w+) at [^)]*?([^/]+:\d+:\d+)\)", r"(\1 at \2)", name)


def ident(name: str) -> str:
    return re.sub(r"_+$", "", re.sub(r"[^A-Za-z0-9_]+", "_", name))


# --- a C++ type spelling as a tree ---


@dataclass(frozen=True)
class T:
    kind: str  # name, ptr, ref, array, fn
    name: str = ""
    inner: "T | None" = None
    dims: tuple[str, ...] = ()
    result: "T | None" = None
    params: tuple["T", ...] = ()
    const: bool = False


def split_args(s: str) -> list[str]:
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "<(":
            depth += 1
        elif ch in ">)":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse(s: str) -> T:
    s = ALIASES.get(s.strip(), s).strip()
    s = re.sub(r"\b(struct|class|union|enum|volatile)\s+", "", s)
    m = re.fullmatch(r"(.+?)\s*\(\*\)\s*\((.*)\)", s)
    if m:
        ps = [] if m.group(2).strip() in ("", "void") else [parse(p) for p in split_args(m.group(2))]
        return T("fn", result=parse(m.group(1)), params=tuple(ps))
    top_const = bool(re.search(r"(\*|&)\s*const$", s))
    s = re.sub(r"\s*const$", "", s) if top_const else s
    m = re.fullmatch(r"(.+?)\s*((?:\[[^\]]*\])+)", s)
    if m:
        return T("array", inner=parse(m.group(1)), dims=tuple(re.findall(r"\[([^\]]*)\]", m.group(2))))
    if s.endswith("&"):
        return T("ref", inner=parse(s[:-1]), const=top_const)
    if s.endswith("*"):
        return T("ptr", inner=parse(s[:-1]), const=top_const)
    const = bool(re.match(r"^const\b", s)) or bool(re.search(r"\bconst$", s))
    s = re.sub(r"^const\s+|\s+const$", "", s).strip()
    return T("name", name=re.sub(r"\s+", " ", s), const=const)


def substitute(spelling: str, binding: dict[str, str]) -> str:
    for k, v in binding.items():
        spelling = re.sub(rf"\b{re.escape(k)}\b", v, spelling)
    return spelling


@dataclass
class Uses:
    fields: dict[str, set[str]] = field(default_factory=lambda: defaultdict(set))
    methods: dict[str, set[str]] = field(default_factory=lambda: defaultdict(set))
    globals: dict[str, str] = field(default_factory=dict)
    functions: set[str] = field(default_factory=set)


def read_uses(path: Path) -> Uses:
    out = Uses()
    for u in json.loads(path.read_text())["uses"]:
        if not any(f.split("/")[0] in NETCODE_DIRS or f == "maps.cpp" for f in u["files"]):
            continue
        if not u["decl"].startswith("Source/"):
            continue
        parts = anon(u["name"]).split("::")
        owner, member = "::".join(parts[:-1]), parts[-1]
        if u["kind"] == "FIELD_DECL":
            out.fields[owner].add(member)
        elif u["kind"] in ("CXX_METHOD", "CONSTRUCTOR"):
            out.methods[owner].add(member)
        elif u["kind"] == "VAR_DECL" and not owner:
            out.globals[member] = u["type"]
        elif u["kind"] == "FUNCTION_DECL" and not owner:
            out.functions.add(member)
    return out


class Gen:
    def __init__(self, model: dict, uses: Uses) -> None:
        self.records: dict[str, dict] = {anon(k): v for k, v in model["records"].items()}
        self.enums: dict[str, dict] = model["enums"]
        self.functions: dict[str, dict] = model["functions"]
        self.typedefs: dict[str, str] = {k: v["type"] for k, v in model.get("typedefs", {}).items()}
        self.uses = uses
        self.uses.globals.update(EXTRA_GLOBALS)
        self.enum_spellings = {self.enum_spelling(e): e for e in self.enums}
        self.instances: dict[str, str] = {}  # instantiation spelling -> its template's name
        self.values = self.value_closure()
        self.views = self.view_closure()

    # --- names ---

    def enum_spelling(self, e: str) -> str:
        return e.split("::(unnamed")[0] + "::Type" if "(unnamed" in e and not e.startswith("(unnamed") else e

    def resolve(self, name: str, scope: str = "") -> str | None:
        """The record a name spells, from within <scope>: nested names first, then global ones, then templates."""
        if name in self.typedefs and name not in self.records:
            target = parse(self.typedefs[name])
            return self.resolve(target.name, scope) if target.kind == "name" else None
        parts = scope.split("::") if scope else []
        while True:
            cand = "::".join(parts + [name])
            if cand in self.records:
                return cand
            if not parts:
                break
            parts.pop()
        m = re.fullmatch(r"(\w+)<(.*)>", name)
        if m and m.group(1) in self.records and self.records[m.group(1)].get("template_params"):
            self.instantiate(name, m.group(1), split_args(m.group(2)))
            return name
        return None

    def instantiate(self, spelling: str, template: str, args: list[str]) -> None:
        if spelling in self.records:
            return
        t = self.records[template]
        binding = dict(zip(t["template_params"], args))
        self.records[spelling] = {
            **t,
            "name": spelling,
            "template_params": None,
            "fields": [{**f, "type": substitute(f["type"], binding)} for f in t["fields"]],
            "methods": [
                {
                    **m,
                    "result": substitute(m["result"], binding),
                    "params": [
                        {
                            **p,
                            "type": substitute(p["type"], binding),
                            "resolved": substitute(self.default(m["name"], p), binding) if self.default(m["name"], p) else None,
                        }
                        for p in m["params"]
                    ],
                }
                for m in t["methods"]
            ],
        }
        self.instances[spelling] = template

    def anonymous(self, rec: str) -> list[str]:
        """A record's anonymous unions and structs, whose members its code names as its own."""
        return [k for k in self.records if k.startswith(rec + "::(anonymous ")]

    @staticmethod
    def default(method: str, param: dict) -> str | None:
        if "resolved" in param:
            return param["resolved"]
        if (method, param["name"]) in DEFAULTS:
            return DEFAULTS[(method, param["name"])]
        d = param.get("default")
        return d if d and not any(c in d for c in ";{}") and len(d) < 80 else None

    def used_fields(self, rec: str) -> set[str]:
        out = self.uses.fields.get(rec, set()) | self.uses.fields.get(self.instances.get(rec, "\0"), set())
        # A pool's element: the engine walks its free list (internal.hpp FreeSlots, a template the uses can't see into)
        if any(re.fullmatch(rf"(Pool|PoolBasic)<{re.escape(rec)}, \d+>", i) for i in self.instances):
            out |= {f["name"] for f in self.records[rec]["fields"] if f["name"] == "mpNext"}
        for a in self.anonymous(rec):
            out |= self.used_fields(a)
        return out

    def used_methods(self, rec: str) -> set[str]:
        return self.uses.methods.get(rec, set()) | self.uses.methods.get(self.instances.get(rec, "\0"), set())

    def records_in(self, t: T, scope: str) -> list[tuple[str, bool]]:
        """The records a type names, each with whether it is reached by value (embedded) or through a pointer."""
        if t.kind == "name":
            r = self.resolve(t.name, scope)
            return [(r, True)] if r else []
        if t.kind in ("ptr", "ref"):
            return [(r, False) for r, _ in self.records_in(t.inner, scope)]
        if t.kind == "array":
            return self.records_in(t.inner, scope)
        if t.kind == "fn":
            return [(r, False) for p in (t.result, *t.params) for r, _ in self.records_in(p, scope)]
        return []

    def plain(self, rec: str) -> bool:
        r = self.records[rec]
        if any(not (b in self.records and self.plain(b)) for b in r["bases"]):
            return False
        return r["size"] is not None and 0 < r["size"] <= 64 and all(
            "*" not in f["canonical"] and "(" not in f["canonical"] for f in r["fields"]
        )

    def value_closure(self) -> set[str]:
        values = set(VALUES)
        for owner, names in self.uses.fields.items():
            r = self.records.get(owner)
            for f in r["fields"] if r else []:
                if f["name"] not in names:
                    continue
                for rec, by_value in self.records_in(parse(f["type"]), owner):
                    if by_value and rec not in HAND_VALUES and self.plain(rec) and not self.used_methods(rec):
                        values.add(rec)
        values = {v for v in values if v in self.records and self.plain(v) or v in VALUES}
        grow = True
        while grow:
            grow = False
            for v in list(values):
                r = self.records.get(v)
                for b in r["bases"] if r else []:
                    if b not in values:
                        values.add(b)
                        grow = True
                for f in r["fields"] if r else []:
                    for rec, by_value in self.records_in(parse(f["type"]), v):
                        if by_value and rec not in values | HAND_VALUES:
                            values.add(rec)
                            grow = True
        return {v for v in values if v in self.records}

    def view_closure(self) -> list[str]:
        roots = set()
        for owner in set(self.uses.fields) | set(self.uses.methods):
            if owner in self.records and not self.records[owner].get("template_params") and "(anonymous " not in owner:
                roots.add(owner)
        for t in self.uses.globals.values():
            roots |= {r for r, _ in self.records_in(parse(t), "")}
        for f in self.uses.functions:
            d = self.functions.get(f)
            for p in (d["result"], *[p["type"] for p in d["params"]]) if d else ():
                roots |= {r for r, _ in self.records_in(parse(p), "")}
        roots |= EXTRA_VIEWS
        views: set[str] = set()
        todo = [r for r in roots if r not in self.values | HAND_VALUES | PORT_RECORDS]
        while todo:
            v = todo.pop()
            if v in views:
                continue
            views.add(v)
            r = self.records[v]
            todo += [rb for b in r["bases"] if (rb := self.resolve(b)) and rb not in views]
            types = [f["type"] for f in r["fields"] if f["name"] in self.used_fields(v)]
            for m in r["methods"]:
                if m["name"] in self.used_methods(v):
                    types += [m["result"], *[p["type"] for p in m["params"]]]
            for t in types:
                for rec, _ in self.records_in(parse(t), v):
                    if rec not in self.values | HAND_VALUES | PORT_RECORDS and rec not in views:
                        todo.append(rec)
        return sorted(views)

    # --- the library's spelling of a type ---

    def lib(self, t: T, scope: str = "", decl: str = "") -> str:
        """C++ declaration of <decl> (or the type alone) in the library's terms."""
        if t.kind == "fn":
            ps = ", ".join(self.lib(p, scope) for p in t.params)
            return f"{self.lib(t.result, scope)} (*{decl})({ps})"
        if t.kind == "array":
            return self.lib(t.inner, scope, f"{decl}{''.join(f'[{d}]' for d in t.dims)}")
        if t.kind == "ref":
            inner = t.inner
            if inner.kind == "array":
                return self.lib(inner, scope, f"(&{decl})")
            rec = self.resolve(inner.name, scope) if inner.kind == "name" else None
            if rec in self.views:  # a reference to a game object is its view, by value (as tools/port_net.py has it)
                return f"{ident(rec)}View{' ' + decl if decl else ''}"
            return f"{'const ' if inner.const else ''}{self.lib(inner, scope)}&{' ' + decl if decl else ''}"
        if t.kind == "ptr":
            inner = t.inner
            rec = self.resolve(inner.name, scope) if inner.kind == "name" else None
            if rec in self.views:
                base = f"{ident(rec)}Ptr"
            elif inner.kind == "ptr":
                base = f"{self.lib(inner, scope)}*"
            elif inner.kind == "fn":
                return self.lib(inner, scope, f"*{decl}")
            elif rec in self.values or inner.kind == "name" and (inner.name in SCALARS or inner.name in HAND_VALUES):
                base = f"{'const ' if inner.const else ''}{self.lib(inner, scope)}*"
            else:
                base = "void*"
            return f"{base}{' ' + decl if decl else ''}"
        n = t.name
        if n in self.typedefs and n not in SCALARS and n not in self.records:
            return self.lib(parse(self.typedefs[n]), scope, decl)
        if n in SCALARS:
            base = SCALARS[n]
        elif n in PORT_RECORDS:
            base = n.split("::")[-1]
        elif n in HAND_VALUES:
            base = n
        elif n in self.enum_spellings or n in self.enums:
            base = n
        else:
            rec = self.resolve(n, scope)
            if rec in self.values:
                base = ident(rec)
            elif rec in self.views:
                base = f"{ident(rec)}View"
            elif any(n == e.rsplit("::", 1)[-1] or n == self.enum_spelling(e).rsplit("::", 1)[-1] for e in self.enums):
                base = next(self.enum_spelling(e) for e in self.enums if n in (e.rsplit("::", 1)[-1], self.enum_spelling(e).rsplit("::", 1)[-1]))
            else:
                base = f"/* {n} */ void"
        return f"{base}{' ' + decl if decl else ''}"

    # --- emitters ---

    def emit_enums(self) -> list[str]:
        out = ["// The game's enums: reG2's names, the original game's values."]
        typed: set[str] = set()
        for name, e in sorted(self.enums.items(), key=lambda kv: kv[1]["at"]):
            if not e["constants"] or "/Source/" not in e["at"] or "/port/" in e["at"]:
                continue
            under = SCALARS.get(e["underlying"], e["underlying"])
            consts = ",\n".join(f"    {c['name']} = {c['value']}" for c in e["constants"])
            if name.startswith("(unnamed") or "<anon@" in name:
                out.append(f"enum : {under}\n{{\n{consts}\n}};")
            elif "(unnamed" in name:
                ns = name.split("::(unnamed")[0]
                if ns in self.records:
                    continue  # a class's own enum: its constants come with the class (not the engine's)
                kind = "Type " if ns not in typed else ""
                typed.add(ns)
                out.append(f"namespace {ns}\n{{\nenum {kind}: {under}\n{{\n{consts}\n}};\n}} // namespace {ns}")
            elif "::" in name:
                outer, inner = name.rsplit("::", 1)
                if outer in self.records:
                    continue
                out.append(f"namespace {outer}\n{{\nenum {inner} : {under}\n{{\n{consts}\n}};\n}} // namespace {outer}")
            else:
                scoped = "class " if e["scoped"] else ""
                out.append(f"enum {scoped}{name} : {under}\n{{\n{consts}\n}};")
        return out

    def emit_values(self) -> list[str]:
        out = ["// The value types the engine copies: every member, in the game's order (the host's must match)."]
        done: set[str] = set()
        # Records holding a pointer or a handle, whose size the model (a 64-bit build) gives for 8-byte pointers only
        pointer_sized: set[str] = set()

        def one(name: str) -> None:
            if name in done:
                return
            done.add(name)
            r = self.records[name]
            for f in r["fields"]:
                for rec, by_value in self.records_in(parse(f["type"]), name):
                    if by_value and rec in self.values:
                        one(rec)
            lines = []
            for f in r["fields"]:
                d = self.lib(parse(f["type"]), name, f["name"])
                if f["bitfield"] is not None:
                    d += f" : {f['bitfield']}"
                lines.append(f"    {d};")
            kw = "union" if r["kind"] == "UNION_DECL" else "struct"
            for b in r["bases"]:
                one(b)
            bases = (" : " + ", ".join(f"public {ident(b)}" for b in r["bases"])) if r["bases"] else ""
            nested = {rec for f in r["fields"] for rec, _ in self.records_in(parse(f["type"]), name)}
            if any("*" in line or "Ptr " in line for line in lines) or nested & pointer_sized:
                pointer_sized.add(name)
            size = f"sizeof({ident(name)}) == {r['size']}"
            check = f"sizeof(void*) != 8 || {size}" if name in pointer_sized else size
            out.append(f"{kw} {ident(name)}{bases}\n{{\n" + "\n".join(lines) + f"\n}};\nstatic_assert({check});")

        for v in sorted(self.values):
            one(v)
        fwd = [f"{'union' if self.records[v]['kind'] == 'UNION_DECL' else 'struct'} {ident(v)};" for v in sorted(self.values)]
        return out[:1] + fwd + out[1:]

    def members(self, rec: str) -> list[dict]:
        wanted = self.used_fields(rec)
        fields = list(self.records[rec]["fields"])
        for a in self.anonymous(rec):
            fields += self.members(a)
        return [f for f in fields if f["name"] in wanted]

    def methods(self, rec: str) -> list[dict]:
        wanted = self.used_methods(rec)
        seen: dict[str, int] = defaultdict(int)
        out = []
        for m in self.records[rec]["methods"]:
            if m["name"] not in wanted or m["kind"] == "CONSTRUCTOR" or m["name"].startswith("operator"):
                continue
            seen[m["name"]] += 1
            out.append({**m, "slot": m["name"] if seen[m["name"]] == 1 else f"{m['name']}_{seen[m['name']]}"})
        return out

    def view_order(self) -> list[str]:
        order: list[str] = []
        visiting: set[str] = set()

        def visit(v: str) -> None:
            if v in order or v in visiting:
                return
            visiting.add(v)
            for b in self.records[v]["bases"]:
                if self.resolve(b) in self.views:
                    visit(self.resolve(b))
            for f in self.members(v):
                for rec, by_value in self.records_in(parse(f["type"]), v):
                    if by_value and rec in self.views:
                        visit(rec)
            visiting.discard(v)
            order.append(v)

        for v in self.views:
            visit(v)
        return order

    def member_decl(self, v: str, f: dict) -> str:
        n = ident(v)
        t = parse(f["type"])
        off = f"Layouts().{n}.{f['name']}"
        if t.kind == "array":
            recs = [rec for rec, by_value in self.records_in(t.inner, v) if by_value and rec in self.views]
            if recs and t.inner.kind == "name":
                arr = f"{ident(recs[0])}View"
                for d in reversed(t.dims):
                    arr = f"ViewArray<{arr}, {d}>"
                return f"    {arr} {f['name']}{{At(self, {off})}};"
            ty = self.lib(t, v)
            return f"    {self.lib(t, v, '(&' + f['name'] + ')')} = Field<{ty}>(self, {off});"
        recs = [rec for rec, by_value in self.records_in(t, v) if by_value and rec in self.views]
        if recs and t.kind == "name":
            return f"    {ident(recs[0])}View {f['name']}{{At(self, {off})}};"
        ty = self.lib(t, v)
        return f"    {ty}& {f['name']} = Field<{ty}>(self, {off});"

    def emit_views(self) -> tuple[list[str], list[str], list[str]]:
        handles = ["// Handles: the host's objects, typed, never dereferenced by the library."]
        tables = ["// Each class's layout (the host's offset of each member the engine reads) and operations."]
        views = []
        for v in self.views:
            handles.append(f"struct {ident(v)}View;\nusing {ident(v)}Ptr = Handle<{ident(v)}View>;")
        for v in self.view_order():
            n = ident(v)
            lay = "".join(f"    uint32_t {f['name']};\n" for f in self.members(v))
            tables.append(f"// {v}\nstruct {n}Layout\n{{\n    uint32_t size;\n{lay}}};")
            ops = []
            body = [self.member_decl(v, f) for f in self.members(v)]
            for m in self.methods(v):
                ps = [(parse(p["type"]), p["name"] or f"a{i}") for i, p in enumerate(m["params"])]
                defaults = [self.default(m["name"], p) for p in m["params"]]
                self_t = [] if m["static"] else [f"{n}Ptr"]
                ops.append(f"    {self.lib(parse(m['result']), v, '(*' + m['slot'] + ')')}({', '.join(self_t + [self.lib(p, v) for p, _ in ps])});")
                sig = ", ".join(self.lib(p, v, a) + (f" = {d}" if d else "") for (p, a), d in zip(ps, defaults))
                args = ", ".join(a for _, a in ps)
                call = args if m["static"] else (f"{n}Ptr(self)" + (", " + args if args else ""))
                res = self.lib(parse(m["result"]), v)
                ret = "" if res == "void" else "return "
                if m["static"]:
                    body.append(f"    static {res} {m['name']}({sig})\n    {{\n        {ret}Ops().{n}.{m['slot']}({call});\n    }}")
                else:
                    body.append(f"    {res} {m['name']}({sig}) const\n    {{\n        {ret}Ops().{n}.{m['slot']}({call});\n    }}")
            tables.append(f"struct {n}Ops\n{{\n" + "\n".join(ops) + ("\n" if ops else "") + "};")
            base_views = [self.resolve(b) for b in self.records[v]["bases"] if self.resolve(b) in self.views]
            inherit = (" : " + ", ".join(f"{ident(b)}View" for b in base_views)) if base_views else ""
            init = ", ".join([f"{ident(b)}View(p)" for b in base_views] + ["self(p)"])
            nested = []
            for en, e in sorted(self.enums.items()):
                if not en.startswith(v + "::") or "::" in en[len(v) + 2 :].split("(")[0]:
                    continue
                under = SCALARS.get(e["underlying"], e["underlying"])
                consts = ", ".join(f"{c['name']} = {c['value']}" for c in e["constants"])
                inner = en[len(v) + 2 :]
                label = "" if inner.startswith("(") else inner + " "
                nested.append(f"    enum {label}: {under}\n    {{\n        {consts}\n    }};")
            views.append(
                f"// {v}\nstruct {n}View{inherit}\n{{\n    void* self;\n    REG2CLIENT_VIEW_INLINE explicit {n}View(void* p) : {init}\n    {{\n    }}\n"
                f"    {n}View* operator->()\n    {{\n        return this;\n    }}\n"
                f"    static uint32_t Size()\n    {{\n        return Layouts().{n}.size;\n    }}\n"
                f"    // An embedded object's address (reG2's &player->mCamera): its handle\n"
                f"    {n}Ptr operator&() const\n    {{\n        return {n}Ptr(self);\n    }}\n"
                + "\n".join(nested + body)
                + ("\n" if body or nested else "")
                + "};"
            )
        return handles, tables, views

    def emit_tables(self) -> list[str]:
        lay = "\n".join(f"    {ident(v)}Layout {ident(v)};" for v in self.views)
        ops = "\n".join(f"    {ident(v)}Ops {ident(v)};" for v in self.views)
        glob = [f"    void* {g}; // {t}" for g, t in sorted(self.uses.globals.items()) if not g.startswith("gPort")]
        fns = []
        for f in sorted(self.uses.functions):
            d = self.functions.get(f)
            if d:
                ps = ", ".join(self.lib(parse(p["type"])) for p in d["params"])
                fns.append(f"    {self.lib(parse(d['result']), '', '(*' + f + ')')}({ps});")
        return [
            f"struct LayoutTable\n{{\n{lay}\n}};",
            f"struct OpsTable\n{{\n{ops}\n}};",
            "// The address of each game global the engine reads, by reG2's name\nstruct GlobalTable\n{\n" + "\n".join(glob) + "\n};",
            "struct FunctionTable\n{\n" + "\n".join(fns) + "\n};",
        ]

    def emit_globals(self) -> list[str]:
        out = ["// The game's globals, by reG2's name: each reads the host's at every use."]
        for g, t in sorted(self.uses.globals.items()):
            if g.startswith("gPort"):
                continue
            p = parse(t)
            if p.kind == "ptr" and p.inner.kind == "name" and self.resolve(p.inner.name) in self.views:
                out.append(f"inline constexpr GlobalPtr<{ident(self.resolve(p.inner.name))}Ptr, &GlobalTable::{g}> {g}{{}};")
            elif p.kind == "name" and self.resolve(p.name) in self.views:
                out.append(f"inline constexpr GlobalObject<{ident(self.resolve(p.name))}Ptr, &GlobalTable::{g}> {g}{{}};")
            elif p.kind == "array":
                out.append(f"inline constexpr GlobalValue<{self.lib(p)}, &GlobalTable::{g}> {g}{{}};")
            else:
                out.append(f"inline constexpr GlobalValue<{self.lib(p)}, &GlobalTable::{g}> {g}{{}};")
        return out

    def emit_function_wrappers(self) -> list[str]:
        out = ["// The game's free functions, by reG2's name."]
        for f in sorted(self.uses.functions):
            d = self.functions.get(f)
            if not d:
                continue
            ps = [(parse(p["type"]), p["name"] or f"a{i}") for i, p in enumerate(d["params"])]
            res = self.lib(parse(d["result"]))
            ret = "" if res == "void" else "return "
            sig = ", ".join(self.lib(p, "", a) for p, a in ps)
            out.append(f"inline {res} {f}({sig})\n{{\n    {ret}TheGame().functions.{f}({', '.join(a for _, a in ps)});\n}}")
        return out

    def emit_hooks(self, variables: dict[str, dict]) -> list[str]:
        """reG2's port/src/net_hooks.hpp: what the game's code asks the netcode, set by the netcode (Init returns them)."""
        hooks = sorted(
            (k, v) for k, v in variables.items() if "net_hooks.hpp" in v["at"] and (k.startswith("gPort") or k.startswith("port_"))
        )
        members = []
        for name, v in hooks:
            default = HOOK_DEFAULTS.get(name)
            init = f" = {default}" if default is not None else "{}"
            members.append(f"    {self.lib(parse(v['type']), '', name)}{init};")
        refs = [f"inline auto& {name} = gHooks.{name};" for name, _ in hooks]
        return (
            ["// reG2's port/src/net_hooks.hpp: what the game's code consults, which the netcode sets (Init returns them)."]
            + ["struct Hooks\n{\n" + "\n".join(members) + "\n};"]
            + ["extern Hooks gHooks;"]
            + ["// By reG2's names, for the engine's code"]
            + refs
        )

    def emit_reg2_adapter(self) -> str:
        out = [
            "// reG2's tables, from its own classes: generated by tools/gen_boundary.py, do not edit. Include after",
            "// the game's headers and reg2client/game.hpp, and with the pool instances by their identifiers (using",
            "// Pool_Car_306 = Pool<Car, 306>): a template's comma would split offsetof's arguments.",
            "static const reg2client::LayoutTable kReg2Layouts = {",
        ]
        for v in self.views:
            # reG2's own spelling (Object::TAny), but a template's identifier: offsetof can't take its comma
            cls = ident(v) if "<" in v else v
            ms = ", ".join(f".{f['name']} = (uint32_t)offsetof({cls}, {f['name']})" for f in self.members(v))
            out.append(f"    .{ident(v)} = {{.size = (uint32_t)sizeof({cls}){', ' + ms if ms else ''}}},")
        out.append("};")
        return "\n".join(out)


def main() -> None:
    model = json.loads(Path(sys.argv[1]).read_text())
    uses = read_uses(Path(sys.argv[2]))
    out = Path(sys.argv[3])
    g = Gen(model, uses)
    handles, tables, views = g.emit_views()
    head = ["// Generated by tools/gen_boundary.py from reG2's headers: do not edit.", "#pragma once", "// clang-format off"]
    generated = head + ["namespace reg2client\n{"] + g.emit_enums() + handles + g.emit_values() + tables + g.emit_tables() + ["} // namespace reg2client"]
    view_file = head + ['#include "globals.hpp"', '#include "view_array.hpp"', "namespace reg2client\n{"] + views + g.emit_globals() + g.emit_function_wrappers() + ["} // namespace reg2client"]
    inc = out / "include/reg2client"
    inc.mkdir(parents=True, exist_ok=True)
    hooks = head + ['#include "game.hpp"', '#include "port_stats.hpp"', "namespace reg2client\n{"] + g.emit_hooks(model["variables"]) + ["} // namespace reg2client"]
    (inc / "hooks.hpp").write_text("\n\n".join(hooks) + "\n")
    (inc / "game_generated.hpp").write_text("\n\n".join(generated) + "\n")
    (inc / "game_views.hpp").write_text("\n\n".join(view_file) + "\n")
    ad = out / "adapters/reg2/game_reg2.inc"
    ad.parent.mkdir(parents=True, exist_ok=True)
    ad.write_text(g.emit_reg2_adapter() + "\n")
    print(f"views {len(g.views)} ({len(g.instances)} template instances), values {len(g.values)}, globals {len(uses.globals)}, functions {len(uses.functions)}", file=sys.stderr)


if __name__ == "__main__":
    main()
