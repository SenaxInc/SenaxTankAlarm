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
  std::map<void *, size_t> sizes;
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
    if (!take()) {
      return nullptr;
    }
    void *p = malloc(n);
    sizes[p] = n;
    return p;
  }
  void deallocate(void *p) override {
    sizes.erase(p);
    free(p);
  }
  void *reallocate(void *p, size_t n) override {
    const size_t was = p != nullptr && sizes.count(p) ? sizes[p] : 0;
    if (n > was && !take()) {
      return nullptr;
    }
    void *q = realloc(p, n);
    if (q != nullptr) {
      sizes.erase(p);
      sizes[q] = n;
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
