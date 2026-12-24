// Forced in front of the Opta core's String.cpp (g++ -include), which is built unchanged for
// the harness: the realloc() it grows its Strings with is the harness's, which can refuse.
#include <stdlib.h>
#include <string.h>
#ifdef __cplusplus
#include <cstdlib>
extern "C" void *tankStringRealloc(void *p, size_t n);
#endif
#define realloc tankStringRealloc
