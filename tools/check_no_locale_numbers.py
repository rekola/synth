#!/usr/bin/env python3
"""CI/CTest guard: fails if code converts text to a floating-point number with
a function that consults the C locale.

A program's window toolkit sets the locale, and in one with a decimal comma
strtod reads "0.7" as 0 and stops at the point. Use std::from_chars, which
never looks at the locale. Banned: strtod, strtof, strtold, atof, stod, stof,
stold, and scanf- and printf-family calls with a floating-point conversion
(printf writes "0,5" in such a locale: use std::format, which never consults it).

A line that really needs one carries `// locale-ok: <why>`. Only the part of a
line before `//` is checked, so comments may name these functions. The scan
reads .cpp, .h, .hpp, .mm and .cc under the repository, outside build and
third_party directories; stream extraction (`>>` into a double) is not found
by a text scan and is left to review.
"""

import re
import subprocess
import sys
from pathlib import Path

PARSERS = re.compile(r"\b(?:std::)?(?:strtod|strtof|strtold|atof|stod|stof|stold|_strtod_l|wcstod)\s*\(")
SCANF = re.compile(r"\b(?:std::)?(?:sscanf|fscanf|scanf|vsscanf)\s*\(")
SCANF_FLOAT = re.compile(r"%[*0-9]*(?:l|L)?[aAeEfFgG]")
PRINTF = re.compile(r"\b(?:std::)?(?:printf|fprintf|sprintf|snprintf|vprintf|vfprintf|vsnprintf|vsprintf|dprintf)\s*\(")
PRINTF_FLOAT = re.compile(r"(?<!%)%[-+ #0-9.*]*(?:l|L)?[aAeEfFgG]")
EXCLUDED = {"build", "third_party", "_deps", ".git"}
EXTENSIONS = {".cpp", ".h", ".hpp", ".cc", ".mm"}


def code_part(line: str) -> str:
    # The text before a // comment; a // inside a string literal is rare enough here.
    at = line.find("//")
    return line if at < 0 else line[:at]


def check(root: Path) -> list[str]:
    problems = []
    for path in sorted(root.rglob("*")):
        if path.suffix not in EXTENSIONS or EXCLUDED & set(path.relative_to(root).parts):
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            if "locale-ok:" in line:
                continue
            code = code_part(line)
            if (PARSERS.search(code) or (SCANF.search(code) and SCANF_FLOAT.search(code))
                    or (PRINTF.search(code) and PRINTF_FLOAT.search(code))):
                problems.append(f"{path.relative_to(root)}:{number}: {line.strip()}")
    return problems


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    problems = check(root)
    if problems:
        print("Locale-dependent number conversion (use std::from_chars to read, std::format to write):")
        print("\n".join(problems))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
