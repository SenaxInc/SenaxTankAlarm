#!/usr/bin/env python3
"""Copies named code out of a sketch, for a host suite that tests code that is in no header.

    lift_from_sketch.py <sketch .ino> <output file> [--define NAME]... [--variable NAME]...
                        [--function NAME]...

Writes one file that a test includes: the #defines, then the variables, then a declaration of each
function, then the functions, each kind in the order it was named. The test then builds the
sketch's own text, not a copy that someone has to keep in step.

  --define    a one-line "#define NAME value". Written inside #ifndef, as most are in the sketch.
  --variable  a one-line "static <type> NAME = value;" at the start of a line, with the value the
              sketch starts from.
  --function  "static ... NAME(...) {" at the start of a line, to the brace that closes it.

A name that is not found exactly once, as a definition, stops the script (and the build): it was
renamed, split or moved into a header, and the suite's list of names must follow it. So does a
function whose end cannot be told: the script reads comments and literals, not C++. A backslash at
the end of a line, with nothing after it on its line or only spaces, tabs, form feeds, vertical tabs
or NULs (GCC reads each as a line splice), carries a // comment or a literal on into the next line,
also where it is the second half of an escaped backslash pair (GCC joins the lines before it reads
escapes). The script joins no other lines: what a splice cuts in two (a comment's opener or closer,
a raw string's R and its quote) is not seen as one. It reads every branch of an #if: where a
branch's braces do not pair up within it, the function's end can be found in the wrong place or not
at all. A quote that opens no literal (a digit separator like 1'000, an apostrophe in an #error
line) is read as the start of one. The literal it opens ends at the next quote of the same kind on
its line, whatever that one is (another such quote, the quote of a real literal, an apostrophe in a
comment), and what stands between is skipped; where the line has none, the script stops with that
line. Where what is skipped holds a brace, the function's end is found in the wrong place or not at
all. That mostly ends in "no closing brace found" or in a compiler error on the lifted file, but it
can also lift more than the function and still build. Keep such quotes, splices and branches out of
a function that a suite lifts.
"""
import re
import sys

TOOL = "lift_from_sketch.py"


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


def lift_define(src, name):
    found = re.findall(r"^[ \t]*#[ \t]*define[ \t]+" + name + r"[ \t]+(\S[^\n]*)$", src, re.M)
    if len(found) != 1:
        fail("#define %s: found %d times, expected once" % (name, len(found)))
    if found[0].rstrip().endswith("\\"):
        fail("#define %s goes over more than one line" % name)
    return "#ifndef %s\n#define %s %s\n#endif\n" % (name, name, found[0].rstrip())


def lift_variable(src, name):
    found = re.findall(r"^static\b[^;{}()\n]*\b" + name + r"\b[^;{}()\n]*;", src, re.M)
    if len(found) != 1:
        fail("variable %s: found %d definitions, expected one" % (name, len(found)))
    return found[0] + "\n"


# What stands before the quote that opens a raw string literal: R, with or without an encoding
# prefix, and no part of a longer name (GCC's names may hold $ and letters that are not ASCII, as
# \w does). It touches the quote (\Z, not $, which also matches before a line's end: an R that ends
# a line is no prefix of a string on the next one).
RAW_STRING_PREFIX = re.compile(r"(?<![\w$])(?:u8|u|U|L)?R\Z")
# ... and what follows that quote: the delimiter, and the opening parenthesis.
RAW_STRING_OPENING = re.compile(r'"([^ ()\\\t\v\f\n]{0,16})\(')


def raw_string_end(src, quote):
    """The index after a raw string literal, R"delim(...)delim", whose opening quote is at
    `quote`; len(src) when it does not end; -1 when that quote opens an ordinary literal. In a
    raw string a backslash escapes nothing, and a quote or a brace is text."""
    if not RAW_STRING_PREFIX.search(src, max(0, quote - 4), quote):
        return -1
    opening = RAW_STRING_OPENING.match(src, quote)
    if not opening:
        return -1
    end = src.find(")" + opening.group(1) + '"', opening.end())
    return len(src) if end < 0 else end + len(opening.group(1)) + 2


# What may stand between a backslash and the end of its line for GCC to read the two as a line
# splice (libcpp's "is_nvspace"): the line then goes on in the next one.
SPLICE_SPACE = " \t\f\v\0"


def line_ends_in_splice(src, newline):
    """Whether the line that ends at `newline` ends in a line splice."""
    i = newline - 1
    while i >= 0 and src[i] in SPLICE_SPACE:
        i -= 1
    return i >= 0 and src[i] == "\\"


def splice_end(src, backslash):
    """The index after the line's end where the backslash at `backslash` starts a line splice;
    -1 where it does not."""
    i = backslash + 1
    while i < len(src) and src[i] in SPLICE_SPACE:
        i += 1
    return i + 1 if i < len(src) and src[i] == "\n" else -1


class LiteralDoesNotEnd(Exception):
    """A quote at index `at` opens a string or character literal that does not end on its line."""

    def __init__(self, at):
        Exception.__init__(self)
        self.at = at


def closing_brace(src, opening):
    """The index of the brace that closes the one at `opening`, or -1. Braces in comments, in
    string literals (raw ones too) and in character literals do not count. An ordinary literal
    ends on the line it begins on (a line splice at the line's end carries it over): one that
    does not is no literal, and what follows it cannot be told (LiteralDoesNotEnd)."""
    depth = 0
    i = opening
    while i < len(src):
        c = src[i]
        if src.startswith("//", i):
            i = src.find("\n", i)
            while i > 0 and line_ends_in_splice(src, i):  # the comment goes on in the next line
                i = src.find("\n", i + 1)
            if i < 0:
                break
            continue
        if src.startswith("/*", i):
            i = src.find("*/", i + 2)  # from after the opener: "/*/" ends no comment
            if i < 0:
                break
            i += 2
            continue
        if c == '"' or c == "'":
            raw_end = raw_string_end(src, i) if c == '"' else -1
            if raw_end >= 0:
                i = raw_end
                continue
            quote = i
            i += 1
            while i < len(src) and src[i] != c:
                if src[i] == "\n":
                    raise LiteralDoesNotEnd(quote)
                if src[i] == "\\":
                    after = splice_end(src, i)
                    if after < 0:
                        # An escape: the backslash and the character after it, which comes after
                        # any line splices that stand between the two (GCC joins lines first).
                        # Where the line ends there instead, the backslash escapes nothing: the
                        # literal does not end on its line.
                        after = i + 1
                        while src.startswith("\\", after) and splice_end(src, after) >= 0:
                            after = splice_end(src, after)
                        if after < len(src) and src[after] != "\n":
                            after += 1
                    i = after
                else:
                    i += 1
            i += 1
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def lift_function(src, name):
    """The function's declaration (what stands before its opening brace, with a semicolon) and
    its definition."""
    starts = list(re.finditer(r"^static\b[^;{}()]*\b" + name + r"\s*\([^;{}]*\)\s*\{", src, re.M))
    if len(starts) != 1:
        fail("function %s: found %d definitions, expected one" % (name, len(starts)))
    opening = starts[0].end() - 1
    try:
        end = closing_brace(src, opening)
    except LiteralDoesNotEnd as error:
        fail("function %s: line %d: a quote opens a literal that does not end on its line, so the "
             "function's end cannot be told" % (name, src.count("\n", 0, error.at) + 1))
    if end < 0:
        fail("function %s: no closing brace found" % name)
    head = src[starts[0].start():opening].rstrip()
    if "=" in head:
        fail("function %s: a default argument cannot be declared twice" % name)
    return head + ";\n", src[starts[0].start():end + 1] + "\n"


def main():
    args = sys.argv[1:]
    if len(args) < 2 or args[0].startswith("--") or args[1].startswith("--"):
        fail("usage: %s <sketch .ino> <output file> [--define NAME]... [--variable NAME]... "
             "[--function NAME]..." % TOOL)
    sketch, output = args[0], args[1]
    names = {"--define": [], "--variable": [], "--function": []}
    rest = args[2:]
    if len(rest) % 2 != 0:
        fail("an option without a name: " + rest[-1])
    for kind, name in zip(rest[0::2], rest[1::2]):
        if kind not in names:
            fail("unknown option: " + kind)
        if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", name):
            fail("not a name: " + name)
        if name in names[kind]:
            fail("named twice: %s %s" % (kind, name))
        names[kind].append(name)
    if not any(names.values()):
        fail("nothing to lift was named")

    try:
        with open(sketch, encoding="utf-8") as f:
            src = f.read()
    except (OSError, UnicodeDecodeError) as error:
        fail("cannot read %s: %s" % (sketch, error))
    parts = ["// Lifted from %s by %s. Not to be edited or kept.\n" % (sketch.replace("\\", "/").split("/")[-1], TOOL)]
    parts += [lift_define(src, name) for name in names["--define"]]
    parts += [lift_variable(src, name) for name in names["--variable"]]
    # Each function is declared first, as the sketch's are before its first function: they call
    # each other.
    lifted = [lift_function(src, name) for name in names["--function"]]
    parts += [declaration for declaration, _ in lifted]
    parts += [definition for _, definition in lifted]
    try:
        with open(output, "w", encoding="utf-8") as f:
            f.write("\n".join(parts))
    except OSError as error:
        fail("cannot write %s: %s" % (output, error))


main()
