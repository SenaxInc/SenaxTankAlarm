#!/usr/bin/env python3
"""Copies named structs and tables out of the server sketch, for the ftp_transfer suite.

    lift_blocks.py <sketch .ino> <output file> [--struct NAME]... [--table NAME]...

../tools/lift_from_sketch.py takes functions, #defines and one-line variables. This takes what it
does not, so that the test builds the sketch's own text here too and no copy has to be kept in
step: a table of files that a copy would let fall behind without a word, and structs with code
of their own.

  --struct  "struct NAME {" or "struct NAME : <bases> {" to the brace that closes it, and its
            semicolon.
  --table   "static const <type> NAME[] = {" to the brace that closes it, and its semicolon.

Each starts a line. They are written in the order they were named, as they stand in the sketch,
comments included. A name is looked for in the sketch's code as lift_from_sketch.py reads it
(code_in_place(): not in a comment, a literal or an #if 0 branch), and so are the braces. A name
that is not found exactly once, or whose end is not found, stops the script (and the build): it
was renamed or moved, and the suite's list of names must follow it.
"""
import os
import re
import sys

# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
from lift_from_sketch import closing_brace, code_in_place  # noqa: E402

TOOL = "lift_blocks.py"
STARTS = {
    "--struct": r"^struct[ \t]+%s[ \t]*(?::[^{};()]*)?\{",
    "--table": r"^static[ \t]+const[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]+%s[ \t]*\[[ \t]*\][ \t]*=[ \t]*\{",
}
SEMICOLON = re.compile(r"[ \t]*;")


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


def lift_block(src, code, kind, name):
    """The block's text in the sketch, from the start of its first line to its semicolon."""
    starts = list(re.finditer(STARTS[kind] % name, code, re.M))
    if len(starts) != 1:
        fail("%s %s: found %d definitions, expected one" % (kind[2:], name, len(starts)))
    end = closing_brace(code, starts[0].end() - 1)
    if end < 0:
        fail("%s %s: no closing brace found" % (kind[2:], name))
    semicolon = SEMICOLON.match(code, end + 1)
    if not semicolon:
        fail("%s %s: no semicolon after its closing brace" % (kind[2:], name))
    return src[starts[0].start():semicolon.end()] + "\n"


def main():
    args = sys.argv[1:]
    if len(args) < 2 or args[0].startswith("--") or args[1].startswith("--"):
        fail("usage: %s <sketch .ino> <output file> [--struct NAME]... [--table NAME]..." % TOOL)
    sketch, output = args[0], args[1]
    rest = args[2:]
    if len(rest) % 2 != 0:
        fail("an option without a name: " + rest[-1])
    wanted = []
    for kind, name in zip(rest[0::2], rest[1::2]):
        if kind not in STARTS:
            fail("unknown option: " + kind)
        if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", name):
            fail("not a name: " + name)
        if (kind, name) in wanted:
            fail("named twice: %s %s" % (kind, name))
        wanted.append((kind, name))
    if not wanted:
        fail("nothing to lift was named")

    try:
        with open(sketch, encoding="utf-8") as f:
            src = f.read()
    except (OSError, UnicodeDecodeError) as error:
        fail("cannot read %s: %s" % (sketch, error))
    code = code_in_place(src)
    parts = ["// Lifted from %s by %s. Not to be edited or kept.\n" % (sketch.replace("\\", "/").split("/")[-1], TOOL)]
    parts += [lift_block(src, code, kind, name) for kind, name in wanted]
    try:
        with open(output, "w", encoding="utf-8") as f:
            f.write("\n".join(parts))
    except OSError as error:
        fail("cannot write %s: %s" % (output, error))


if __name__ == "__main__":
    main()
