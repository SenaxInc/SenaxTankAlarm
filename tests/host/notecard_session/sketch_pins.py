#!/usr/bin/env python3
"""Checks what the notecard_session suite's test cannot see in the server's and the viewer's
sketch: the test calls serviceNotecardSession() itself, and starts the question over itself.

    sketch_pins.py <server sketch .ino> <viewer sketch .ino> <stamp file>

In each sketch:
  - TankAlarm_NotecardSession.h is included once, after the sketch's own config header
    (ServerConfig.h, ViewerConfig.h), which can then name another session length;
  - loop() calls serviceNotecardSession() once, at its own level (under no condition), with the
    pass's time: `now` in the server, `millis()` in the viewer;
  - nothing else calls it, and nothing but it asks the Notecard (gNotecardSession.ask()).
In the server, initializeNotecard() starts the question over once (gNotecardSession.startOver()),
and nothing else does: the Notecard is asked again after its settings were given anew.

A sketch is read as GCC reads it (code_in_place() of ../tools/lift_from_sketch.py), so a call left
in a comment, a literal or an #if 0 branch does not count. Writes the stamp file when every check
holds; stops the build otherwise, and says which check failed.
"""
import os
import re
import sys

# The reading of what is code (../tools/lift_from_sketch.py).
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools"))
from lift_from_sketch import closing_brace, code_in_place  # noqa: E402


def fail(message):
    sys.stderr.write("sketch_pins.py: %s\n" % message)
    sys.exit(1)


def body_of(code, name, pattern, what):
    """The text of the function whose opening line matches `pattern`, braces included, and where
    it starts in `code`."""
    starts = list(re.finditer(pattern, code, re.M))
    if len(starts) != 1:
        fail("%s: %s: found %d definitions, expected one" % (what, name, len(starts)))
    opening = starts[0].end() - 1
    end = closing_brace(code, opening)
    if end < 0:
        fail("%s: %s: no closing brace found" % (what, name))
    return code[opening:end + 1], opening


def depth_at(body, index):
    """How many braces are open at `index` of a function's text (1 is the function's own level)."""
    return body.count("{", 0, index) - body.count("}", 0, index)


def check(sketch, what, config_header, time_argument, starts_over):
    with open(sketch, encoding="utf-8") as f:
        src = f.read()
    code = code_in_place(src)

    includes = list(re.finditer(r"^[ \t]*#[ \t]*include[ \t]*<TankAlarm_NotecardSession\.h>", code, re.M))
    if len(includes) != 1:
        fail("%s: TankAlarm_NotecardSession.h is included %d times, expected once" % (what, len(includes)))
    # The config header's include. `code` has the same places as `src` and blanks what stands in
    # quotes, the quotes with it (as \x01), so the name is read from `src` where `code` has an
    # #include of a blanked name.
    configs = [quoted.start() for quoted in re.finditer(r"^[ \t]*#[ \t]*include[ \t]*(?=\x01)", code, re.M)
               if src.startswith('"' + config_header + '"', quoted.end())]
    if len(configs) != 1:
        fail("%s: %s is included %d times, expected once" % (what, config_header, len(configs)))
    if includes[0].start() < configs[0]:
        fail("%s: TankAlarm_NotecardSession.h is included before %s, which could then name no "
             "session length" % (what, config_header))

    loop, _ = body_of(code, "loop()", r"^void loop\(\) \{", what)
    calls = list(re.finditer(r"\bserviceNotecardSession\s*\(", loop))
    if len(calls) != 1:
        fail("%s: loop() calls serviceNotecardSession() %d times, expected once" % (what, len(calls)))
    wanted = r"\bserviceNotecardSession\s*\(\s*" + re.escape(time_argument) + r"\s*\)\s*;"
    if not re.match(wanted, loop[calls[0].start():]):
        fail("%s: loop() does not call serviceNotecardSession(%s)" % (what, time_argument))
    if depth_at(loop, calls[0].start()) != 1:
        fail("%s: loop() calls serviceNotecardSession() under a condition or in a block of its own" % what)

    # The prototype, the definition and loop()'s call.
    named = len(re.findall(r"\bserviceNotecardSession\s*\(", code))
    if named != 3:
        fail("%s: serviceNotecardSession( stands %d times in the sketch, expected 3 "
             "(its prototype, its definition and loop()'s call)" % (what, named))
    service, _ = body_of(code, "serviceNotecardSession()",
                         r"^static void serviceNotecardSession\(unsigned long now\) \{", what)
    asks = len(re.findall(r"\bgNotecardSession\s*\.\s*ask\s*\(", code))
    if asks != 1 or len(re.findall(r"\bgNotecardSession\s*\.\s*ask\s*\(", service)) != 1:
        fail("%s: gNotecardSession.ask() is called %d times in the sketch, expected once, "
             "in serviceNotecardSession()" % (what, asks))

    overs = len(re.findall(r"\bgNotecardSession\s*\.\s*startOver\s*\(", code))
    if starts_over:
        init, _ = body_of(code, "initializeNotecard()", r"^static void initializeNotecard\(\) \{", what)
        inside = list(re.finditer(r"\bgNotecardSession\s*\.\s*startOver\s*\(\s*\)\s*;", init))
        if overs != 1 or len(inside) != 1:
            fail("%s: gNotecardSession.startOver() is called %d times in the sketch, expected once, "
                 "in initializeNotecard()" % (what, overs))
        if depth_at(init, inside[0].start()) != 1:
            fail("%s: initializeNotecard() calls gNotecardSession.startOver() under a condition" % what)
    elif overs != 0:
        fail("%s: gNotecardSession.startOver() is called %d times, expected not at all "
             "(its Notecard is set up once, at a start)" % (what, overs))


def main():
    if len(sys.argv) != 4:
        fail("usage: sketch_pins.py <server sketch .ino> <viewer sketch .ino> <stamp file>")
    server, viewer, stamp = sys.argv[1], sys.argv[2], sys.argv[3]
    check(server, "server", "ServerConfig.h", "now", True)
    check(viewer, "viewer", "ViewerConfig.h", "millis()", False)
    with open(stamp, "w", encoding="utf-8") as f:
        f.write("each loop() calls serviceNotecardSession(); "
                "the server's initializeNotecard() starts it over\n")


if __name__ == "__main__":
    main()
