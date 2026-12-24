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
    # A literal that does not end on its line makes, as for GCC, one piece of text of the rest of
    # that line (and of the lines that splices join to it): a brace or a comment opener in it does
    # not count, and the next line is read as code. Where the line after an escape's splices is
    # empty, the escape's backslash comes right before a line's end and escapes nothing: the
    # string does not end on its line, and the brace on the next line closes the function.
    writes(work, "an escape whose line splices lead to an empty line",
           "static int f(int x) {\n  const char *s = \"a\\\\\n\n}\";\n  return s[x];\n}\n", LIFT_F,
           "\nstatic int f(int x);\n\nstatic int f(int x) {\n  const char *s = \"a\\\\\n\n}\n")
    lifts_whole(work, "a string carried on by a backslash that does not end on the next line",
                "static int f(int x) {\n  const char *s = \"a\\\nb; }\n  return s[x];\n}")
    # An escape that is not a backslash at a line's end carries nothing on: "\n" and then the
    # line's end leave the string open.
    writes(work, "a string whose line ends in an escape",
           "static int f(int x) {\n  const char *s = \"a\\n\n}\";\n  return s[x];\n}\n", LIFT_F,
           "\nstatic int f(int x);\n\nstatic int f(int x) {\n  const char *s = \"a\\n\n}\n")
    lifts_whole(work, "a string that does not end on its line, with a brace after it",
                "static int f(int x) {\n  const char *s = \"a\\ b {\n\";\n  return s[x];\n}")
    lifts_whole(work, "a string that does not end on its line, with a comment opener after it",
                "static int f(int x) {\n  const char *s = \"a /* {\n\";\n  return s[x];\n}")
    lifts_whole(work, "a quote at the start of a line that opens a literal that does not end",
                "static int f(int x) {\n  return x +\n'a; /* {\n}")
    lifts_whole(work, "an apostrophe in a #warning line, before a comment opener",
                "static int f(int x) {\n#warning it's x /* {\n  return x;\n}")
    stops(work, "a function that ends in a backslash in a literal",
          "static int f(int x) {\n  return '\\", LIFT_F, "function f: no closing brace found")
    lifts_whole(work, "a raw string that holds a brace",
                "static int f(int x) {\n  const char *s = R\"(})\";\n  return s[x];\n}")
    lifts_whole(work, "a raw string with a delimiter, a quote and a parenthesis",
                "static int f(int x) {\n  const char *s = R\"x()\" })x\";\n  return s[x];\n}")
    lifts_whole(work, "a raw string with a delimiter of 16 characters",
                "static int f(int x) {\n  const char *s = R\"0123456789abcdef(\" })0123456789abcdef\";\n"
                "  return s[x];\n}")
    # GCC takes in a delimiter the characters that C++ allows there: letters, digits, _, these, and
    # the quotes.
    for c in "{}[]#<>%:;.?*+-/^&|~!=,'_Z":
        lifts_whole(work, "a raw string whose delimiter is " + c,
                    "static int f(int x) {\n  const char *s = R\"%s(\")%s\"; if (x) {\n    return 1;\n"
                    "  }\n  return s[x];\n}" % (c, c))
    lifts_whole(work, "a raw string whose delimiter is {, in a block",
                "static int f(int x) {\n  if (x) { const char *s = R\"{(\"){\"; return s[0]; }\n  return 1;\n}")
    lifts_whole(work, "a raw string whose delimiter holds a quote",
                "static int f(int x) {\n  const char *s = R\"a\"(})a\"\"; if (x) {\n    return 1;\n"
                "  }\n  return s[x];\n}")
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
    # ... and so do FOO_R, $R and an R after a letter that is not ASCII (GCC's names may hold $ and
    # such letters), and a lower-case r.
    for name in ("FOO_R", "$R", "\u00e9R", "r"):
        lifts_whole(work, "a string after the name " + name,
                    "static int f(int x) {\n  const char *s = " + name + "\"(\\\")}\";\n  return s[x];\n}")
    # Nor does an R that ends its line, before a string at the start of the next one (R here is
    # a name, such as a macro's: a raw string's R touches its quote).
    lifts_whole(work, "an R at a line's end, before a string on the next line",
                "static int f(int x) {\n  const char *s = R\n\"(\\\")}\";\n  return s[x];\n}")
    # Nor does an R that follows a quote: it is the suffix of the literal before it, or a part of
    # a number. "(" is then an ordinary string, and the last quote opens a literal that does not
    # end on its line, which hides the brace after it.
    for text in ("\"a\"R", "'a'R", "0x'R"):
        lifts_whole(work, "%s before a string" % text,
                    "static int f(int x) {\n  const char *s = %s\"(\")\"; if (x) {\n  return s[x];\n}" % text)
    lifts_whole(work, "a character literal right after an R", "static int f(int x) {\n  return x == R'}';\n}")
    # GCC refuses a delimiter of more than 16 characters, or one with a character that it does not
    # take in one, and reads on to the first quote after the character that it stops at (on that
    # line or a later one).
    lifts_whole(work, "a raw string with a delimiter of 17 characters",
                "static int f(int x) {\n  const char *s = R\"0123456789abcdefg(\")0123456789abcdefg\"; }\n"
                "  return s[x];\n}")
    lifts_whole(work, "a raw string whose delimiter's 17th character is a quote",
                "static int f(int x) {\n  const char *s = R\"0123456789abcdef\"x\"; if (x) {\n    return 1;\n"
                "  }\n  return s[x];\n}")
    lifts_whole(work, "a raw string whose delimiter holds a quote and then a blank",
                "static int f(int x) {\n  const char *s = R\"a\"b c\"; if (x) {\n    return 1;\n"
                "  }\n  return s[x];\n}")
    for c, name in (("@", "an @"), ("$", "a $"), ("`", "a backtick"), ("\\", "a backslash"), (")", "a )"),
                    (" ", "a space"), ("\t", "a tab"), (chr(0xe9), "a letter that is not ASCII")):
        lifts_whole(work, "a raw string whose delimiter holds " + name,
                    "static int f(int x) {\n  const char *s = R\"%s(\")%s\"; if (x) {\n"
                    "  return s[x];\n}" % (c, c))
    lifts_whole(work, "a raw string whose delimiter is cut by a line's end",
                "static int f(int x) {\n  const char *s = R\"\nx\"; /* {\n  } */\n  return s[x];\n}")
    stops(work, "a raw string that does not end",
          "static int f(int x) {\n  const char *s = R\"(};\n  return s[x];\n}\n", LIFT_F,
          "function f: no closing brace found")
    # A number is read whole, as GCC reads one: a quote in it is a digit separator, which opens
    # no literal, so a comment opener after the number opens a comment.
    for number in ("1'000", "1'000'000", "0x1'F", "0b1'0", ".5'0", "1'000.0'5", "1e+5'0", "0x1p-1'0",
                   "1'a", "1'_", "1$2'3", "1''2", "1'''2", "1e+'a", "0x1P-'0", "1.'a"):
        lifts_whole(work, "the number %s, then a comment" % number,
                    "static int f(int x) {\n  return x + %s; /* {\n  } */\n}" % number)
    # A quote that ends a number, or that a dot, a $ or a letter that is not ASCII follows, or that
    # follows a name or a sign after a letter other than e or p, is no digit separator: it opens a
    # literal, which here does not end on its line. The brace on the next line closes the function.
    for text in ("1'", "1'.0", "1'$", "1'" + chr(0xe9), "1a+'b", "x1'000", "$1'000", "u8'a"):
        writes(work, "%s, then a comment opener" % text,
               "static int f(int x) {\n  return x + %s; /* {\n  } */\n}\n" % text, LIFT_F,
               "\nstatic int f(int x);\n\nstatic int f(int x) {\n  return x + %s; /* {\n  }\n" % text)
    lifts_whole(work, "a character literal with the prefix u8, then a comment",
                "static int f(int x) {\n  return x + u8'a'; /* {\n  } */\n}")



def check_what_is_read(work):
    # Definitions are looked for outside comments, literals and the #if branches that GCC never
    # reads: a copy kept in one of those is no definition. The live one is then lifted alone, and
    # where the copy is all that is left, the name is not found (a suite does not go on testing
    # code that is gone).
    function = "static int f(int x) {\n  return x;\n}"
    lifted_f = "\nstatic int f(int x);\n\n" + function + "\n"
    old = "static int f(int x) {\n  return 0;\n}"
    for what, text in (
            ("a block comment", "/*\n" + old + "\n*/\n"),
            ("a block comment that starts /*/", "/*/\n" + old + "\n*/\n"),
            ("a raw string", "static const char *page = R\"(\n" + old + "\n)\";\n"),
            ("a raw string with a delimiter", "static const char *page = R\"js(\n" + old + "\n)js\";\n"),
            ("a string carried over lines by backslashes",
             "static const char *s = \"\\\n" + old.replace("\n", "\\\n") + "\";\n"),
            ("an #if 0 branch", "#if 0\n" + old + "\n#endif\n"),
            ("an #if 0 branch with a comment after the 0", "#if 0  // the old one\n" + old + "\n#endif\n"),
            ("an #if 0 branch written with blanks", "  #  if 0\n" + old + "\n  #  endif\n"),
            ("an #if 0 branch written with tabs", "\t#\tif 0\n" + old + "\n\t#\tendif\n"),
            ("an #if 0 branch that holds an #if", "#if 0\n#ifdef X\n#endif\n" + old + "\n#endif\n"),
            ("an #if 0 branch that holds an #ifndef", "#if 0\n#ifndef X\n#endif\n" + old + "\n#endif\n"),
            ("an #if 0 branch whose #endif is in a comment", "#if 0\n/*\n#endif\n*/\n" + old + "\n#endif\n"),
            ("an #ifdef inside an #if 0 branch", "#if 0\n#ifdef X\n" + old + "\n#endif\n#endif\n"),
            ("an #if 0 branch inside an #ifdef", "#ifdef X\n#if 0\n" + old + "\n#endif\n#endif\n"),
            ("the #else of #if 1", "#if 1\n#else\n" + old + "\n#endif\n"),
            ("an #elif after #if 1", "#if 1\n#elif defined(X)\n" + old + "\n#endif\n"),
            ("the #else after #if 1 and an #elif", "#if 1\n#elif defined(X)\n#else\n" + old + "\n#endif\n"),
            ("the #else after #elif 1", "#ifdef X\n#elif 1\n#else\n" + old + "\n#endif\n"),
            ("an #elif 0", "#ifdef X\n#elif 0\n" + old + "\n#endif\n")):
        writes(work, "a function's old copy in %s, and the function" % what, text + function + "\n",
               LIFT_F, lifted_f)
        stops(work, "a function only in %s" % what, text, LIFT_F,
              "function f: found 0 definitions, expected one")
    # The other branches are read: the #else of #if 0, a branch whose condition is not worked out.
    writes(work, "a function in an #if 1 branch", "#if 1\n" + function + "\n#else\n" + old + "\n#endif\n",
           LIFT_F, lifted_f)
    writes(work, "a function in the #else of #if 0", "#if 0\n" + old + "\n#else\n" + function + "\n#endif\n",
           LIFT_F, lifted_f)
    writes(work, "a function in an #elif after #if 0", "#if 0\n" + old + "\n#elif X > 1\n" + function
           + "\n#endif\n", LIFT_F, lifted_f)
    writes(work, "a function after an #endif of no #if", "#endif\n" + function + "\n", LIFT_F, lifted_f)
    # A word glued to "if" makes no #if: GCC skips such a line in a dead branch.
    writes(work, "a function after an #if 0 branch that holds #if0", "#if 0\n#if0\n" + old + "\n#endif\n"
           + function + "\n", LIFT_F, lifted_f)
    stops(work, "a function in both branches of an #ifdef", "#ifdef X\n" + function + "\n#else\n" + old
          + "\n#endif\n", LIFT_F, "function f: found 2 definitions, expected one")
    stops(work, "a function after an #if 0 that does not end", "#if 0\n" + old + "\n" + function + "\n",
          LIFT_F, "function f: found 0 definitions, expected one")
    stops(work, "a function after a comment that does not close", "/* no end\n" + function + "\n", LIFT_F,
          "function f: found 0 definitions, expected one")
    # In a function, the lines of a dead branch do not count either.
    lifts_whole(work, "an #if 0 branch that holds an opening brace",
                "static int f(int x) {\n#if 0\n  if (x) {\n#else\n  if (x > 1) {\n#endif\n    return 1;\n"
                "  }\n  return 0;\n}")
    lifts_whole(work, "an #if 0 branch that holds a closing brace",
                "static int f(int x) {\n#if 0\n  }\n#endif\n  return x;\n}")
    # Quotes before the function are read as GCC reads them: a digit separator opens no literal
    # (the comment after it holds the old copy), and a literal that does not end on its line hides
    # the comment opener after it.
    writes(work, "a digit separator before a comment that holds an apostrophe and an old copy",
           "static long big = 1'000; /* it's\n" + old + "\n*/\n" + function + "\n", LIFT_F, lifted_f)
    writes(work, "an apostrophe in a #warning line before a comment opener",
           "#warning don't /* use the old one\n" + function + "\n", LIFT_F, lifted_f)
    # The declaration ends where the function's head does, before a comment.
    writes(work, "a // comment between a function's parameters and its brace",
           "static int f(int x)  // f\n{\n  return x;\n}\n", LIFT_F,
           "\nstatic int f(int x);\n\nstatic int f(int x)  // f\n{\n  return x;\n}\n")
    writes(work, "a string in a function's head", "static int f(int x) __attribute__((section(\".t\"))) {\n"
           "  return x;\n}\n", LIFT_F, "\nstatic int f(int x) __attribute__((section(\".t\")));\n\n"
           "static int f(int x) __attribute__((section(\".t\"))) {\n  return x;\n}\n")
    writes(work, "a comment that holds = before a function's brace",
           "static int f(int x) /* x = 0 */ {\n  return x;\n}\n", LIFT_F,
           "\nstatic int f(int x);\n\nstatic int f(int x) /* x = 0 */ {\n  return x;\n}\n")

    pin = "\n#ifndef PIN\n#define PIN 4\n#endif\n"
    lift_pin = ["@SKETCH", "@OUT", "--define", "PIN"]
    for what, text in (("a block comment", "/*\n#define PIN 3\n*/\n"),
                       ("a raw string", "static const char *s = R\"(\n#define PIN 3\n)\";\n"),
                       ("an #if 0 branch", "#if 0\n#define PIN 3\n#endif\n"),
                       ("the #else of #if 1", "#if 1\n#else\n#define PIN 3\n#endif\n")):
        writes(work, "a #define's old copy in %s, and the #define" % what, text + "#define PIN 4\n",
               lift_pin, pin)
        stops(work, "a #define only in %s" % what, text, lift_pin, "#define PIN: found 0 times, expected once")
    # A comment after the value is not lifted with it: one that goes on over lines would not end.
    writes(work, "a #define with a // comment after its value", "#define PIN 4  // the pin\n", lift_pin, pin)
    writes(work, "a #define with a comment after its value", "#define PIN 4 /* the pin */\n", lift_pin, pin)
    writes(work, "a #define with a comment after its value that goes on over lines",
           "#define PIN 4 /* the\n   pin */\n", lift_pin, pin)
    writes(work, "a #define with a comment inside its value", "#define PIN (4 /* the pin */ + 0)\n", lift_pin,
           "\n#ifndef PIN\n#define PIN (4 /* the pin */ + 0)\n#endif\n")
    writes(work, "a #define whose value is a string that holds // and /*", "#define PATH \"/cfg//a/*b\"\n",
           ["@SKETCH", "@OUT", "--define", "PATH"], "\n#ifndef PATH\n#define PATH \"/cfg//a/*b\"\n#endif\n")
    writes(work, "a #define whose // comment is carried on by a backslash", "#define PIN 4 // the \\\n  pin\n",
           lift_pin, pin)
    stops(work, "a #define whose string is carried on by a backslash", "#define PATH \"a\\\nb\"\n",
          ["@SKETCH", "@OUT", "--define", "PATH"], "#define PATH goes over more than one line")
    stops(work, "a #define whose value is only a comment", "#define PIN /* none */\n", lift_pin,
          "#define PIN: found 0 times, expected once")

    gA = "\nstatic int gA = 3;\n"
    lift_gA = ["@SKETCH", "@OUT", "--variable", "gA"]
    for what, text in (("a block comment", "/*\nstatic int gA = 2;\n*/\n"),
                       ("a raw string", "static const char *s = R\"(\nstatic int gA = 2;\n)\";\n"),
                       ("an #if 0 branch", "#if 0\nstatic int gA = 2;\n#endif\n")):
        writes(work, "a variable's old copy in %s, and the variable" % what, text + "static int gA = 3;\n",
               lift_gA, gA)
        stops(work, "a variable only in %s" % what, text, lift_gA,
              "variable gA: found 0 definitions, expected one")
    # A name in a value, a string or an array's size is no definition of it.
    writes(work, "a variable named in another's value", "static int gA = 3;\nstatic int gB = gA;\n", lift_gA,
           gA)
    writes(work, "a variable named in a value before its definition",
           "static int gB = gA + 1;\nstatic int gA = 3;\n", lift_gA, gA)
    writes(work, "a variable named in the value of a line's second variable",
           "static int gB = 1, gC = gA;\nstatic int gA = 3;\n", lift_gA, gA)
    writes(work, "a variable named after a literal in another's value",
           "static int gA = 3;\nstatic int gB = 'a' + gA;\n", lift_gA, gA)
    writes(work, "a variable named in a string", "static const char *gB = \"gA\";\nstatic int gA = 3;\n",
           lift_gA, gA)
    writes(work, "a variable named in an array's size", "static const int gA = 3;\nstatic int gB[gA];\n",
           lift_gA, "\nstatic const int gA = 3;\n")
    stops(work, "a variable named only in another's value", "static int gB = gA;\n", lift_gA,
          "variable gA: found 0 definitions, expected one")
    # Where a line declares more than one variable, the whole line is lifted.
    writes(work, "a variable declared second on its line", "static int gB = 1, gA = 2;\n", lift_gA,
           "\nstatic int gB = 1, gA = 2;\n")
    writes(work, "a variable declared second on its line, after an array", "static int gB[2], gA;\n", lift_gA,
           "\nstatic int gB[2], gA;\n")
    writes(work, "a variable declared first on its line and named in the second's value",
           "static int gA = 1, gB = gA;\n", lift_gA, "\nstatic int gA = 1, gB = gA;\n")
    # A line that declares more than one of the variables named is written once, where the first of
    # them is named: twice, the test would define its variables twice.
    writes(work, "two variables of one line, both named", "static int gA = 1, gBB = 2;\n",
           ["@SKETCH", "@OUT", "--variable", "gA", "--variable", "gBB"], "\nstatic int gA = 1, gBB = 2;\n")
    writes(work, "two variables of one line, named with another between them",
           "static int gA = 1, gB = 2;\nstatic int gC = 3;\n",
           ["@SKETCH", "@OUT", "--variable", "gB", "--variable", "gC", "--variable", "gA"],
           "\nstatic int gA = 1, gB = 2;\n\nstatic int gC = 3;\n")
    writes(work, "two lines of two variables each, named in turn",
           "static int gA = 1, gB = 2;\nstatic int gC = 3, gD = 4;\n",
           ["@SKETCH", "@OUT", "--variable", "gC", "--variable", "gA", "--variable", "gD", "--variable", "gB"],
           "\nstatic int gC = 3, gD = 4;\n\nstatic int gA = 1, gB = 2;\n")
    writes(work, "an array with an attribute after its size", "static const char gA[] PROGMEM = \"a\";\n",
           lift_gA, "\nstatic const char gA[] PROGMEM = \"a\";\n")
    stops(work, "an attribute named as a variable", "static const char gB[] PROGMEM = \"b\";\n",
          ["@SKETCH", "@OUT", "--variable", "PROGMEM"], "variable PROGMEM: found 0 definitions, expected one")
    writes(work, "a variable whose value is a string that holds a semicolon",
           "static const char *gA = \"a;b\";\n", lift_gA, "\nstatic const char *gA = \"a;b\";\n")
    writes(work, "a comment between a variable's name and its value", "static int gA /* count */ = 3;\n",
           lift_gA, "\nstatic int gA /* count */ = 3;\n")
    # What the script does not tell apart (see its notes): a name in a type, and one after a comma
    # in a value (between a template's arguments), count as declared. Where the variable is declared
    # as well, it is found twice, and the script stops.
    stops(work, "a variable named in another's type", "static int gA = 3;\nstatic Foo<gA> gB;\n", lift_gA,
          "variable gA: found 2 definitions, expected one")
    stops(work, "a variable named after a comma in another's value", "static int gA = 3;\n"
          "static int gB = f<1, gA>;\n", lift_gA, "variable gA: found 2 definitions, expected one")


def check_joined_lines(work):
    # GCC joins the lines that a line splice joins before it reads anything else: what a splice
    # cuts in two is read as one.
    lifts_whole(work, "a comment opener cut in two by a splice",
                "static int f(int x) {\n  /\\\n* } */\n  return x;\n}")
    lifts_whole(work, "a comment closer cut in two by a splice",
                "static int f(int x) {\n  /* } *\\\n/ if (x) {\n    return 1;\n  }\n  return x;\n}")
    lifts_whole(work, "a number cut in two by a splice, then a comment",
                "static int f(int x) {\n  return x + 1'\\\n000; /* {\n  } */\n}")
    # FOO and R"... joined: FOOR, and an ordinary string "(\")}" that holds the brace.
    lifts_whole(work, "a name cut from the R after it by a splice",
                "static int f(int x) {\n  const char *s = FOO\\\nR\"(\\\")}\";\n  return s[x];\n}")
    # R and "(")" joined: a raw string that holds a quote, and the brace after it counts.
    lifts_whole(work, "a raw string's R cut from its quote by a splice",
                "static int f(int x) {\n  const char *s = R\\\n\"(\")\"; if (x) {\n    return s[0];\n"
                "  }\n  return 0;\n}")
    function = "static int f(int x) {\n  return x;\n}"
    lifted_f = "\nstatic int f(int x);\n\n" + function + "\n"
    old = "static int f(int x) {\n  return 0;\n}"
    writes(work, "an #if 0 cut in two by a splice, around an old copy", "#if \\\n0\n" + old + "\n#endif\n"
           + function + "\n", LIFT_F, lifted_f)
    writes(work, "an #if 0 whose # is cut from its if by a splice, around an old copy",
           "#\\\nif 0\n" + old + "\n#endif\n" + function + "\n", LIFT_F, lifted_f)
    # A line end in a comment or a raw string ends no directive: GCC reads on over it. An #if's
    # condition that goes on after a comment is not a bare 1 (here it is 1 && 0), so every branch
    # is read; a #define's value that goes on is not lifted.
    writes(work, "a function in the #else of an #if 1 that goes on after a comment",
           "#if 1 /* one\n  more */ && 0\n#else\n" + function + "\n#endif\n", LIFT_F, lifted_f)
    stops(work, "a #define's value that goes on after a comment", "#define PIN 4 /* a\n  b */ + 1\n",
          ["@SKETCH", "@OUT", "--define", "PIN"], "#define PIN goes over more than one line")
    stops(work, "a #define's value that goes on in a raw string", "#define PAGE R\"(a\nb)\"\n",
          ["@SKETCH", "@OUT", "--define", "PAGE"], "#define PAGE goes over more than one line")
    writes(work, "a #define with a comment over two lines before its value", "#define PIN /* a\n  b */ 4\n",
           ["@SKETCH", "@OUT", "--define", "PIN"], "\n#ifndef PIN\n#define PIN 4\n#endif\n")
    writes(work, "an #if 0 after a comment that starts its line, around an old copy",
           "/* old\n */ #if 0\n" + old + "\n#endif\n" + function + "\n", LIFT_F, lifted_f)
    writes(work, "an #if 0 whose # and if stand on either side of a comment, around an old copy",
           "# /* a\n */ if 0\n" + old + "\n#endif\n" + function + "\n", LIFT_F, lifted_f)
    pin = "\n#ifndef PIN\n#define PIN 4\n#endif\n"
    for what, text in (("after a comment that starts its line", "/* a\n */ #define PIN 4\n"),
                       ("whose # and define stand on either side of a comment", "# /* a\n */ define PIN 4\n"),
                       ("whose name comes after a comment", "#define /* a\n */ PIN 4\n")):
        writes(work, "a #define " + what, text, ["@SKETCH", "@OUT", "--define", "PIN"], pin)
    # GCC keeps a raw string's lines apart: its end must stand in the sketch as it is.
    stops(work, "a raw string whose end is cut in two by a splice",
          "static int f(int x) {\n  const char *s = R\"(})\\\n\";\n  return s[x];\n}\n", LIFT_F,
          "function f: no closing brace found")
    lifts_whole(work, "a raw string after a splice, just before a closing brace",
                "static int f(int x) {\n  const char *t[] = {R\\\n\"(a)\"};\n  return t[0][x];\n}")
    lifts_whole(work, "a raw string that holds a backslash at a line's end",
                "static int f(int x) {\n  const char *s = R\"(}\\\n{)\";\n  if (x) {\n    return s[0];\n"
                "  }\n  return 0;\n}")
    # What is lifted is copied with its splices.
    writes(work, "a function whose head goes on over a splice", "static int \\\nf(int x) {\n  return x;\n}\n",
           LIFT_F, "\nstatic int \\\nf(int x);\n\nstatic int \\\nf(int x) {\n  return x;\n}\n")
    writes(work, "a function whose static is cut in two by a splice",
           "sta\\\ntic int f(int x) {\n  return x;\n}\n", LIFT_F,
           "\nsta\\\ntic int f(int x);\n\nsta\\\ntic int f(int x) {\n  return x;\n}\n")
    writes(work, "a variable that goes on over a splice", "static int gA = \\\n  3;\n",
           ["@SKETCH", "@OUT", "--variable", "gA"], "\nstatic int gA = \\\n  3;\n")
    writes(work, "a #define whose name is on the line after the splice", "#define \\\nPIN 4\n",
           ["@SKETCH", "@OUT", "--define", "PIN"], "\n#ifndef PIN\n#define PIN 4\n#endif\n")
    writes(work, "a #define whose value is on the line after the splice", "#define PIN \\\n4\n",
           ["@SKETCH", "@OUT", "--define", "PIN"], "\n#ifndef PIN\n#define PIN 4\n#endif\n")
    writes(work, "a variable whose line ends in a splice", "static int gA = 3;\\\nstatic int gB = 4;\n",
           ["@SKETCH", "@OUT", "--variable", "gA"], "\nstatic int gA = 3;\n")


def check_code_in_place():
    """code_in_place(), which another script imports: the sketch as the searches read it, each
    character where it stands, so that the braces that are left are the code's."""
    sys.path.insert(0, HERE)
    import lift_from_sketch
    sketch = ("static int f(int x) {\n"
              "  // }\n"
              "  /* { */\n"
              "  const char *s = \"}\";\n"
              "  char c = '{';\n"
              "  const char *r = R\"x(})x\";\n"
              "  long n = 1'000; char d = '}';\n"
              "#if 0\n"
              "  {\n"
              "#endif\n"
              "  return x;\n"
              "}\n")
    code = lift_from_sketch.code_in_place(sketch)
    check(len(code) == len(sketch), "code_in_place(): %d characters for %d" % (len(code), len(sketch)))
    braces = [i for i, c in enumerate(code) if c in "{}"]
    check(braces == [sketch.index("{"), len(sketch) - 2],
          "code_in_place(): braces in comments, literals and a dead branch left at %r" % braces)
    check(code.startswith("static int f(int x) {\n") and "long n = 1'000; char d = " in code
          and code.endswith("  return x;\n}\n"), "code_in_place(): the code moved or changed: %r" % code)
    # A line splice: its characters stay where they are; the comment that it carries on to the next
    # line takes that line's brace with it.
    sketch = "static int f() {\n  // a \\\n  }\n  return \\\n0;\n}\n"
    code = lift_from_sketch.code_in_place(sketch)
    check(len(code) == len(sketch), "code_in_place() with splices: %d characters for %d"
          % (len(code), len(sketch)))
    braces = [i for i, c in enumerate(code) if c in "{}"]
    check(braces == [sketch.index("{"), len(sketch) - 2],
          "code_in_place() with splices: a brace in a comment carried on by a splice left at %r" % braces)
    check(code.count("\n") == sketch.count("\n") and "  return \\\n0;\n}\n" in code
          and code[sketch.index("\\")] == "\\", "code_in_place() with splices: %r" % code)


def check_names(work):
    sketch = ("#define ONE 1\n#  define TWO (ONE + 1)  // two\n#define LONG 1 + \\\n  2\n"
              "static int gA = 3;\nstatic const char *gB = \"b\";\n"
              "static int b(int x) {\n  return x + gA;\n}\n"
              "static int a(int x) {\n  return b(x) + TWO;\n}\n")
    writes(work, "defines, variables, declarations and functions, each in the order named", sketch,
           ["@SKETCH", "@OUT", "--function", "b", "--define", "TWO", "--variable", "gB",
            "--function", "a", "--define", "ONE", "--variable", "gA"],
           "\n#ifndef TWO\n#define TWO (ONE + 1)\n#endif\n"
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
    stops(work, "a variable whose value is on the next line", "static unsigned long gLast\n  = 0;\n",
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
    writes(work, "a function declared before its definition", "static int f(int x);\n\n" + function + "\n",
           LIFT_F, "\nstatic int f(int x);\n\n" + function + "\n")
    stops(work, "a function only declared, before another's definition",
          "static int f(int x);\nstatic int g(int y) {\n  return y;\n}\n", LIFT_F,
          "function f: found 0 definitions, expected one")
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
        check_what_is_read(work)
        check_joined_lines(work)
        check_code_in_place()
        check_names(work)
        check_arguments(work)
    if failed:
        print("lift_from_sketch: %d of %d checks failed" % (failed, checks))
        sys.exit(1)
    print("lift_from_sketch: all %d checks passed" % checks)


if __name__ == "__main__":
    main()
