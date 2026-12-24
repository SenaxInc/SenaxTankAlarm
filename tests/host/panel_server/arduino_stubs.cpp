// What the Opta core's String.cpp takes from the rest of the core, and the heap its Strings grow
// on. String.cpp itself is the core's own file (ArduinoCore-API/api/String.cpp), built unchanged
// with string_prefix.h in front of it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern "C" {
char *itoa(int value, char *s, int radix) { snprintf(s, 34, radix == 16 ? "%x" : "%d", value); return s; }
char *ltoa(long value, char *s, int radix) { snprintf(s, 66, radix == 16 ? "%lx" : "%ld", value); return s; }
char *utoa(unsigned value, char *s, int radix) { snprintf(s, 34, radix == 16 ? "%x" : "%u", value); return s; }
char *ultoa(unsigned long value, char *s, int radix) { snprintf(s, 66, radix == 16 ? "%lx" : "%lu", value); return s; }
char *dtostrf(double val, signed char width, unsigned char prec, char *sout) {
  sprintf(sout, "%*.*f", (int)width, (int)prec, val);
  return sout;
}

// The heap under the Strings.
//   gStrLeft      growths that still work (-1: all of them)
//   gStrFailing   once those are used up: this many fail, then all work again (-1: all fail)
//   gStrMaxBytes  a growth to more than this many bytes fails (-1: no such limit)
//   gStrAllFail   every growth fails
// A request that does not grow the block (the String keeps its capacity) never comes here.
long gStrLeft = -1;
long gStrFailing = -1;
long gStrMaxBytes = -1;
int gStrAllFail = 0;
long gStrCalls = 0;   // growths asked for
long gStrFailed = 0;  // growths refused
void *tankStringRealloc(void *p, size_t n) {
  ++gStrCalls;
  bool fail = false;
  if (gStrAllFail) fail = true;
  if (gStrMaxBytes >= 0 && (long)n > gStrMaxBytes) fail = true;
  if (!fail && gStrLeft == 0) {
    fail = true;
    if (gStrFailing > 0 && --gStrFailing == 0) gStrLeft = -1;
  } else if (!fail && gStrLeft > 0) {
    --gStrLeft;
  }
  if (fail) {
    ++gStrFailed;
    return nullptr;
  }
  return realloc(p, n);
}
}
