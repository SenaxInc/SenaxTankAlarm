#!/usr/bin/env python3
"""Checks where the server sketch reads the power notes of its clients, sends the emails that they owe
and forgets a removed client's, which the suite's test cannot see: it calls handlePowerNote(),
sendOwedPowerEmails() and forgetClientPower() itself.

    sketch_pins.py <server sketch .ino> <TankAlarm_Common.h> <stamp file>

- pollNotecard() hands the notes of POWER_INBOX_FILE to handlePowerNote(), once, and that is the file
  that the address of Notehub's route names (Step 8 of NOTEHUB_ROUTES_SETUP.md).
- loop() calls sendOwedPowerEmails() once, as a statement of its own block, so in every pass.
- removeClientData() calls forgetClientPower() for the client that it removes, once, as a statement of
  its own block and with no return before it: whoever removes a client, no email goes out about it.
- notefileParseFailureCounter() has room for every file that pollNotecard() reads: a note of a file
  without a place there is never given up when it cannot be read.
- Where the contacts are saved (handleContactsPost(), handleViewerContacts()) every table of the
  recipients' lists has "adminEmailRecipients", and its loop goes through all of the table: the
  Contacts page and a viewer send their contacts without that list, which must then be kept, and a
  contact that is removed leaves it as it leaves the others.

The sketch is read as GCC reads it (code_in_place() of ../tools/lift_from_sketch.py), so a call left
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


def body(code, head):
    """Where the function that the line `head` begins has its brace, and where the one that closes it ends."""
    starts = list(re.finditer("^" + re.escape(head) + r"\s*\{", code, re.M))
    if len(starts) != 1:
        fail("%s: found %d definitions, expected one" % (head, len(starts)))
    opening = starts[0].end() - 1
    end = closing_brace(code, opening)
    if end < 0:
        fail("%s: no closing brace found" % head)
    return opening, end + 1


def called_in_own_block(text, where, call):
    """Checks that the function `where`, whose braces and what is between them are `text`, has the
    statement `call` once, and under no condition. Returns what stands before it."""
    calls = [m.start() for m in re.finditer(r"\b" + re.escape(call + ";"), text)]
    if len(calls) != 1:
        fail("%s calls %s %d times, expected once" % (where, call, len(calls)))
    before = text[:calls[0]]
    if before.count("{") - before.count("}") != 1 or not re.search(r"[;{}]\s*$", before):
        fail("%s calls %s under a condition" % (where, call))
    return before


def tables_of_lists(src, code, head, expected):
    """Checks the tables of the recipients' lists in the function `head`, and the loop after each."""
    start, end = body(code, head)
    tables = list(re.finditer(r"\bconst char \*(\w+)\[(\d+)\] = \{([^{}]*)\};\s*"
                              r"for \(uint8_t (\w+) = 0; \4 < (\d+); \+\+\4\) \{[^{}]*\b\1\[\4\]",
                              code[start:end]))
    if len(tables) != expected:
        fail("%s: found %d tables of the recipients' lists with their loops, expected %d"
             % (head, len(tables), expected))
    for table in tables:
        # The names themselves stand in the sketch: a literal is blanked in `code`.
        names = re.findall(r'"(\w+)"', src[start + table.start(3):start + table.end(3)])
        if "adminEmailRecipients" not in names:
            fail("%s: %s[] lacks adminEmailRecipients" % (head, table.group(1)))
        if not len(names) == int(table.group(2)) == int(table.group(5)):
            fail("%s: %s[] has %d lists, room for %s, and a loop over %s"
                 % (head, table.group(1), len(names), table.group(2), table.group(5)))


def main():
    if len(sys.argv) != 4:
        fail("usage: sketch_pins.py <server sketch .ino> <TankAlarm_Common.h> <stamp file>")
    sketch, common, stamp = sys.argv[1:]
    with open(common, encoding="utf-8") as f:
        name = re.findall(r'^#define POWER_INBOX_FILE "([^"]*)"', f.read(), re.M)
    if name != ["power.qi"]:
        fail("POWER_INBOX_FILE is %s, and Notehub's route writes to power.qi" % (name or "not defined"))
    with open(sketch, encoding="utf-8") as f:
        src = f.read()
    code = code_in_place(src)  # as long as `src`, so a place in one is the same in the other

    poll = code[slice(*body(code, "static void pollNotecard()"))]
    if len(re.findall(r"\bprocessNotefile\(POWER_INBOX_FILE, handlePowerNote\);", poll)) != 1:
        fail("pollNotecard() does not hand the notes of POWER_INBOX_FILE to handlePowerNote()")
    files = len(re.findall(r"\bprocessNotefile\(", poll))
    counter = code[slice(*body(code, "static uint8_t *notefileParseFailureCounter(const char *fileName)"))]
    room = re.findall(r"\bNotefileParseFailureTracker trackers\[(\d+)\]", counter)
    if len(room) != 1:
        fail("notefileParseFailureCounter(): its table of files was not found")
    if files > int(room[0]):
        fail("pollNotecard() reads %d files, and notefileParseFailureCounter() has room for %s" % (files, room[0]))

    called_in_own_block(code[slice(*body(code, "void loop()"))], "loop()", "sendOwedPowerEmails()")
    removal = code[slice(*body(code, "static bool removeClientData(const char *clientUid)"))]
    if re.search(r"\breturn\b", called_in_own_block(removal, "removeClientData()", "forgetClientPower(clientUid)")):
        fail("removeClientData() can return before it calls forgetClientPower()")

    for head, tables in (("static void handleContactsPost(EthernetClient &client, const String &body)", 2),
                         ("static void handleViewerContacts(JsonDocument &doc, double epoch)", 1)):
        tables_of_lists(src, code, head, tables)

    with open(stamp, "w", encoding="utf-8") as f:
        f.write("pollNotecard() reads the power notes, loop() sends the emails that they owe, "
                "removeClientData() forgets them, and the admin's list is kept with the contacts\n")


if __name__ == "__main__":
    main()
