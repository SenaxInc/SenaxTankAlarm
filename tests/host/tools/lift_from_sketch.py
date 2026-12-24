#!/usr/bin/env python3
"""Copies named code out of a sketch, for a host suite that tests code that is in no header.

    lift_from_sketch.py <sketch .ino> <output file> [--define NAME]... [--variable NAME]...
                        [--function NAME]...

Writes one file that a test includes: the #defines, then the variables, then a declaration of each
function, then the functions, each kind in the order it was named. The test then builds the
sketch's own text, not a copy that someone has to keep in step.

  --define    "#define NAME value" with the value on one line. Written inside #ifndef, as most are
              in the sketch, without a comment that follows the value.
  --variable  "static <type> NAME = value;" on one line, with the value the sketch starts from.
              NAME is a name the line declares (where it declares more than one, the whole line is
              lifted, and only once: in the place of the first of its names that is asked for):
              one that stands before a declarator's =, not in its value or in an array's size. The
              script does not tell a type from a variable, or a comma in a value (between a
              template's arguments) from one between declarators: a name in either place counts as
              declared.
  --function  "static ... NAME(...) {", to the brace that closes it.

Each starts a line. A name that is not found exactly once, as a definition, stops the script (and
the build): it was renamed, split or moved into a header, and the suite's list of names must follow
it. So does a function whose closing brace is not found.

The script reads a sketch as GCC reads one before it reads C++ (GNU C++14, as the Opta's build
is). It joins the lines that a line splice joins (a backslash at the end of a line, with nothing
after it on its line or only spaces, tabs, form feeds, vertical tabs or NULs), but in a raw string,
where GCC keeps them apart. It tells comments, literals and numbers apart: a quote in a number is a
digit separator (1'000), and a literal that does not end on its line (an apostrophe in a #warning
line) makes one piece of text of the rest of that line. A line end in a comment or a raw string
ends no directive. Definitions, and a function's end, are looked for outside comments and
literals, and outside the branches of an #if that GCC never reads (#if 0, and an #elif or #else
after #if 1 or #elif 1, with the #ifs inside them): a copy kept in one of those, such as an older
version in a comment, is not counted, so a definition that is gone from the code is not lifted
from there. Other conditions are not worked out: every branch of such an #if is read, and where
two branches define a name, it is found twice; where a branch's braces do not pair up within it,
a function's end can be found in the wrong place or not at all. What is lifted is copied as it
stands in the sketch, with its line splices and comments (but for a comment after a #define's
value, or before a function's opening brace in its declaration).

Another script may import it for that reading: code_in_place() gives the sketch's text as the
searches read it, each character where it stands (the panel suites' extractors find a function's
end by its braces in it).
"""
import bisect
import re
import sys

TOOL = "lift_from_sketch.py"


def fail(message):
    sys.stderr.write(TOOL + ": " + message + "\n")
    sys.exit(1)


# A line splice: a backslash at the end of a line, with nothing after it on its line or only what
# libcpp's "is_nvspace" takes for blanks. GCC takes each out, and so joins the two lines, before it
# reads anything else.
SPLICE = re.compile(r"\\[ \t\f\v\0]*\n")


def without_splices(src):
    """`src` with its line splices taken out (the text that the script reads), and for each of
    that text's characters the index in `src` that it comes from."""
    pieces = []
    where = []
    done = 0
    for splice in SPLICE.finditer(src):
        pieces.append(src[done:splice.start()])
        where.extend(range(done, splice.start()))
        done = splice.end()
    pieces.append(src[done:])
    where.extend(range(done, len(src)))
    return "".join(pieces), where


def in_sketch(src, where, start, end):
    """What stands in the sketch for text[start:end] (not empty): from its first character to its
    last, with the line splices between them."""
    return src[where[start]:where[end - 1] + 1]


# What stands before the quote that opens a raw string literal: R, with or without an encoding
# prefix, and no part of a longer name (GCC's names may hold $ and letters that are not ASCII, as
# \w does), of a number (0x'R) or of a literal's suffix ("a"R, 'a'R): it follows no quote. It
# touches the quote (\Z, not $, which also matches before a line's end: an R that ends a line is no
# prefix of a string on the next one).
RAW_STRING_PREFIX = re.compile(r"(?<![\w$'\"])(?:u8|u|U|L)?R\Z")
# ... and what follows that quote: the delimiter (up to 16 of the characters that GCC takes in one),
# which an opening parenthesis ends.
RAW_STRING_DELIMITER = re.compile(r'"([A-Za-z0-9_{}\[\]#<>%:;.?*+\-/^&|~!=,"\']{0,16})')


def raw_string_end(text, src, where, quote):
    """The index after a raw string literal, R"delim(...)delim", whose opening quote is at
    `quote`; len(text) when it does not end; -1 when that quote opens an ordinary literal. In a
    raw string a backslash escapes nothing, and a quote or a brace is text. GCC reads it from the
    sketch as it stands, with its line splices: so does the script. Where GCC refuses the
    delimiter, it reads on to the first quote after the character that it stops at."""
    if not RAW_STRING_PREFIX.search(text, max(0, quote - 3), quote):  # u8R is the longest
        return -1
    delimiter = RAW_STRING_DELIMITER.match(src, where[quote])
    if src.startswith("(", delimiter.end()):
        end = src.find(")" + delimiter.group(1) + '"', delimiter.end() + 1)
        end = end + len(delimiter.group(1)) + 1 if end >= 0 else -1
    else:
        end = src.find('"', delimiter.end() + 1)
    return len(text) if end < 0 else bisect.bisect_left(where, end) + 1  # after the closing quote


def literal_end(text, quote):
    """The index after the ordinary string or character literal whose opening quote is at
    `quote`, which ends on its line: a backslash escapes the character after it, but for a line
    end. -1 where it does not end there; len(text) where the text ends inside it."""
    c = text[quote]
    i = quote + 1
    while i < len(text) and text[i] != c:
        if text[i] == "\n":
            return -1
        i += 2 if text[i] == "\\" and not text.startswith("\n", i + 1) else 1
    return min(i + 1, len(text))


def line_end(text, i):
    """The index of the end of the line that `i` is in; len(text) where the text ends first."""
    end = text.find("\n", i)
    return len(text) if end < 0 else end


# Where a comment, a literal or a number begins. A number is read whole, as GCC reads one (a
# "pp-number": a digit that is no part of a name, and the letters, digits, _, $, dots and signs
# after an e or a p that follow it): a quote in it, or a run of them, that an ASCII letter, digit or
# _ follows is a digit separator, not a quote. (GCC ends a number before a quote that anything else
# follows, a $ too. A dot before the first digit changes nothing here.)
COMMENT_LITERAL_OR_NUMBER = re.compile(r"/[/*]|[\"']|(?<![\w$])\d(?:[eEpP][+-]|[\w$.]|'+(?=[0-9A-Za-z_]))*")
# What fills a literal in the text that is searched: none of the characters that the searches look
# for (a blank, ;, a comma, =, a brace, a parenthesis or a bracket), so a literal stays one piece
# of a value ("a;b" is no end of a variable's line).
LITERAL_FILL = "\x01"
# An #if, #ifdef, #ifndef, #elif, #else or #endif, and what follows it on its line.
CONDITIONAL = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b([^\n]*)$", re.M)


def blank_comments_and_literals(text, src, where):
    """`text` with each comment blanked and each literal filled with LITERAL_FILL (the same
    length). A line end in a comment or a raw string goes with it: GCC reads on over it, in a
    directive too. (A comment is a blank to GCC: a directive may start after one that began its
    line.)"""
    pieces = []
    done = 0  # text[:done] is in pieces
    i = 0
    while True:
        found = COMMENT_LITERAL_OR_NUMBER.search(text, i)
        if not found:
            break
        start = i = found.start()
        if text[i] not in "/\"'":  # a number: it stays as it is
            i = found.end()
            continue
        if text.startswith("//", i):
            fill, end = " ", line_end(text, i)
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)  # from after the opener: "/*/" ends no comment
            fill, end = " ", len(text) if end < 0 else end + 2
        else:
            end = raw_string_end(text, src, where, i) if text[i] == '"' else -1
            if end < 0:
                end = literal_end(text, i)
            if end < 0:
                # A literal that does not end on its line: GCC makes one piece of text of the
                # rest of the line, in which no comment or literal opens.
                end = line_end(text, i)
            fill = LITERAL_FILL
        pieces.append(text[done:start])
        pieces.append(fill * (end - start))
        done = i = end
    pieces.append(text[done:])
    return "".join(pieces)


NOT_A_LINE_END = re.compile(r"[^\n]")


def blank_dead_branches(code):
    """`code` with the lines of the #if branches that GCC never reads blanked: an #if 0 branch,
    and an #elif or #else branch after a branch whose condition is 1 (#if 1, #elif 1), with any
    #ifs inside them. The directive lines where a blanked stretch begins and ends stay. Every
    branch of an #if whose condition is not a bare 0 or 1 is read."""
    pieces = []
    done = 0
    open_ifs = []  # for each #if not yet ended: [its branch here is dead, a branch before is taken]
    dead_from = -1  # where the stretch of dead lines that is being read began
    for directive in CONDITIONAL.finditer(code):
        word, condition = directive.group(1), directive.group(2).strip()
        if word in ("if", "ifdef", "ifndef"):
            value = condition if word == "if" else None
            open_ifs.append([value == "0", value == "1"])
        elif not open_ifs:
            continue  # an #elif, #else or #endif of no #if: GCC stops at it, the script reads on
        elif word == "elif":
            open_ifs[-1] = [open_ifs[-1][1] or condition == "0", open_ifs[-1][1] or condition == "1"]
        elif word == "else":
            open_ifs[-1] = [open_ifs[-1][1], True]
        else:
            open_ifs.pop()
        dead = any(branch_dead for branch_dead, _ in open_ifs)
        if dead and dead_from < 0:
            dead_from = directive.end()
        elif not dead and dead_from >= 0:
            pieces.append(code[done:dead_from])
            pieces.append(NOT_A_LINE_END.sub(" ", code[dead_from:directive.start()]))
            done, dead_from = directive.start(), -1
    if dead_from >= 0:
        pieces.append(code[done:dead_from])
        pieces.append(NOT_A_LINE_END.sub(" ", code[dead_from:]))
        done = len(code)
    pieces.append(code[done:])
    return "".join(pieces)


def code_of(text, src, where):
    """The text that the searches read: `text` with its comments, literals and dead branches
    blanked (the same length; its line ends where they are, but for those in a comment or a raw
    string)."""
    return blank_dead_branches(blank_comments_and_literals(text, src, where))


def code_in_place(src):
    """`src` as the searches read it (code_of()), each character where it stands in `src`: the
    same length, with the characters of its line splices as they are. A brace or a name in a
    comment, a literal or a dead branch is blanked there."""
    text, where = without_splices(src)
    code = code_of(text, src, where)
    if len(text) == len(src):
        return code
    out = list(src)
    for i, c in enumerate(code):
        out[where[i]] = c
    return "".join(out)


def lift_define(src, where, code, name):
    found = list(re.finditer(r"^[ \t]*#[ \t]*define[ \t]+" + name + r"[ \t]+(\S[^\n]*)$", code, re.M))
    if len(found) != 1:
        fail("#define %s: found %d times, expected once" % (name, len(found)))
    start = found[0].start(1)
    value = in_sketch(src, where, start, start + len(found[0].group(1).rstrip()))  # without a comment after it
    if "\n" in value:
        fail("#define %s goes over more than one line" % name)
    return "#ifndef %s\n#define %s %s\n#endif\n" % (name, name, value)


def lift_variable(src, where, code, name):
    """Where the line that declares NAME starts in `code`, and the line."""
    # NAME stands in a declarator of the line (the first, or one after a comma), before its = and
    # outside the brackets of an array's size: no =, [ or ] stands between it and "static" or the
    # last comma before it. Anything may follow it on the line (an array's size, an attribute such
    # as PROGMEM, a value, more declarators).
    found = list(re.finditer(r"^static\b(?:[^;{}()\n]*,)?[^;{}()=,\[\]\n]*\b" + name + r"\b[^;{}()\n]*;",
                             code, re.M))
    if len(found) != 1:
        fail("variable %s: found %d definitions, expected one" % (name, len(found)))
    return found[0].start(), in_sketch(src, where, found[0].start(), found[0].end()) + "\n"


BRACE = re.compile(r"[{}]")


def closing_brace(code, opening):
    """The index of the brace that closes the one at `opening`, or -1. `code` has the sketch's
    comments, literals and dead branches blanked: the braces in them do not count."""
    depth = 0
    for brace in BRACE.finditer(code, opening):
        depth += 1 if brace.group() == "{" else -1
        if depth == 0:
            return brace.start()
    return -1


def lift_function(src, where, code, name):
    """The function's declaration (what stands before its opening brace, with a semicolon) and
    its definition."""
    starts = list(re.finditer(r"^static\b[^;{}()]*\b" + name + r"\s*\([^;{}]*\)\s*\{", code, re.M))
    if len(starts) != 1:
        fail("function %s: found %d definitions, expected one" % (name, len(starts)))
    start = starts[0].start()
    opening = starts[0].end() - 1
    end = closing_brace(code, opening)
    if end < 0:
        fail("function %s: no closing brace found" % name)
    head = code[start:opening].rstrip()  # without a comment before the brace
    if "=" in head:
        fail("function %s: a default argument cannot be declared twice" % name)
    return in_sketch(src, where, start, start + len(head)) + ";\n", in_sketch(src, where, start, end + 1) + "\n"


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
    text, where = without_splices(src)
    code = code_of(text, src, where)
    parts = ["// Lifted from %s by %s. Not to be edited or kept.\n" % (sketch.replace("\\", "/").split("/")[-1], TOOL)]
    parts += [lift_define(src, where, code, name) for name in names["--define"]]
    # A line that declares more than one of the variables named is written once, where the first of
    # them was named: twice, it would define each of its variables twice.
    lines = {}
    for name in names["--variable"]:
        start, line = lift_variable(src, where, code, name)
        lines.setdefault(start, line)
    parts += list(lines.values())
    # Each function is declared first, as the sketch's are before its first function: they call
    # each other.
    lifted = [lift_function(src, where, code, name) for name in names["--function"]]
    parts += [declaration for declaration, _ in lifted]
    parts += [definition for _, definition in lifted]
    try:
        with open(output, "w", encoding="utf-8") as f:
            f.write("\n".join(parts))
    except OSError as error:
        fail("cannot write %s: %s" % (output, error))


if __name__ == "__main__":
    main()
