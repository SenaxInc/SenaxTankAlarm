// A heap that runs out. Allocations past a count fail, as on a client
// or a server whose memory is used up; shrinking a block always works, as with newlib. Include it
// after ArduinoJson.h, and put "#define JsonDocument TestJsonDocument" before the code lifted out
// of a sketch, so that its documents take their memory from here.
#include <cstdlib>
#include <map>
struct FailingAllocator : ArduinoJson::Allocator {
  long left = -1;     // allocations that still work; -1: every one does
  long failing = -1;  // once those are used up: this many fail, then all work again; -1: all fail
  long failed = 0;
  // Allocations of refuseFrom to refuseTo bytes fail as well, whatever the count says (0 and 0:
  // none): a heap with no block left that large, where smaller ones are still to be had.
  size_t refuseFrom = 0;
  size_t refuseTo = 0;
  bool refused(size_t n) {
    if (refuseTo == 0 || n < refuseFrom || n > refuseTo) {
      return false;
    }
    ++failed;
    return true;
  }
  std::map<void *, size_t> sizes;
  // The bytes the documents hold, and the most they held since `peak` was last set.
  size_t live = 0;
  size_t peak = 0;
  void held(long change) {
    live = (size_t)((long)live + change);
    if (live > peak) peak = live;
  }
  bool take() {
    if (left == 0) {
      ++failed;
      if (failing > 0 && --failing == 0) {
        left = -1;
      }
      return false;
    }
    if (left > 0) {
      --left;
    }
    return true;
  }
  void *allocate(size_t n) override {
    if (refused(n) || !take()) {
      return nullptr;
    }
    void *p = malloc(n);
    sizes[p] = n;
    held((long)n);
    return p;
  }
  void deallocate(void *p) override {
    if (sizes.count(p)) held(-(long)sizes[p]);
    sizes.erase(p);
    free(p);
  }
  void *reallocate(void *p, size_t n) override {
    const size_t was = p != nullptr && sizes.count(p) ? sizes[p] : 0;
    if (n > was && (refused(n) || !take())) {
      return nullptr;
    }
    void *q = realloc(p, n);
    if (q != nullptr) {
      sizes.erase(p);
      sizes[q] = n;
      held((long)n - (long)was);
    }
    return q;
  }
};
static FailingAllocator gAlloc;
class TestJsonDocument : public ArduinoJson::JsonDocument {
 public:
  TestJsonDocument() : ArduinoJson::JsonDocument(&gAlloc) {}
};
// Runs out after `n` more allocations (-1: never): for good, or for `fails` allocations.
static void heapLeft(long n, long fails = -1) {
  gAlloc.left = n;
  gAlloc.failing = fails;
  gAlloc.failed = 0;
}
// From now on allocations of `from` to `to` bytes fail (0 and 0: none do).
static void heapRefusesSizes(size_t from, size_t to) {
  gAlloc.refuseFrom = from;
  gAlloc.refuseTo = to;
}
