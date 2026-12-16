#!/usr/bin/env python3
"""Copy reG2's Source/fix16.hpp and ang16.hpp into the library, unchanged but for what ties them to reG2's build.

copy_fixed.py REG2_ROOT OUT_DIR

The includes of Function.hpp and windows.h go, the build's macros become the library's (decomp.hpp), the globals they
name become the library's (fixed.cpp defines them; the sine and cosine tables are the host's), and both sit in
namespace reg2client. Out-of-line members stay declared only: the engine uses none of them.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

RULES = [
    (r'#include "Function.hpp"\n', ""),
    (r"#include <windows.h>\n", ""),
    (r'#include "fix16.hpp"', '#include "fix16.hpp"'),
    (r"#ifndef INLINE_MODE\n\s*#define INLINE_MODE __forceinline\n#endif\n", ""),
    (r"\bINLINE_MODE\b", "REG2CLIENT_INLINE"),
    (r"\bEXPORT\b", "REG2CLIENT_EXPORT"),
    (r"\bPORT_CONST\b", "REG2CLIENT_PORT_CONST"),
    (r"(?m)^[ \t]*MATCH_FUNC\([^)]*\)[ \t]*\n", ""),
    (r"\b__forceinline\b", "inline"),
    (r"EXTERN_GLOBAL_ARRAY\((\w+), (\w+), \d+\);", r"extern \1* \2; // the host's (Game::tables)"),
    (r"EXTERN_GLOBAL\((class )?(\w+), (\w+)\);", r"extern \2 \3;"),
]


def convert(text: str, name: str) -> str:
    for pattern, repl in RULES:
        text = re.sub(pattern, repl, text)
    head, _, body = text.partition("#pragma once\n")
    includes = "".join(l + "\n" for l in body.splitlines() if l.startswith("#include"))
    rest = "\n".join(l for l in body.splitlines() if not l.startswith("#include"))
    return (
        f"// reG2's Source/{name}, as the library's (tools/copy_fixed.py): do not edit.\n#pragma once\n"
        f'#include "decomp.hpp"\n{includes}\nnamespace reg2client\n{{\n{rest}\n}} // namespace reg2client\n'
    )


def main() -> None:
    root, out = Path(sys.argv[1]), Path(sys.argv[2])
    for name in ("fix16.hpp", "ang16.hpp"):
        (out / name).write_text(convert((root / "Source" / name).read_text(), name))


if __name__ == "__main__":
    main()
