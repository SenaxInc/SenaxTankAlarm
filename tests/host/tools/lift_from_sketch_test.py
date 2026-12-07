#!/usr/bin/env python3
"""Checks of lift_from_sketch.py: the script is run on small sketches written for each case, and
what it writes, or how it stops, is compared with what it should.

    python3 lift_from_sketch_test.py        (or: make -C tests/host/tools test)

Where a case lifts a function, the function is made so that a brace read wrongly (one in a comment
or a literal taken for code, or one in code taken for part of a comment or a literal) cuts it short
or runs it on into the function after it; each case names what it holds. Ends with
"lift_from_sketch: all N checks passed", or with the checks that failed and a status of 1.
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
LIFT = os.path.join(HERE, "lift_from_sketch.py")
HEADER = "// Lifted from sketch.ino by lift_from_sketch.py. Not to be edited or kept.\n"
# A run of the script that takes longer than this is stopped, and so are the checks: a script that
# reads a sketch wrongly can loop for ever.
TIME_LIMIT_S = 20
USAGE = ("usage: lift_from_sketch.py <sketch .ino> <output file> [--define NAME]... "
         "[--variable NAME]... [--function NAME]...")
DOES_NOT_END = ("a quote opens a literal that does not end on its line, so the function's end "
                "cannot be told")

checks = 0
failed = 0


def check(ok, what):
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
        print("FAILED: " + what)


def run(work, sketch, args):
    """Runs the script on a sketch with the text `sketch` (none where it is None). In `args`,
    @SKETCH and @OUT stand for the sketch's path and the output's. Returns the script's exit
    status, what it wrote (None where it wrote no file) and what it said on stderr. Where the
    script does not end in time, the checks stop there with a status of 1."""
    path = os.path.join(work, "sketch.ino")
    out = os.path.join(work, "lifted.inc")
    if sketch is not None:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(sketch)
    elif os.path.exists(path):
        os.remove(path)
    if os.path.exists(out):
        os.remove(out)
    try:
        done = subprocess.run([sys.executable, LIFT] + [a.replace("@SKETCH", path).replace("@OUT", out)
                                                        for a in args],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              universal_newlines=True, timeout=TIME_LIMIT_S)
    except subprocess.TimeoutExpired:
        print("FAILED: the script did not end within %d s, with %r on the sketch %r"
              % (TIME_LIMIT_S, args, sketch))
        print("lift_from_sketch: stopped there, after %d checks (%d failed)" % (checks, failed))
        sys.exit(1)
    written = None
    if os.path.exists(out):
        with open(out, encoding="utf-8", newline="") as f:
            written = f.read()
    return done.returncode, written, done.stderr


# A function to lift stands between these two, so that a function's end found too soon or too
# late shows: the one after it has braces of its own.
BEFORE = "#define FOOR\nstatic int before = 0;\n\n"
AFTER = "\nstatic int after(int x) {\n  if (x) {\n    return 1;\n  }\n  return 0;\n}\n"
LIFT_F = ["@SKETCH", "@OUT", "--function", "f"]


def lifts_whole(work, what, function):
    """`function` ("static int f(...) {...}") is lifted whole, and nothing after it."""
    rc, written, err = run(work, BEFORE + function + AFTER, LIFT_F)
    head = function[:function.index("{")].rstrip()
    want = HEADER + "\n" + head + ";\n" + "\n" + function + "\n"
    check(rc == 0 and written == want,
          "%s: lifted %r (status %d, %s)" % (what, written, rc, err.strip()))


def stops(work, what, sketch, args, message):
    """The script stops with status 1, says `message` (after its name) and writes nothing."""
    rc, written, err = run(work, sketch, args)
    check(rc == 1 and written is None and err == "lift_from_sketch.py: " + message + "\n",
          "%s: status %d, wrote %r, said %r" % (what, rc, written, err))


def writes(work, what, sketch, args, lifted):
    """The script ends with status 0, says nothing and writes the header and then `lifted`."""
    rc, written, err = run(work, sketch, args)
    check(rc == 0 and written == HEADER + lifted and err == "",
          "%s: status %d, wrote %r, said %r" % (what, rc, written, err))


def check_comments(work):
    lifts_whole(work, "a // comment that holds a closing brace",
                "static int f(int x) {\n  // }\n  return x;\n}")
    lifts_whole(work, "a // comment that holds an opening brace",
                "static int f(int x) {\n  // {\n  return x;\n}")
    lifts_whole(work, "a /* */ comment that holds a brace",
                "static int f(int x) {\n  /* } */\n  return x;\n}")
    # "/*/" opens a comment and ends none: the comment ends at the "*/" after it.
    lifts_whole(work, "a comment that starts /*/",
                "static int f(int x) {\n  /*/ } */\n  return x;\n}")
    lifts_whole(work, "a comment that starts /*/ and holds an opening brace",
                "static int f(int x) {\n  /*/ { */\n  return x;\n}")
    # "/**/" is a whole comment: its "*/" is the one that ends it, not a later one.
    lifts_whole(work, "an empty comment /**/",
                "static int f(int x) {\n  if (x) { /**/ }\n  /* } */\n  return x;\n}")
    lifts_whole(work, "a comment that ends with **/",
                "static int f(int x) {\n  if (x) { /* a **/ }\n  /* } */\n  return x;\n}")
    # The reading goes on after the whole "*/": a comment right after one, or a division.
    lifts_whole(work, "a comment right after one, and a brace in the second",
                "static int f(int x) {\n  /*x*//*}*/\n  return x;\n}")
    lifts_whole(work, "a comment right after one, and a brace after the two",
                "static int f(int x) {\n  if (x) { /*x*//*y*/ }\n  return x;\n}")
    lifts_whole(work, "a comment just before a division",
                "static int f(int x) {\n  if (x) { return x /* half *// 2; }\n  return 0;\n}")
    lifts_whole(work, "a comment just before a closing brace",
                "static int f(int x) {\n  if (x) { /* none */}\n  return x;\n}")
    lifts_whole(work, "a division, and a brace after it on its line",
                "static int f(int x) {\n  if (x) { return x / 2; }\n  return 0;\n}")
    lifts_whole(work, "comments that hold quotes",
                "static int f(int x) {\n  // don't {\n  /* it's \" } */\n  return x;\n}")
    # A comment's opener in a string opens no comment: the brace after the string counts.
    lifts_whole(work, "a comment opener in a string",
                "static int f(int x) {\n  const char *s = \"/*\"; if (x) {\n    return s[0];\n"
                "  }\n  return 0;\n}")
    lifts_whole(work, "a // in a string",
                "static int f(int x) {\n  const char *s = \"//\"; if (x) {\n    return s[0];\n"
                "  }\n  return 0;\n}")
    # A backslash at a line's end carries a // comment on into the next line, with spaces, tabs,
    # form feeds, vertical tabs or NULs after it on its line too (GCC reads each as a line splice).
    lifts_whole(work, "a // comment carried on by a backslash",
                "static int f(int x) {\n  // one \\\n  } still the comment\n  return x;\n}")
    for blank, name in ((" ", "a space"), ("\t", "a tab"), (" \t ", "spaces and a tab"),
                        ("\f", "a form feed"), ("\v", "a vertical tab"), ("\0", "a NUL")):
        lifts_whole(work, "a // comment carried on by a backslash and %s" % name,
                    "static int f(int x) {\n  // one \\" + blank + "\n  } still the comment\n"
                    "  return x;\n}")
    lifts_whole(work, "a // comment carried on over two lines",
                "static int f(int x) {\n  // one \\\n  two \\ \n  } three\n  return x;\n}")
    lifts_whole(work, "a // comment carried on into an empty line",
                "static int f(int x) {\n  if (x) {\n    // a \\\n\n  }\n  return x;\n}")
    # A backslash with something other than white space after it on its line carries nothing on.
    lifts_whole(work, "a // comment with a backslash inside its line",
                "static int f(int x) {\n  if (x) {\n    // a \\ b\n  }\n  return x;\n}")
    lifts_whole(work, "a // comment that ends in a backslash and then text",
                "static int f(int x) {\n  if (x) {\n    // a \\ b \\x\n  }\n  return x;\n}")
    # Lines that end in CR LF are read as lines that end in LF (and written so).
    function = "static int f(int x) {\n  // one \\\n  } still the comment\n  return x;\n}"
    writes(work, "a sketch whose lines end in CR LF",
           (BEFORE + function + AFTER).replace("\n", "\r\n"), LIFT_F,
           "\nstatic int f(int x);\n\n" + function + "\n")
    # A comment that runs to the sketch's end: the function's end is not found.
    stops(work, "a function that ends in a // comment",
          "static int f(int x) {\n  return x;\n  // }", LIFT_F, "function f: no closing brace found")
    stops(work, "a function that ends in a // comment that ends in a quote",
          "static int f(int x) {\n  return x;\n  // returns 'x'", LIFT_F,
          "function f: no closing brace found")
    stops(work, "a function that ends in a comment that does not close",
          "static int f(int x) {\n  return x;\n  /* }", LIFT_F, "function f: no closing brace found")
    stops(work, "a function that ends in a comment that does not close and ends in a quote",
          "static int f(int x) {\n  return x;\n  /* returns 'x'", LIFT_F,
          "function f: no closing brace found")
    stops(work, "a function that ends in /*/",
          "static int f(int x) {\n  return x;\n  /*/ }", LIFT_F, "function f: no closing brace found")


def check_literals(work):
    lifts_whole(work, "a string that holds a brace",
                "static int f(int x) {\n  const char *s = \"}\";\n  return s[x];\n}")
    lifts_whole(work, "an apostrophe in a string",
                "static int f(int x) {\n  const char *s = \"it's }\";\n  return s[x];\n}")
    lifts_whole(work, "a character literal that is a brace",
                "static int f(int x) {\n  return x == '}';\n}")
    lifts_whole(work, "a character literal just before a closing brace",
                "static int f(int x) {\n  const char t[] = {'a', 'b'};\n  return t[x];\n}")
    lifts_whole(work, "an escaped quote in a string",
                "static int f(int x) {\n  const char *s = \"\\\"}\";\n  return s[x];\n}")
    lifts_whole(work, "an escaped quote in a character literal",
                "static int f(int x) {\n  if (x == '\\'') {\n    return 1;\n  }\n  return x;\n}")
    lifts_whole(work, "an escaped backslash at a string's end",
                "static int f(int x) {\n  const char *s = \"\\\\\";\n  if (x) {\n    return s[0];\n"
                "  }\n  return '}';\n}")
    # A backslash at a line's end, with spaces, tabs, form feeds, vertical tabs or NULs after it or
    # none, carries a literal on into the next line.
    for blank, name in (("", ""), (" ", " and a space"), ("\t", " and a tab"), ("\f", " and a form feed"),
                        ("\v", " and a vertical tab"), ("\0", " and a NUL")):
        lifts_whole(work, "a string carried on into the next line by a backslash" + name,
                    "static int f(int x) {\n  const char *s = \"a\\" + blank + "\n} b\";\n"
                    "  return s[x];\n}")
    # GCC joins the lines before it reads escapes: the backslash that ends the first line starts
    # a line splice, although it is the second half of an escaped backslash pair ("a\\", then a
    # line that starts n}";). The escape is then "\n", and the brace is in the string.
    lifts_whole(work, "an escaped backslash pair whose second half ends its line",
                "static int f(int x) {\n  const char *s = \"a\\\\\nn}\";\n  return s[x];\n}")
    lifts_whole(work, "an escape whose character comes two line splices after its backslash",
                "static int f(int x) {\n  const char *s = \"a\\\\\n\\\nn}\";\n  return s[x];\n}")
    # ... but where the line after those splices is empty, the escape's backslash comes right
    # before a line's end and escapes nothing: the string does not end on its line.
    stops(work, "an escape whose line splices lead to an empty line",
          "static int f(int x) {\n  const char *s = \"a\\\\\n\n}\";\n  return s[x];\n}\n", LIFT_F,
          "function f: line 2: " + DOES_NOT_END)
    stops(work, "a string carried on by a backslash that does not end on the next line",
          "static int f(int x) {\n  const char *s = \"a\\\nb;\n  return s[x];\n}\n", LIFT_F,
          "function f: line 2: " + DOES_NOT_END)
    # An escape that is not a backslash at a line's end carries nothing on: "\n" and then the
    # line's end leave the string open.
    stops(work, "a string whose line ends in an escape",
          "static int f(int x) {\n  const char *s = \"a\\n\n}\";\n  return s[x];\n}\n", LIFT_F,
          "function f: line 2: " + DOES_NOT_END)
    stops(work, "a string that does not end on its line",
          "static int f(int x) {\n  const char *s = \"a\\ b\n\";\n  return s[x];\n}", LIFT_F,
          "function f: line 2: " + DOES_NOT_END)
    stops(work, "a function that ends in a backslash in a literal",
          "static int f(int x) {\n  return '\\", LIFT_F, "function f: no closing brace found")
    lifts_whole(work, "a raw string that holds a brace",
                "static int f(int x) {\n  const char *s = R\"(})\";\n  return s[x];\n}")
    lifts_whole(work, "a raw string with a delimiter, a quote and a parenthesis",
                "static int f(int x) {\n  const char *s = R\"x()\" })x\";\n  return s[x];\n}")
    lifts_whole(work, "a raw string with a delimiter of 16 characters",
                "static int f(int x) {\n  const char *s = R\"0123456789abcdef(\" })0123456789abcdef\";\n"
                "  return s[x];\n}")
    lifts_whole(work, "an empty raw string",
                "static int f(int x) {\n  const char *s = R\"()\";\n  if (x) {\n    return s[0];\n"
                "  }\n  return 0;\n}")
    lifts_whole(work, "a raw string that holds a closing parenthesis",
                "static int f(int x) {\n  const char *s = R\"(f(x) })\";\n  return s[x];\n}")
    lifts_whole(work, "a raw string just before a closing brace",
                "static int f(int x) {\n  const char *t[] = {R\"(a)\"};\n  return t[0][x];\n}")
    lifts_whole(work, "a raw string that ends in a backslash",
                "static int f(int x) {\n  const char *s = R\"(\\)\";\n  if (x) {\n"
                "    return s[0];\n  }\n  return 0;\n}")
    for prefix in ("u8R", "uR", "UR", "LR"):
        lifts_whole(work, "a raw string with the prefix " + prefix,
                    "static int f(int x) {\n  auto s = " + prefix + "\"(\"})\";\n"
                    "  return (int)s[x];\n}")
    # R at the end of a longer name opens no raw string: FOOR"(\")}" is FOOR and "(\")}".
    lifts_whole(work, "a string after a name that ends in R",
                "static int f(int x) {\n  const char *s = FOOR\"(\\\")}\";\n  return s[x];\n}")
    lifts_whole(work, "a string after a name that ends in a digit and R",
                "static int f(int x) {\n  const char *s = X2R\"(\\\")}\";\n  return s[x];\n}")
    # ... and so do FOO_R, $R and an R after a letter that is not ASCII: GCC's names may hold $ and
    # such letters.
    for name in ("FOO_R", "$R", "\u00e9R"):
        lifts_whole(work, "a string after the name " + name,
                    "static int f(int x) {\n  const char *s = " + name + "\"(\\\")}\";\n  return s[x];\n}")
    # Nor does an R that ends its line, before a string at the start of the next one (R here is
    # a name, such as a macro's: a raw string's R touches its quote).
    lifts_whole(work, "an R at a line's end, before a string on the next line",
                "static int f(int x) {\n  const char *s = R\n\"(\\\")}\";\n  return s[x];\n}")
    # A delimiter of more than 16 characters opens no raw string: the quote opens an ordinary
    # literal.
    stops(work, "a raw string with a delimiter of 17 characters",
          "static int f(int x) {\n  const char *s = R\"0123456789abcdefg(\")0123456789abcdefg\";\n"
          "  return s[x];\n}\n", LIFT_F, "function f: line 2: " + DOES_NOT_END)
    stops(work, "a raw string that does not end",
          "static int f(int x) {\n  const char *s = R\"(};\n  return s[x];\n}\n", LIFT_F,
          "function f: no closing brace found")
    # A quote that opens no literal: what follows on its line is skipped, and where the line has
    # no quote of the same kind, the script stops with that line.
    stops(work, "a digit separator", BEFORE + "static int f(int x) {\n  return x + 1'000;\n}" + AFTER,
          LIFT_F, "function f: line 5: " + DOES_NOT_END)
    stops(work, "a quote at the start of a line that opens a literal that does not end",
          "static int f(int x) {\n  return x +\n'a;\n}\n", LIFT_F, "function f: line 3: " + DOES_NOT_END)


def check_names(work):
    sketch = ("#define ONE 1\n#  define TWO (ONE + 1)  // two\n#define LONG 1 + \\\n  2\n"
              "static int gA = 3;\nstatic const char *gB = \"b\";\n"
              "static int b(int x) {\n  return x + gA;\n}\n"
              "static int a(int x) {\n  return b(x) + TWO;\n}\n")
    writes(work, "defines, variables, declarations and functions, each in the order named", sketch,
           ["@SKETCH", "@OUT", "--function", "b", "--define", "TWO", "--variable", "gB",
            "--function", "a", "--define", "ONE", "--variable", "gA"],
           "\n#ifndef TWO\n#define TWO (ONE + 1)  // two\n#endif\n"
           "\n#ifndef ONE\n#define ONE 1\n#endif\n"
           "\nstatic const char *gB = \"b\";\n\nstatic int gA = 3;\n"
           "\nstatic int b(int x);\n\nstatic int a(int x);\n"
           "\nstatic int b(int x) {\n  return x + gA;\n}\n"
           "\nstatic int a(int x) {\n  return b(x) + TWO;\n}\n")
    pin = "\n#ifndef PIN\n#define PIN 4\n#endif\n"
    lift_pin = ["@SKETCH", "@OUT", "--define", "PIN"]
    writes(work, "an indented #define", "#ifndef PIN\n  #define PIN 4\n#endif\n", lift_pin, pin)
    writes(work, "a #define with tabs", "#define\tPIN\t4\n", lift_pin, pin)
    writes(work, "a #define with its value aligned", "#define PIN   4\n", lift_pin, pin)
    writes(work, "a #define with blanks after its value", "#define PIN 4  \n", lift_pin, pin)
    writes(work, "a #define whose name starts another's", "#define PIN 4\n#define PIN_B 5\n",
           lift_pin, pin)
    stops(work, "a #define that is not there", sketch, ["@SKETCH", "@OUT", "--define", "THREE"],
          "#define THREE: found 0 times, expected once")
    stops(work, "a #define with no value and a blank after its name", "#define FLAG \n",
          ["@SKETCH", "@OUT", "--define", "FLAG"], "#define FLAG: found 0 times, expected once")
    stops(work, "a #define made twice", sketch + "#define ONE 2\n",
          ["@SKETCH", "@OUT", "--define", "ONE"], "#define ONE: found 2 times, expected once")
    stops(work, "a #define over two lines", sketch, ["@SKETCH", "@OUT", "--define", "LONG"],
          "#define LONG goes over more than one line")
    stops(work, "a #define over two lines, with a blank after the backslash",
          "#define LONG 1 + \\ \n  2\n", ["@SKETCH", "@OUT", "--define", "LONG"],
          "#define LONG goes over more than one line")

    writes(work, "a variable's old definition on a // line", "// static int gA = 2;\nstatic int gA = 3;\n",
           ["@SKETCH", "@OUT", "--variable", "gA"], "\nstatic int gA = 3;\n")
    writes(work, "a variable named after a cast in another's value",
           "static const int kMax = 10;\nstatic float gScale = (float)kMax;\n",
           ["@SKETCH", "@OUT", "--variable", "kMax"], "\nstatic const int kMax = 10;\n")
    writes(work, "variables whose names hold the name",
           "static int total = 0;\nstatic int subtotal = 1;\nstatic int totalMax = 9;\n",
           ["@SKETCH", "@OUT", "--variable", "total"], "\nstatic int total = 0;\n")
    stops(work, "a variable that is not there", sketch, ["@SKETCH", "@OUT", "--variable", "gC"],
          "variable gC: found 0 definitions, expected one")
    stops(work, "a variable defined twice", sketch + "static int gA = 4;\n",
          ["@SKETCH", "@OUT", "--variable", "gA"], "variable gA: found 2 definitions, expected one")
    stops(work, "a variable defined over two lines", "static unsigned long\ngLast = 0;\n",
          ["@SKETCH", "@OUT", "--variable", "gLast"],
          "variable gLast: found 0 definitions, expected one")
    stops(work, "a function's declaration named as a variable", "static int level(int x);\n",
          ["@SKETCH", "@OUT", "--variable", "level"],
          "variable level: found 0 definitions, expected one")

    lifts_whole(work, "a blank between the name and its parameters",
                "static int f (int x) {\n  return x;\n}")
    lifts_whole(work, "the opening brace on a line of its own", "static int f(int x)\n{\n  return x;\n}")
    lifts_whole(work, "no blank before the opening brace", "static int f(int x){\n  return x;\n}")
    lifts_whole(work, "a parameter that is a pointer to a function",
                "static int f(int (*g)(int)) {\n  return g(1);\n}")
    lifts_whole(work, "the return type on a line of its own", "static int\nf(int x) {\n  return x;\n}")
    lifts_whole(work, "a function with characters that are not ASCII",
                "static int f(int x) {\n  // 20 " + chr(0xb0) + "C, 5 " + chr(0xb5) + "s\n"
                "  return x;\n}")
    function = "static int _led2(int x) {\n  return x;\n}"
    writes(work, "a name that starts with _ and holds a digit", function + "\n",
           ["@SKETCH", "@OUT", "--function", "_led2"],
           "\nstatic int _led2(int x);\n\n" + function + "\n")
    function = "static int f(int x) {\n  return x;\n}"
    writes(work, "a definition on a // line is not counted", "// " + function + "\n" + function + "\n",
           LIFT_F, "\nstatic int f(int x);\n\n" + function + "\n")
    lifted = ["@SKETCH", "@OUT", "--function"]
    stops(work, "a function that is not there", sketch, lifted + ["c"],
          "function c: found 0 definitions, expected one")
    stops(work, "a function defined twice", sketch + "static int a(void) {\n  return 0;\n}\n",
          lifted + ["a"], "function a: found 2 definitions, expected one")
    stops(work, "a function whose name ends another's", "static int xa(int x) {\n  return x;\n}\n",
          lifted + ["a"], "function a: found 0 definitions, expected one")
    stops(work, "a function with an attribute before its name",
          "static __attribute__((noinline)) int f(int x) {\n  return x;\n}\n", LIFT_F,
          "function f: found 0 definitions, expected one")
    stops(work, "a function with a default argument", "static int f(int x = 0) {\n  return x;\n}\n",
          LIFT_F, "function f: a default argument cannot be declared twice")
    stops(work, "a default argument with no blanks", "static int f(int x=0) {\n  return x;\n}\n",
          LIFT_F, "function f: a default argument cannot be declared twice")
    stops(work, "a function with no end", "static int f(int x) {\n  if (x) {\n    return x;\n  }\n",
          LIFT_F, "function f: no closing brace found")


def check_arguments(work):
    sketch = "static int f(int x) {\n  return x;\n}\n"
    function = "static int f(int x) {\n  return x;\n}"
    stops(work, "no arguments", sketch, [], USAGE)
    stops(work, "only a sketch", sketch, ["@SKETCH"], USAGE)
    stops(work, "an option in the place of the sketch", sketch, ["--function", "f"], USAGE)
    stops(work, "an option in the place of the output file", sketch, ["@SKETCH", "--function", "f"],
          USAGE)
    stops(work, "nothing named", sketch, ["@SKETCH", "@OUT"], "nothing to lift was named")
    stops(work, "an option without a name", sketch, ["@SKETCH", "@OUT", "--function"],
          "an option without a name: --function")
    stops(work, "an option without a name after an unknown option", sketch,
          ["@SKETCH", "@OUT", "--func", "f", "--define"], "an option without a name: --define")
    stops(work, "an unknown option", sketch, ["@SKETCH", "@OUT", "--func", "f"],
          "unknown option: --func")
    stops(work, "an unknown option with a name that is no name", sketch,
          ["@SKETCH", "@OUT", "--func", "f()"], "unknown option: --func")
    stops(work, "a name that is no name", sketch, ["@SKETCH", "@OUT", "--function", "f()"],
          "not a name: f()")
    stops(work, "a name that starts with a digit", sketch, ["@SKETCH", "@OUT", "--function", "2f"],
          "not a name: 2f")
    stops(work, "a name given twice", sketch,
          ["@SKETCH", "@OUT", "--function", "f", "--function", "f"], "named twice: --function f")

    rc, written, err = run(work, None, LIFT_F)
    check(rc == 1 and written is None and err.startswith(
              "lift_from_sketch.py: cannot read " + os.path.join(work, "sketch.ino") + ": "),
          "a sketch that is not there: status %d, said %r" % (rc, err))
    path = os.path.join(work, "latin1.ino")
    with open(path, "wb") as f:
        f.write(b"static int f(int x) {\n  return x;  // 20 \xb0C\n}\n")
    rc, written, err = run(work, None, [path, "@OUT", "--function", "f"])
    check(rc == 1 and written is None
          and err.startswith("lift_from_sketch.py: cannot read " + path + ": "),
          "a sketch that is not UTF-8: status %d, said %r" % (rc, err))
    # The header names the sketch without its folders, also where they are written with
    # backslashes. (Where a backslash is a folder's separator, this case is the one above.)
    if os.sep == "/":
        path = os.path.join(work, "dir\\sketch.ino")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(function + "\n")
        rc, written, err = run(work, None, [path, "@OUT", "--function", "f"])
        check(rc == 0 and written == HEADER + "\nstatic int f(int x);\n\n" + function + "\n",
              "a sketch named with a backslash: status %d, wrote %r, said %r" % (rc, written, err))
    out = os.path.join(work, "stale.inc")
    with open(out, "w", encoding="utf-8") as f:
        f.write("stale\n")
    rc, written, err = run(work, sketch, ["@SKETCH", out, "--function", "f"])
    with open(out, encoding="utf-8", newline="") as f:
        lifted = f.read()
    check(rc == 0 and lifted == HEADER + "\nstatic int f(int x);\n\n" + function + "\n",
          "an output file that is there already is written over: status %d, wrote %r" % (rc, lifted))
    out = os.path.join(work, "missing", "lifted.inc")
    rc, written, err = run(work, sketch, ["@SKETCH", out, "--function", "f"])
    check(rc == 1 and err.startswith("lift_from_sketch.py: cannot write " + out + ": "),
          "an output file in a folder that is not there: status %d, said %r" % (rc, err))


def main():
    with tempfile.TemporaryDirectory() as work:
        check_comments(work)
        check_literals(work)
        check_names(work)
        check_arguments(work)
    if failed:
        print("lift_from_sketch: %d of %d checks failed" % (failed, checks))
        sys.exit(1)
    print("lift_from_sketch: all %d checks passed" % checks)


if __name__ == "__main__":
    main()
