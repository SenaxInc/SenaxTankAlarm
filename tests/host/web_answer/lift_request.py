#!/usr/bin/env python3
"""Copies the start of handleWebRequests() out of the server's or the viewer's sketch, for the
web_answer suite.

    lift_request.py <sketch .ino> <output file> <name for the copy>

The suite runs what the sketch does with a new connection until its request is read, and nothing
after it, where each page and each request of a page has its own handler: from the function's first
line to the end of its "if (!readHttpRequest(...)) {" block. The copy then goes on to
requestGoesOn(client, method, path), which the test defines.

../tools/lift_from_sketch.py lifts whole functions only. A line that this script looks for and does
not find once stops it, and the build.
"""
import re
import sys

sketch, out, name = sys.argv[1:4]
text = open(sketch, encoding='utf-8', newline='').read()

FIRST = 'static void handleWebRequests() {\n'
if text.count(FIRST) != 1:
    sys.exit("lift_request.py: handleWebRequests()'s first line, once, not found in %s" % sketch)
start = text.index(FIRST) + len(FIRST)
end = text.index('\n}\n', start)  # the closing brace, at the start of its line
read = re.findall(r'\n  if \(!readHttpRequest\([^\n]*\)\) \{\n(?:    [^\n]*\n)*  \}\n', text[start:end])
if len(read) != 1:
    sys.exit('lift_request.py: "if (!readHttpRequest(...)) {" and its block, once, not found in %s' % sketch)
body = text[start:text.index(read[0], start) + len(read[0])]

with open(out, 'w', encoding='utf-8', newline='') as f:
    f.write('// The start of handleWebRequests() in a sketch, copied by lift_request.py.\n')
    f.write('static void %s() {\n%s  requestGoesOn(client, method, path);\n}\n' % (name, body))
