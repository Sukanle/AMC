#!/usr/bin/env python3
"""Convert AMC's hand-rolled test programs to mtest cases.

The unit tests all share one shape:

    namespace { int failures = 0; void check(bool, const char *); }
    int main() { ... check(...) ... if (failures) { ... return 1; } return 0; }

mtest wants cases as objects and no `main`:

    import mcpplibs.mtest;
    void check(bool c, const char *m) { if (!c) mcpplibs::mtest::fail(m); }
    mcpplibs::mtest::UTest version_test{"version_test", [] { ... }};

Run from the repository root: python3 tools/convert_tests_to_mtest.py [files...]
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TESTS = ROOT / "packages" / "tests" / "tests"


def match_brace(text: str, start: int) -> int:
    """Index just past the `}` that closes the `{` at `start`.

    Skips comments, string and character literals: the test programs carry
    braces inside messages and paths.
    """
    depth = 0
    index = start
    while index < len(text):
        char = text[index]
        if char == "/" and text[index : index + 2] == "//":
            index = text.find("\n", index)
            if index < 0:
                break
            continue
        if char == "/" and text[index : index + 2] == "/*":
            index = text.find("*/", index + 2) + 2
            continue
        if char in ('"', "'"):
            quote = char
            index += 1
            while index < len(text):
                if text[index] == "\\":
                    index += 2
                    continue
                if text[index] == quote:
                    break
                index += 1
            index += 1
            continue
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return index + 1
        index += 1
    raise SystemExit("unbalanced braces")


def convert(path: pathlib.Path) -> None:
    text = path.read_text(encoding="utf-8")
    stem = path.stem
    if "mcpplibs::mtest" in text:
        return

    # 1. mtest import, right before the first include or the first declaration.
    anchor = re.search(r"^#include", text, re.MULTILINE)
    insert = "import mcpplibs.mtest;\n\nusing mcpplibs::mtest::fail;\n\n"
    if anchor:
        text = text[: anchor.start()] + insert + text[anchor.start() :]
    else:
        text = insert + text

    # 2. The check helper reports through mtest so a failure fails the case.
    helper = re.search(r"^void check\(bool condition, const char \*message\) \{", text, re.MULTILINE)
    if not helper:
        raise SystemExit(f"{path}: check() helper not found")
    end = match_brace(text, text.index("{", helper.start()))
    text = (
        text[: helper.start()]
        + "void check(bool condition, const char *message) {\n    if (!condition) fail(message);\n}"
        + text[end:]
    )

    # 3. No counter: mtest owns the verdict.
    text = re.sub(r"^[ \t]*int failures = 0;\n", "", text, flags=re.MULTILINE)

    # 4. main() becomes one case.
    main = re.search(r"^int main\(\) \{", text, re.MULTILINE)
    if not main:
        raise SystemExit(f"{path}: main() not found")
    body_start = main.end()
    body_end = match_brace(text, text.index("{", main.start()))
    body = text[body_start : body_end - 1]

    # Drop the exit-code tail: `if (failures != 0) { ... } return 0;`
    tail = re.search(r"\n[ \t]*if \(failures != 0\) \{", body)
    if tail:
        block_start = body.index("{", tail.start())
        block_end = match_brace(body, block_start)
        body = body[: tail.start()] + body[block_end:]
    body = re.sub(r"\n[ \t]*return 0;\s*$", "\n", body.rstrip())

    case = f'mcpplibs::mtest::UTest {stem}{{"{stem}", [] {{{body}}}}};'
    text = text[: main.start()] + case + text[body_end:]
    path.write_text(text, encoding="utf-8")
    print(f"converted {path.name}")


def main(argv: list[str]) -> int:
    files = [pathlib.Path(a) for a in argv] or sorted(TESTS.glob("*.cpp"))
    for path in files:
        convert(path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
