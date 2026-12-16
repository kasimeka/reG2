#!/usr/bin/env python3
"""Read a GTA2 decomp's game model through libclang: every record, enum, global and free function its headers declare.

game_model.py COMPILE_DB SOURCE_FILE HEADER... > model.json

SOURCE_FILE picks the compile command (flags, defines, include paths) the headers are parsed with; the headers are
parsed together as one translation unit.
"""

# libclang's Python bindings carry no types.
# pyright: reportMissingTypeStubs=false, reportUnknownMemberType=false, reportUnknownVariableType=false
# pyright: reportUnknownArgumentType=false, reportAny=false

from __future__ import annotations

import json
import os
import shlex
import sys
import tempfile
from pathlib import Path

from clang import cindex

RECORDS = {cindex.CursorKind.STRUCT_DECL, cindex.CursorKind.CLASS_DECL, cindex.CursorKind.UNION_DECL}


def compile_args(db: Path, source: Path) -> list[str]:
    for entry in json.loads(db.read_text()):
        if Path(entry["file"]).resolve() == source.resolve():
            args = entry.get("arguments") or shlex.split(entry["command"])
            keep: list[str] = []
            skip = False
            for a in args[1:]:
                if skip:
                    skip = False
                    continue
                if a == "-o":
                    skip = True
                    continue
                if a == "-c" or Path(a).name == source.name:
                    continue
                keep.append(a)
            return keep
    sys.exit(f"{source}: not in {db}")


def qualname(c: cindex.Cursor) -> str:
    parts: list[str] = []
    while c is not None and c.kind != cindex.CursorKind.TRANSLATION_UNIT:
        parts.append(c.spelling or f"<anon@{c.location.line}>")
        c = c.semantic_parent
    return "::".join(reversed(parts))


def where(c: cindex.Cursor) -> str:
    return f"{c.location.file.name}:{c.location.line}" if c.location.file else "?"


def default_of(param: cindex.Cursor) -> str | None:
    """A parameter's default argument, as its tokens spell it."""
    tokens = [t.spelling for t in param.get_tokens()]
    if "=" not in tokens:
        return None
    return " ".join(tokens[tokens.index("=") + 1 :])


def params(c: cindex.Cursor) -> list[dict[str, object]]:
    return [{"name": a.spelling, "type": a.type.spelling, "default": default_of(a)} for a in c.get_arguments()]


def record(c: cindex.Cursor) -> dict[str, object]:
    t = c.type
    fields = []
    methods = []
    bases = []
    for ch in c.get_children():
        if ch.kind == cindex.CursorKind.FIELD_DECL:
            fields.append(
                {
                    "name": ch.spelling,
                    "type": ch.type.spelling,
                    "canonical": ch.type.get_canonical().spelling,
                    "offset_bits": t.get_offset(ch.spelling),
                    "bitfield": ch.get_bitfield_width() if ch.is_bitfield() else None,
                    "size": ch.type.get_size(),
                    "access": ch.access_specifier.name,
                }
            )
        elif ch.kind in (cindex.CursorKind.CXX_METHOD, cindex.CursorKind.CONSTRUCTOR):
            methods.append(
                {
                    "name": ch.spelling,
                    "kind": ch.kind.name,
                    "result": ch.result_type.spelling,
                    "params": params(ch),
                    "static": ch.is_static_method(),
                    "const": ch.is_const_method(),
                    "virtual": ch.is_virtual_method(),
                    "inline_body": ch.is_definition(),
                    "at": where(ch),
                }
            )
        elif ch.kind == cindex.CursorKind.CXX_BASE_SPECIFIER:
            bases.append(ch.type.get_canonical().spelling)
    return {
        "name": qualname(c),
        "kind": c.kind.name,
        "size": t.get_size(),
        "align": t.get_align(),
        "pod": t.is_pod(),
        "bases": bases,
        "fields": fields,
        "methods": methods,
        "at": where(c),
    }


def enum(c: cindex.Cursor) -> dict[str, object]:
    return {
        "name": qualname(c),
        "underlying": c.enum_type.get_canonical().spelling,
        "scoped": c.is_scoped_enum(),
        "constants": [
            {"name": k.spelling, "value": k.enum_value}
            for k in c.get_children()
            if k.kind == cindex.CursorKind.ENUM_CONSTANT_DECL
        ],
        "at": where(c),
    }


def main() -> None:
    db, source, headers = Path(sys.argv[1]), Path(sys.argv[2]), [Path(h) for h in sys.argv[3:]]
    args = compile_args(db, source) + shlex.split(os.environ.get("GAME_MODEL_EXTRA", ""))
    with tempfile.NamedTemporaryFile("w", suffix=".cpp", delete=False) as tu_file:
        tu_file.write("".join(f'#include "{h.resolve()}"\n' for h in headers))
    tu = cindex.Index.create().parse(tu_file.name, args=args)
    errors = [d.spelling for d in tu.diagnostics if d.severity >= cindex.Diagnostic.Error]
    if errors:
        sys.exit("parse errors:\n" + "\n".join(errors[:20]))
    records: dict[str, object] = {}
    enums: dict[str, object] = {}
    variables: dict[str, object] = {}
    functions: dict[str, object] = {}
    typedefs: dict[str, object] = {}
    for c in tu.cursor.walk_preorder():
        if c.location.file is None or not c.is_definition() and c.kind in RECORDS:
            continue
        name = qualname(c)
        if c.kind in RECORDS and c.is_definition():
            records.setdefault(name, record(c))
        elif c.kind == cindex.CursorKind.CLASS_TEMPLATE and c.is_definition():
            r = record(c)
            r["template_params"] = [
                p.spelling
                for p in c.get_children()
                if p.kind
                in (cindex.CursorKind.TEMPLATE_TYPE_PARAMETER, cindex.CursorKind.TEMPLATE_NON_TYPE_PARAMETER)
            ]
            records.setdefault(name, r)
        elif c.kind == cindex.CursorKind.ENUM_DECL and c.is_definition():
            enums.setdefault(name, enum(c))
        elif c.kind in (cindex.CursorKind.TYPEDEF_DECL, cindex.CursorKind.TYPE_ALIAS_DECL) and c.semantic_parent.kind in (
            cindex.CursorKind.TRANSLATION_UNIT,
            cindex.CursorKind.NAMESPACE,
        ):
            typedefs.setdefault(name, {"name": name, "type": c.underlying_typedef_type.get_canonical().spelling, "at": where(c)})
        elif c.kind == cindex.CursorKind.VAR_DECL and c.semantic_parent.kind in (
            cindex.CursorKind.TRANSLATION_UNIT,
            cindex.CursorKind.NAMESPACE,
        ):
            variables.setdefault(name, {"name": name, "type": c.type.spelling, "at": where(c)})
        elif c.kind == cindex.CursorKind.FUNCTION_DECL and c.semantic_parent.kind in (
            cindex.CursorKind.TRANSLATION_UNIT,
            cindex.CursorKind.NAMESPACE,
        ):
            functions.setdefault(
                name,
                {
                    "name": name,
                    "result": c.result_type.spelling,
                    "params": params(c),
                    "at": where(c),
                },
            )
    json.dump(
        {"records": records, "enums": enums, "variables": variables, "functions": functions, "typedefs": typedefs},
        sys.stdout,
        indent=1,
    )


if __name__ == "__main__":
    main()
