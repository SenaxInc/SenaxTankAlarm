// Host tests for the server's Ethernet start and link watch: ethernetBegin(), initializeEthernet()
// and serviceEthernetLink() in the server sketch, with the mark of a restart in an RTC backup
// register. A server whose network is away must stay up (the watchdog restarted it every six
// minutes), and a server whose link does not come up at a start restarts for it a few times, 5
// minutes apart, and then comes to rest.
// And for the hardware (MAC) address that a start prints: ethernetHardwareAddress() in the server
// sketch and in the viewer's, with the viewer's initializeEthernet(). It is the address that the
// network stack tells, asked for once the interface is there, and no start hands the Ethernet
// library an address of its own. See README.md.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <Arduino.h>

// The sketch as it is built for the Opta (mbed), with the watchdog.
#define ARDUINO_OPTA 1
#define ARDUINO_ARCH_MBED 1
#define TANKALARM_WATCHDOG_AVAILABLE 1

#include <ethernet_link_common.inc>  // WATCHDOG_TIMEOUT_SECONDS, from TankAlarm_Common.h

static const unsigned long WATCHDOG_MS = WATCHDOG_TIMEOUT_SECONDS * 1000UL;

// newlib's strlcpy, which glibc has only in its newest versions: the lifted code's strlcpy is
// this one.
static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = std::strlen(src);
  if (size > 0) {
    const size_t copied = (length < size - 1) ? length : size - 1;
    std::memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

static int gChecks = 0;
static int gFailures = 0;
static const char *gCase = "";

#define CHECK(cond)                                                                  \
  do {                                                                               \
    ++gChecks;                                                                       \
    if (!(cond)) {                                                                   \
      ++gFailures;                                                                   \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, gCase, #cond); \
    }                                                                                \
  } while (0)

#define CHECK_EQ(a, b)                                                                       \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const unsigned long long checkA = static_cast<unsigned long long>(a);                    \
    const unsigned long long checkB = static_cast<unsigned long long>(b);                    \
    if (checkA != checkB) {                                                                  \
      ++gFailures;                                                                           \
      std::printf("%s:%d: [%s] CHECK_EQ failed: %s is %llu, %s is %llu\n", __FILE__, __LINE__, \
                  gCase, #a, checkA, #b, checkB);                                            \
    }                                                                                        \
  } while (0)

// ---- Time, and what ends a start of the server ----
// gWorldMs is the test's own time, which no restart sets back. hostMillis (Arduino.h) is the
// server's: 0 at each start, 32 bits.
static const uint64_t NEVER = UINT64_MAX;
static uint64_t gWorldMs = 0;

// A restart, thrown through the sketch's code to the test as a reset ends it on the Opta: the
// sketch's own (SOFT), the watchdog's, or one from outside (a reset by hand, a flash, a power cut
// that the backup registers outlast).
struct ServerReset {
  enum Kind { SOFT, WATCHDOG, OUTSIDE } kind;
};

// ---- The watchdog, as mbed's behaves on the Opta ----
// It restarts the server once WATCHDOG_MS pass with no kick. A kick before its start reaches no
// watchdog (the server's safeSleep() kicks at each start before the watchdog runs).
struct Watchdog {
  bool running = false;
  uint32_t timeoutMs = 0;
  uint64_t lastKick = 0;
  unsigned long longestGap = 0;
  int kicks = 0;
  int kicksBeforeStart = 0;
};
static Watchdog gWatchdog;
static unsigned long gLongestGapOfAll = 0;  // over every start of a case

class MbedWatchdogHelper {
 public:
  bool start(uint32_t timeoutMs) {
    gWatchdog.running = true;
    gWatchdog.timeoutMs = timeoutMs;
    gWatchdog.lastKick = gWorldMs;
    return true;
  }
  void kick() {
    if (!gWatchdog.running) {
      ++gWatchdog.kicksBeforeStart;
      return;
    }
    ++gWatchdog.kicks;
    gWatchdog.lastKick = gWorldMs;
  }
};
static MbedWatchdogHelper mbedWatchdog;

// ---- The network, and the Opta's network stack ----
// What the test sets: the world around the server.
struct World {
  bool cable = true;       // a cable to a switch that is on
  bool dhcpServer = true;  // a DHCP server that answers
  bool phyStuck = false;   // the PHY brings no link up until the server restarts (what a USB flash
                           // often leaves for the first start)
  int stuckRestarts = 0;   // how many restarts a stuck PHY stays stuck through: a restart is one
                           // more try at the link, not a sure cure
  int startFails = 0;      // how many more starts of the interface's hardware fail
  bool markKeeps = true;   // the RTC backup register keeps what is written to it
  bool backupOpenAtStart = false;  // the backup registers' write protection is off at a start
                                   // (the sketch is not to count on it)
  unsigned long linkAfterMs = 2500;      // the link's negotiation
  unsigned long leaseAfterMs = 1200;     // DHCP's answer
  unsigned long hardwareStartMs = 2300;  // what a start of the interface's hardware takes
  unsigned long beginTakesMs = 0;        // what any other call of begin() takes (the link can
                                         // come up while the sketch is in one)
};
static World gWorld;

// The stack as the sketch meets it through the Ethernet library. This follows the code of the
// Opta core's Ethernet library and of mbed OS's LWIP interface (core 4.6.0), read, not measured
// on a board:
//  - The first Ethernet.begin() of a start makes the interface, which starts its hardware and
//    resets the PHY. Where that fails, no interface is there, and the next begin() tries again.
//  - begin() asks for a bring-up. With one already under way (waiting for the link or for DHCP)
//    the ask changes nothing, the mode included; with the interface up it changes nothing either.
//  - The stack carries a bring-up through by itself: when the link comes up it starts DHCP, or
//    takes the static address, and the interface is up once it has an address. When the link goes
//    down the interface is "connecting" again, and comes back with the link.
//  - Ethernet.linkStatus() is LinkON only while the interface is up and has had an address since
//    its bring-up. (So after a link that came back it is LinkON at once, while with DHCP the
//    address is asked for anew and localIP() is 0.0.0.0 until the lease is there.)
//  - Ethernet.end() takes the interface down, its address off it and DHCP to an end; the PHY's
//    link stays. A begin() after it is a new bring-up, in the mode that it asks for. But a DHCP
//    that still waited for the link is not forgotten: it starts with the next link, also on an
//    interface that has a static address by then.
//  - begin() waits for that itself, as long as it is told (60 s when it is not told), in steps of
//    10 ms that kick no watchdog.
//  - The hardware (MAC) address is the board's own, from the factory. An address that begin() is
//    handed goes to the driver's set_hwaddr(), which is empty in the Opta's build of mbed OS: the
//    network never has it. The stack tells the address, as text in small letters, once the
//    interface is there. Before that the library has no text to read: macAddress() then says
//    "ff:ff:ff:ff:ff:ff", and MACAddress(bytes) reads through a null pointer and hands back
//    leftovers (0x30 six times in a server's log).
struct Stack {
  enum Connected { DISCONNECTED, CONNECTING, GLOBAL_UP };
  bool made = false;     // the interface is there
  Connected connected = DISCONNECTED;
  bool dhcpMode = true;  // the mode of the bring-up in force
  bool dhcpWaits = false;    // a link that comes up starts DHCP (the stack's dhcp_has_to_be_set)
  bool dhcpStarted = false;
  bool leased = false;       // the address is one that DHCP gave
  bool netifUp = false;
  bool addressNow = false;  // the interface holds an address
  bool hadAddress = false;  // it held one at some time since the bring-up (the stack's has_addr_state)
  bool phyUp = false;
  uint64_t phyUpAt = NEVER;
  uint64_t leaseAt = NEVER;
};
static Stack gStack;

struct BeginCall {
  uint64_t at;
  bool staticMode;
  unsigned long waitMs;
};
static std::vector<BeginCall> gBegins;
static int gBeginsThisStart = 0;
static unsigned long gLinkAsks = 0;  // the sketch's calls of Ethernet.linkStatus()
static int gAddressesHandedOver = 0;  // its calls of Ethernet.begin() with an address of its own
static int gEarlyAddressReads = 0;    // its calls of Ethernet.MACAddress() with no interface there

// The stack's netif_status_irq(): called when the interface goes up or its address changes.
static void stackStatus() {
  if (gStack.netifUp && gStack.phyUp) {
    if (gStack.addressNow) gStack.hadAddress = true;
    if (gStack.hadAddress) gStack.connected = Stack::GLOBAL_UP;
  }
}

// The link came up (the stack's netif_link_irq() and set_dhcp()): the interface goes up, and with
// DHCP the client is stopped, which takes the address off the interface, and started anew.
static void stackLinkUp() {
  gStack.phyUp = true;
  gStack.phyUpAt = NEVER;
  if (gStack.connected != Stack::CONNECTING) return;
  gStack.netifUp = true;
  stackStatus();
  if (gStack.dhcpWaits) {
    if (gStack.dhcpMode || gStack.dhcpStarted) {
      gStack.addressNow = false;
      gStack.leased = false;
    }
    gStack.dhcpStarted = true;
    gStack.leaseAt = gWorld.dhcpServer ? gWorldMs + gWorld.leaseAfterMs : NEVER;
  }
}

static void stackLinkDown() {
  gStack.phyUp = false;
  gStack.phyUpAt = NEVER;
  gStack.leaseAt = NEVER;
  if (gStack.netifUp) {
    gStack.connected = Stack::CONNECTING;
    gStack.netifUp = false;
  }
}

static void stackLease() {
  gStack.leaseAt = NEVER;
  if (gStack.netifUp && gStack.phyUp) {
    gStack.addressNow = true;
    gStack.leased = true;
    stackStatus();
  }
}

static void setCable(bool in) {
  gWorld.cable = in;
  if (!in) {
    stackLinkDown();
  } else if (gStack.made && !gWorld.phyStuck && !gStack.phyUp) {
    gStack.phyUpAt = gWorldMs + gWorld.linkAfterMs;
  }
}

static void setDhcpServer(bool there) {
  gWorld.dhcpServer = there;
  if (!there) {
    gStack.leaseAt = NEVER;
  } else if (gStack.netifUp && gStack.phyUp && gStack.dhcpStarted && !gStack.leased) {
    gStack.leaseAt = gWorldMs + gWorld.leaseAfterMs;  // the stack's next DHCP request is answered
  }
}

// What the test has the world do, at a time of its own.
struct WorldEvent {
  uint64_t at;
  std::function<void()> act;
};
static std::vector<WorldEvent> gEvents;  // in the order of their times

static void at(uint64_t when, std::function<void()> act) {
  size_t i = gEvents.size();
  while (i > 0 && gEvents[i - 1].at > when) --i;
  gEvents.insert(gEvents.begin() + static_cast<long>(i), WorldEvent{when, act});
}

// Time passes, for the server and around it. What falls due on the way happens at its time: a
// watchdog that was not kicked restarts the server.
static void passTime(unsigned long ms) {
  const uint64_t target = gWorldMs + ms;
  for (;;) {
    uint64_t next = target;
    int what = 0;
    if (gWatchdog.running && gWatchdog.lastKick + gWatchdog.timeoutMs <= next) {
      next = gWatchdog.lastKick + gWatchdog.timeoutMs;
      what = 1;
    }
    if (!gEvents.empty() && gEvents.front().at <= next) {
      next = gEvents.front().at > gWorldMs ? gEvents.front().at : gWorldMs;
      what = 2;
    }
    if (gStack.phyUpAt <= next) {
      next = gStack.phyUpAt;
      what = 3;
    }
    if (gStack.leaseAt <= next) {
      next = gStack.leaseAt;
      what = 4;
    }
    hostMillis += static_cast<uint32_t>(next - gWorldMs);
    gWorldMs = next;
    if (gWatchdog.running) {
      const unsigned long gap = static_cast<unsigned long>(gWorldMs - gWatchdog.lastKick);
      if (gap > gWatchdog.longestGap) gWatchdog.longestGap = gap;
      if (gap > gLongestGapOfAll) gLongestGapOfAll = gap;
    }
    if (what == 0) return;
    if (what == 1) throw ServerReset{ServerReset::WATCHDOG};
    if (what == 2) {
      const std::function<void()> act = gEvents.front().act;
      gEvents.erase(gEvents.begin());
      act();
    } else if (what == 3) {
      stackLinkUp();
    } else {
      stackLease();
    }
  }
}

enum EthernetLinkStatus { Unknown, LinkON, LinkOFF };
enum EthernetHardwareStatus { EthernetNoHardware, EthernetMbed = 6 };

// The Ethernet library's begin() in its two forms, with the core's own default for the wait.
class HostEthernet {
 public:
  int begin(uint8_t *mac = nullptr, unsigned long timeout = 60000, unsigned long responseTimeout = 4000) {
    if (mac != nullptr) ++gAddressesHandedOver;
    (void)responseTimeout;
    return beginIn(true, timeout);
  }
  int begin(uint8_t *mac, IPAddress ip, IPAddress dns, IPAddress gateway, IPAddress subnet,
            unsigned long timeout = 60000, unsigned long responseTimeout = 4000) {
    if (mac != nullptr) ++gAddressesHandedOver;
    (void)dns;
    (void)gateway;
    (void)subnet;
    (void)responseTimeout;
    staticAddress = ip;
    return beginIn(false, timeout);
  }
  void end() {
    if (!gStack.made || gStack.connected == Stack::DISCONNECTED) return;
    if (gStack.dhcpStarted) {
      gStack.dhcpStarted = false;
      gStack.dhcpWaits = false;
    }
    gStack.leaseAt = NEVER;
    gStack.leased = false;
    gStack.netifUp = false;
    gStack.addressNow = false;
    gStack.hadAddress = false;
    gStack.connected = Stack::DISCONNECTED;
  }
  EthernetLinkStatus linkStatus() {
    ++gLinkAsks;
    return status();
  }
  EthernetHardwareStatus hardwareStatus() { return EthernetMbed; }
  // The hardware address as text, which is how the stack tells it.
  String macAddress() { return gStack.made ? String("a8:61:0a:50:0b:07") : String("ff:ff:ff:ff:ff:ff"); }
  // Its bytes, which the library reads out of that text: leftovers where there is none.
  void MACAddress(uint8_t *mac) {
    static const uint8_t hardware[6] = {0xA8, 0x61, 0x0A, 0x50, 0x0B, 0x07};
    if (!gStack.made) {
      ++gEarlyAddressReads;
      std::memset(mac, 0x30, 6);
      return;
    }
    std::memcpy(mac, hardware, 6);
  }
  // The address is told while the interface is up and holds one.
  IPAddress localIP() {
    if (!hasAddress()) return IPAddress();
    return gStack.leased ? IPAddress(192, 168, 7, 117) : staticAddress;
  }
  IPAddress gatewayIP() {
    if (!hasAddress()) return IPAddress();
    return gStack.leased ? IPAddress(192, 168, 7, 1) : IPAddress(192, 168, 1, 1);
  }
  IPAddress subnetMask() { return hasAddress() ? IPAddress(255, 255, 255, 0) : IPAddress(); }

 private:
  IPAddress staticAddress;

  static bool hasAddress() { return gStack.netifUp && gStack.addressNow; }
  static EthernetLinkStatus status() { return gStack.connected == Stack::GLOBAL_UP ? LinkON : LinkOFF; }

  int beginIn(bool dhcp, unsigned long timeout) {
    gBegins.push_back(BeginCall{gWorldMs, !dhcp, timeout});
    ++gBeginsThisStart;
    if (!gStack.made) {
      passTime(gWorld.hardwareStartMs);
      if (gWorld.startFails > 0) {
        --gWorld.startFails;
      } else {
        gStack.made = true;
        if (gWorld.cable && !gWorld.phyStuck) gStack.phyUpAt = gWorldMs + gWorld.linkAfterMs;
      }
    } else if (gWorld.beginTakesMs != 0) {
      passTime(gWorld.beginTakesMs);
    }
    if (gStack.made && gStack.connected == Stack::DISCONNECTED) {
      gStack.connected = Stack::CONNECTING;
      gStack.dhcpMode = dhcp;
      if (dhcp) gStack.dhcpWaits = true;
      if (!dhcp) gStack.addressNow = true;  // the static address goes on the interface at once
      if (gStack.phyUp) {
        gStack.phyUp = false;
        stackLinkUp();
      }
    }
    const uint32_t start = hostMillis;
    while (static_cast<uint32_t>(hostMillis - start) < timeout && status() != LinkON) {
      passTime(10);
    }
    return status() == LinkON ? 1 : 0;
  }
};
static HostEthernet Ethernet;

// ---- The rest of what the lifted code uses ----
struct HostWebServer {
  bool listening = false;
  int begins = 0;
  int ends = 0;
  int leaks = 0;  // a begin() on a listener that was not ended leaves its LISTEN PCB behind
  void begin() {
    if (listening) ++leaks;
    listening = true;
    ++begins;
  }
  void end() {
    listening = false;
    ++ends;
  }
};
static HostWebServer gWebServer;

struct HostConfig {
  bool useStaticIp = false;
};
static HostConfig gConfig;

static IPAddress gStaticIp(192, 168, 1, 200);
static IPAddress gStaticGateway(192, 168, 1, 1);
static IPAddress gStaticSubnet(255, 255, 255, 0);
static IPAddress gStaticDns(8, 8, 8, 8);

static std::vector<std::string> gLog;
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  gLog.push_back(std::string(level) + "/" + source + ": " + message);
}

[[noreturn]] static void NVIC_SystemReset() { throw ServerReset{ServerReset::SOFT}; }

// The STM32's RTC backup registers: they keep their values through a reset.
struct RTC_TypeDef {
  int unused;
};
static RTC_TypeDef gRtc;
#define RTC (&gRtc)
struct RTC_HandleTypeDef {
  RTC_TypeDef *Instance;
  int Lock;
};
#define RTC_BKP_DR20 20u
static uint32_t gBackup[32];
static bool gBackupOpen = false;  // the write protection is off (PWR_CR1's DBP bit)
static int gBackupWrites = 0;
static int gBackupReads = 0;
static int gBackupBadHandles = 0;
// (inline: where the sketch stops calling one of these, a check fails, not the build)
static inline void HAL_PWR_EnableBkUpAccess() { gBackupOpen = true; }
static inline uint32_t HAL_RTCEx_BKUPRead(RTC_HandleTypeDef *hrtc, uint32_t backupRegister) {
  if (hrtc->Instance != RTC) ++gBackupBadHandles;
  ++gBackupReads;
  return gBackup[backupRegister];
}
// A write takes only while the protection is off, as on the STM32.
static inline void HAL_RTCEx_BKUPWrite(RTC_HandleTypeDef *hrtc, uint32_t backupRegister, uint32_t data) {
  if (hrtc->Instance != RTC) ++gBackupBadHandles;
  ++gBackupWrites;
  if (gWorld.markKeeps && gBackupOpen) gBackup[backupRegister] = data;
}

// The sketch's code, with the Opta's 32-bit "long": it has 64 bits on a PC, where a comparison of
// times of millis() that is wrong on the server could pass. (No header is included below this.)
#define long int
#include <ethernet_link_lifted.inc>
#undef long

// The viewer's network address, out of the viewer's sketch: its start and its look with every pass
// of loop(). Its settings are the sketch's as far as these read them, and its safeSleep() is time
// that passes.
namespace viewer {

struct Settings {
  bool useStaticIp = false;
  uint8_t staticIp[4] = {192, 168, 1, 15};
  uint8_t staticGateway[4] = {192, 168, 1, 1};
  uint8_t staticSubnet[4] = {255, 255, 255, 0};
  uint8_t staticDns[4] = {8, 8, 8, 8};
};
static Settings gConfig;
static bool gEthernetStarted = false;
static void safeSleep(unsigned long ms) { passTime(ms); }
enum EthernetAddress : uint8_t { ETH_FROM_ROUTER, ETH_FALLBACK, ETH_FIXED };  // as in the sketch

#define long int
#include <ethernet_link_viewer_lifted.inc>
#undef long

// What a reset leaves of the lifted variables. One that joins the Makefile's list joins this.
static void startRam() {
  gEthernetAddress = ETH_FROM_ROUTER;
  gEthernetAskedMs = 0;
  gRouterPatienceMs = ETH_ROUTER_PATIENCE_MS;
  gRouterRetryMs = ETH_ROUTER_RETRY_MS;
  gHardwareRetryMs = ETH_HARDWARE_RETRY_MS;
  gLastEthernetLookMs = 0;
  gEthernetTold = false;
  gEthernetStarted = false;
}

}  // namespace viewer

// ---- The server ----
// What a reset leaves of the lifted variables: their values in the sketch. One that joins the
// Makefile's list joins this.
static void startRam() {
  gLastLinkCheckMillis = 0;
  gLastLinkState = false;
  gLinkDownSinceMs = 0;
  gEthRecoverAttempts = 0;
  gEverLinkedThisBoot = false;
  gLastEthRecoverMs = 0;
  gEthRestartMarkTaken = false;
  gEthRestartsBefore = 0;
  gNoLinkRestartSettled = false;
}

struct Start {
  bool reset = false;        // it ended in a restart (not at the end of the time given)
  ServerReset::Kind kind = ServerReset::SOFT;
  uint64_t at = 0;           // the test's time when it began
  uint64_t ethernetMs = 0;   // what initializeEthernet() took in setup()
  uint64_t ranMs = 0;        // from its begin to its end
  int begins = 0;            // its calls of Ethernet.begin()
  int linkLost = 0;          // its "Network link lost!" lines
};
static std::vector<Start> gStarts;
static bool gInLoop = false;         // the server is in loop(): the next piece goes on with this start
static size_t gLostBeforeStart = 0;  // "Network link lost!" lines printed before this start
static int gMarkLeftSet = 0;         // passes of loop() that left the mark in its register
static uint64_t gLongestWatchMs = 0; // the longest that the link's watch held a pass of loop()
static unsigned long gSetupBeforeMs = 4000;  // setup() before the network: storage, the Notecard
static std::function<unsigned long()> gPassMs = [] { return 100UL; };  // what a pass of loop() takes

static size_t countOf(const std::string &text, const char *part) {
  size_t count = 0;
  const size_t length = std::strlen(part);
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + length)) ++count;
  return count;
}

// The server runs to its restart or to the time given. Where it is in no start (at a case's
// beginning, after a restart) one begins: setup() as far as the network goes
// (initializeEthernet(), the listener, the watchdog's start). Then passes of loop(), each with
// the kick at its start and the link's watch.
static void runPiece(uint64_t until) {
  if (!gInLoop) {
    hostMillis = 0;
    gStack = Stack();
    gWatchdog = Watchdog();
    gWebServer = HostWebServer();
    gBackupOpen = gWorld.backupOpenAtStart;
    gBeginsThisStart = 0;
    startRam();
    Start begun;
    begun.at = gWorldMs;
    gStarts.push_back(begun);
    gLostBeforeStart = countOf(Serial.printed, "Network link lost!");
  }
  Start &start = gStarts.back();
  try {
    if (!gInLoop) {
      passTime(gSetupBeforeMs);
      const uint64_t before = gWorldMs;
      initializeEthernet();
      start.ethernetMs = gWorldMs - before;
      gWebServer.begin();
      mbedWatchdog.start(static_cast<uint32_t>(WATCHDOG_MS));
      gInLoop = true;
    }
    while (gWorldMs < until) {
      mbedWatchdog.kick();
      const uint64_t before = gWorldMs;
      serviceEthernetLink(millis());
      if (gWorldMs - before > gLongestWatchMs) gLongestWatchMs = gWorldMs - before;
      if (gBackup[RTC_BKP_DR20] != 0) ++gMarkLeftSet;
      passTime(gPassMs());
    }
  } catch (const ServerReset &reset) {
    start.reset = true;
    start.kind = reset.kind;
    gInLoop = false;
    // The sketch's restart and the watchdog's start the PHY anew: a stuck one comes right, once
    // it has been through as many restarts as the test has set. One from outside leaves the PHY
    // as the test has set it (a USB flash often leaves it bringing no link up).
    if (reset.kind != ServerReset::OUTSIDE && gWorld.phyStuck) {
      if (gWorld.stuckRestarts > 0) {
        --gWorld.stuckRestarts;
      } else {
        gWorld.phyStuck = false;
      }
    }
  }
  start.ranMs = gWorldMs - start.at;
  start.begins = gBeginsThisStart;
  start.linkLost = static_cast<int>(countOf(Serial.printed, "Network link lost!") - gLostBeforeStart);
}

// The server, start after start, until the time given. A further call goes on with the start
// the server is in.
static void runUntil(uint64_t until) {
  do {
    runPiece(until);
  } while (gWorldMs < until);
}

// The server is restarted from outside, now: a reset by hand or a power cycle, or a USB flash,
// which often leaves the PHY bringing no link up for the start after it (and through as many of
// the server's own restarts as stuckRestarts says).
static void restartFromOutside(bool phyStuck, int stuckRestarts = 0) {
  if (!gInLoop) return;
  gInLoop = false;
  gWorld.phyStuck = phyStuck;
  gWorld.stuckRestarts = stuckRestarts;
  Start &start = gStarts.back();
  start.reset = true;
  start.kind = ServerReset::OUTSIDE;
}

static int resets(ServerReset::Kind kind) {
  int count = 0;
  for (const Start &start : gStarts) {
    if (start.reset && start.kind == kind) ++count;
  }
  return count;
}

static bool logged(const std::string &line) {
  for (const std::string &entry : gLog) {
    if (entry == line) return true;
  }
  return false;
}

static size_t countOf(const std::string &text, const std::string &part) { return countOf(text, part.c_str()); }

// The restarts for a link that never came up, and what the server says of them (on the serial
// port and in its log, the same words): the restart, with its number; the link that is up after
// it; and the rest after the last.
static const int RESTARTS = ETH_NO_LINK_RESTARTS;

static std::string ofAll(int number) { return std::to_string(number) + " of " + std::to_string(RESTARTS); }
static std::string restartLine(int number) {
  return "Ethernet has not come up since the start - restart " + ofAll(number) + " to start it anew";
}
static std::string upLine(int number) { return "Ethernet link up after restart " + ofAll(number) + " for it"; }
static std::string restLine() {
  return "Ethernet still down after restart " + ofAll(RESTARTS) + " for it - staying up without it";
}

static const uint64_t SECOND = 1000;
static const uint64_t MINUTE = 60 * SECOND;
static const uint64_t HOUR = 60 * MINUTE;
static const uint64_t DAY = 24 * HOUR;

static void reset(const char *name) {
  gCase = name;
  gInLoop = false;
  gMarkLeftSet = 0;
  gLongestWatchMs = 0;
  gWorldMs = 0;
  hostMillis = 0;
  gWorld = World();
  gStack = Stack();
  gWatchdog = Watchdog();
  gLongestGapOfAll = 0;
  gEvents.clear();
  gBegins.clear();
  gLinkAsks = 0;
  gAddressesHandedOver = 0;
  gEarlyAddressReads = 0;
  gStarts.clear();
  gLog.clear();
  gConfig = HostConfig();
  viewer::gConfig = viewer::Settings();
  viewer::startRam();
  gWebServer = HostWebServer();
  Serial.printed.clear();
  Serial.flushes = 0;
  for (uint32_t i = 0; i < 32; ++i) gBackup[i] = 0xB0000000u + i;  // what else lives there
  gBackup[RTC_BKP_DR20] = 0;
  gBackupOpen = false;
  gBackupWrites = 0;
  gBackupReads = 0;
  gBackupBadHandles = 0;
  gSetupBeforeMs = 4000;
  gPassMs = [] { return 100UL; };
  startRam();
}

// What holds of the hardware address at the end of every case that runs a start, the server's or
// the viewer's: no begin() was handed an address (the Opta's driver takes none, so an address in
// a sketch is one that the network never has), and the address's bytes were not asked for with
// no interface there (they are leftovers then).
static void checkTheAddressRules() {
  CHECK_EQ(gAddressesHandedOver, 0);
  CHECK_EQ(gEarlyAddressReads, 0);
}

// What holds at the end of every case that runs the server: the rules of the hardware address,
// the library was never left to wait by itself (its wait kicks no watchdog), the watchdog never
// restarted the server, the link's watch held no pass of loop() for longer than a call of begin()
// takes (a start of the interface's hardware at the most, and no time at all in these cases
// where setup() had made the interface), each listener was ended before the next was begun, and
// of the backup registers only the mark's was written. And of the mark's register, but for a
// case that puts a value of its own there: it holds nothing or a mark with a restart's number,
// and no pass of loop() left the mark in it (it is there from a restart to the Ethernet's start
// of the start after it).
static void checkTheRules(bool theMarksRegisterToo = true) {
  checkTheAddressRules();
  size_t waited = 0;
  for (const BeginCall &call : gBegins) {
    if (call.waitMs != 0) ++waited;
  }
  CHECK_EQ(waited, 0);
  CHECK_EQ(resets(ServerReset::WATCHDOG), 0);
  CHECK(gLongestGapOfAll < WATCHDOG_MS);
  CHECK(gLongestWatchMs <= gWorld.hardwareStartMs + gWorld.beginTakesMs);
  CHECK_EQ(gWebServer.leaks, 0);
  CHECK_EQ(gBackupBadHandles, 0);
  for (uint32_t i = 0; i < 32; ++i) {
    if (i != RTC_BKP_DR20) CHECK_EQ(gBackup[i], 0xB0000000u + i);
  }
  if (!theMarksRegisterToo) return;
  const uint32_t held = gBackup[RTC_BKP_DR20];
  const uint32_t heldNumber = held & 0xFFu;
  CHECK(held == 0 || (held - heldNumber == ETH_RESTART_MARK_VALUE && heldNumber >= 1 &&
                      heldNumber <= static_cast<uint32_t>(RESTARTS)));
  CHECK_EQ(gMarkLeftSet, 0);
}

// What setup() takes with no link: the hardware's start in the first call, the tries in the mode
// set with 1.5 s between them, and the fallback's try.
static uint64_t setupWithNoLinkMs() {
  return gWorld.hardwareStartMs + ETH_START_ATTEMPTS * static_cast<uint64_t>(ETH_BEGIN_WAIT_MS) +
         (ETH_START_ATTEMPTS - 1) * 1500ULL + ETH_BEGIN_WAIT_MS;
}

// A start with the network there: one call, up in seconds, nothing else done.
static void testStartWithTheNetwork() {
  reset("start with the network");
  runUntil(10 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 1);
  CHECK(!gBegins[0].staticMode);
  // The hardware's start, the link and the lease: the wait sees the interface up within a tenth
  // of a second.
  CHECK(gStarts[0].ethernetMs >= gWorld.hardwareStartMs + gWorld.linkAfterMs + gWorld.leaseAfterMs);
  CHECK(gStarts[0].ethernetMs < gWorld.hardwareStartMs + gWorld.linkAfterMs + gWorld.leaseAfterMs + 100);
  CHECK(Serial.printed.find("Initializing Ethernet... ok\nUsing MAC: A8:61:0A:50:0B:07\n"
                            "IP Address: 192.168.7.117\nGateway: 192.168.7.1\nSubnet: 255.255.255.0\n") == 0);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, "recovery attempt"), 0);
  CHECK_EQ(gWebServer.begins, 1);
  CHECK_EQ(gWebServer.ends, 0);
  CHECK_EQ(gBackupWrites, 0);
  CHECK_EQ(gBackupReads, 1);  // the mark is looked for once in a start, not at every pass
  CHECK(gLog.empty());
  CHECK_EQ(gWatchdog.longestGap, 100);
  CHECK_EQ(gLongestWatchMs, 0);
  // The link's look is taken every 5 s, not at every pass: under 200 in 10 minutes, the start's
  // own included.
  CHECK(gLinkAsks < 200);
  checkTheRules();
}

// A start with the cable out, and out for a week: what restarted the server every six minutes.
// setup() takes 82 s for the network, not 5 minutes. loop() asks the stack again four times and
// is never held. After 5 minutes the server restarts, with the mark set and the restart's number
// in it. The start after it takes the mark as it starts its Ethernet and does the same with the
// next number: six restarts, 5 minutes apart. The seventh start stays up, so the server has come
// to rest half an hour after its first start. When the cable is back the stack brings the
// interface up with no further call.
static void testStartWithTheCableOut() {
  reset("start with the cable out");
  gWorld.cable = false;
  runUntil(7 * DAY);
  CHECK_EQ(RESTARTS, 6);
  CHECK_EQ(gStarts.size(), 7);
  if (gStarts.size() != 7) return;
  CHECK_EQ(gStarts[0].ethernetMs, setupWithNoLinkMs());
  CHECK_EQ(gStarts[0].ethernetMs, 81800);
  CHECK(Serial.printed.find(
            "Initializing Ethernet... attempt 1 failed, retrying... attempt 2 failed, retrying..."
            " attempt 3 failed, retrying... attempt 4 failed\n"
            " FAILED - Could not configure Ethernet via DHCP!\n"
            "DHCP failed after retries. Falling back to static IP: 192.168.1.200\n"
            " FAILED - Could not configure Ethernet (even with fallback)!\n"
            "ERROR: DHCP and static IP fallback both failed. Check network cable and DHCP server.\n") == 0);
  size_t lineAt = 0;
  for (int i = 0; i < RESTARTS; ++i) {
    // Each start: four tries by DHCP and the fallback's in setup(), four asks in loop().
    CHECK_EQ(gStarts[i].begins, ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS);
    CHECK(gStarts[i].reset && gStarts[i].kind == ServerReset::SOFT);
    // It restarts at the first pass 5 minutes after its start.
    CHECK(gStarts[i].ranMs >= ETH_NO_LINK_RESTART_MS);
    CHECK(gStarts[i].ranMs < ETH_NO_LINK_RESTART_MS + 100);
    // Its line and its log entry carry the restart's number: each once, in their order.
    const std::string line = restartLine(i + 1);
    CHECK_EQ(countOf(Serial.printed, line + "\n"), 1);
    CHECK(logged("warn/network: " + line));
    const size_t found = Serial.printed.find(line, lineAt);
    CHECK(found != std::string::npos);
    if (found != std::string::npos) lineAt = found + 1;
  }
  for (size_t i = 0; i < gBegins.size(); ++i) {
    // The fallback's call is the one with the static settings, in each start.
    CHECK_EQ(gBegins[i].staticMode, i % (ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS) == ETH_START_ATTEMPTS);
  }
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - restart 1 of 6 to start it anew\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - restart 6 of 6 to start it anew\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "to start it anew\n"), 6);
  CHECK(Serial.flushes >= 6);
  // At rest half an hour after the first start: six starts of 5 minutes each.
  CHECK_EQ(gStarts[6].at, 30 * MINUTE);
  // The seventh start finds the last restart's mark, takes it out of its register and stays up.
  CHECK(!gStarts[6].reset);
  CHECK_EQ(gStarts[6].begins, ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  CHECK_EQ(gBackupWrites, 2 * 6);  // set and taken out, six times
  CHECK_EQ(gBackupReads, 7 + 6);   // looked for by each start, and read back each time it was set
  CHECK(logged("warn/network: Ethernet still down after restart 6 of 6 for it - staying up without it"));
  CHECK_EQ(countOf(Serial.printed, "Ethernet still down after restart 6 of 6 for it - staying up without it\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "recovery attempt"), 7 * ETH_RECOVER_MAX_ATTEMPTS);
  CHECK_EQ(countOf(Serial.printed, "the network stack goes on waiting for the link"), 7);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 0);
  CHECK_EQ(gWebServer.begins, 1);
  CHECK_EQ(gWebServer.ends, 0);

  // The cable is back: no call is needed, and none is made.
  const size_t beginsBefore = gBegins.size();
  at(7 * DAY + 10 * SECOND, [] { setCable(true); });
  runUntil(7 * DAY + 5 * MINUTE);
  CHECK_EQ(gStarts.size(), 7);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(gBegins.size(), beginsBefore);
  CHECK_EQ(countOf(Serial.printed, "Network link established!\nLocal IP Address: 192.168.7.117\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart 6 of 6 for it\n"), 1);
  CHECK(logged("info/network: Ethernet link up after restart 6 of 6 for it"));
  CHECK_EQ(gBackupWrites, 2 * 6);
  // The stack was asked again while the link was down: the listener is started afresh, once.
  CHECK_EQ(gWebServer.ends, 1);
  CHECK_EQ(gWebServer.begins, 2);
  CHECK(gWebServer.listening);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK_EQ(gLongestWatchMs, 0);  // setup() made the interface: no ask in loop() took any time

  // A link that drops and comes back later in the same start is not told as a restart's again.
  at(8 * DAY, [] { setCable(false); });
  at(8 * DAY + 15 * SECOND, [] { setCable(true); });
  runUntil(8 * DAY + 5 * MINUTE);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 2);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart"), 1);
  CHECK_EQ(gStarts.size(), 7);
  checkTheRules();
}

// The network comes back just before the five minutes are over: the interface is up at the pass
// that would restart the server, and the link's own look, every 5 s, has not seen it yet. No
// restart: the rule asks the interface itself.
static void testTheLinkComesUpJustInTime() {
  reset("the link comes up just in time");
  gWorld.cable = false;
  gSetupBeforeMs = 3000;  // the looks of loop() fall on 84.8 s and every 5.1 s after it: 299.0, 304.1
  const uint64_t upAt = 299500;
  at(upAt - gWorld.linkAfterMs - gWorld.leaseAfterMs, [] { setCable(true); });
  runUntil(10 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBackupWrites, 0);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  // The look that saw it came after the five minutes.
  CHECK(Serial.printed.find("Network link established!") != std::string::npos);
  checkTheRules();

  // A second later it would have been too late: the restart, and the network is there at once.
  reset("the link comes up just too late");
  gWorld.cable = false;
  gSetupBeforeMs = 3000;
  at(300500 - gWorld.linkAfterMs - gWorld.leaseAfterMs, [] { setCable(true); });
  runUntil(10 * MINUTE);
  CHECK_EQ(gStarts.size(), 2);
  CHECK_EQ(resets(ServerReset::SOFT), 1);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(gStarts.back().begins, 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart 1 of 6 for it\n"), 1);
  checkTheRules();
}

// A setup() that takes longer than the five minutes (a slow Notecard, say), with no link: each
// restart comes at the first pass of loop(), and the start after the last of them, as slow, stays
// up from its first pass on. With the network there the first pass sees the link, and nothing is
// restarted.
static void testASlowSetup() {
  reset("a slow setup, cable out");
  gWorld.cable = false;
  gSetupBeforeMs = 6 * MINUTE;
  runUntil(HOUR);
  CHECK_EQ(gStarts.size(), 7);
  if (gStarts.size() != 7) return;
  for (int i = 0; i < RESTARTS; ++i) {
    CHECK(gStarts[i].reset && gStarts[i].kind == ServerReset::SOFT);
    CHECK_EQ(gStarts[i].ranMs, 6 * MINUTE + setupWithNoLinkMs());  // at the first pass
    CHECK_EQ(gStarts[i].begins, ETH_START_ATTEMPTS + 1);           // setup()'s alone
  }
  CHECK(!gStarts[6].reset);
  CHECK_EQ(countOf(Serial.printed, restLine() + "\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
  checkTheRules();

  reset("a slow setup, with the network");
  gSetupBeforeMs = 6 * MINUTE;
  runUntil(HOUR);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBackupWrites, 0);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  checkTheRules();
}

// The first start after a USB flash, with the PHY bringing no link up until the server restarts:
// the restart after 5 minutes brings the network back, the mark is cleared, and nothing follows.
static void testFirstStartAfterAUsbFlash() {
  reset("first start after a USB flash");
  gWorld.phyStuck = true;
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 2);
  if (gStarts.size() != 2) return;
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  CHECK(gStarts[0].ranMs >= ETH_NO_LINK_RESTART_MS && gStarts[0].ranMs < ETH_NO_LINK_RESTART_MS + 100);
  CHECK(!gStarts[1].reset);
  CHECK_EQ(gStarts[1].begins, 1);
  CHECK(gStarts[1].ethernetMs < 7 * SECOND);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart 1 of 6 for it\n"), 1);
  CHECK(logged("info/network: Ethernet link up after restart 1 of 6 for it"));
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  CHECK_EQ(gBackupWrites, 2);  // set, taken out
  // Setup's listener is good: the link came up in setup(), nothing was asked again.
  CHECK_EQ(gWebServer.begins, 1);
  CHECK_EQ(gWebServer.ends, 0);
  checkTheRules();

  // A restart is one more try at the link, not a sure cure: here the PHY stays stuck through one
  // restart, two, up to five. The server goes on restarting, 5 minutes apart. The restart that
  // brings the link back is the last one, and its number is told with the link.
  for (int stuck = 1; stuck < RESTARTS; ++stuck) {
    reset("a PHY that stays stuck through restarts");
    gWorld.phyStuck = true;
    gWorld.stuckRestarts = stuck;
    runUntil(DAY);
    const size_t starts = static_cast<size_t>(stuck) + 2;
    CHECK_EQ(gStarts.size(), starts);
    if (gStarts.size() != starts) return;
    CHECK_EQ(resets(ServerReset::SOFT), stuck + 1);
    for (int i = 0; i <= stuck; ++i) {
      CHECK(gStarts[i].reset && gStarts[i].kind == ServerReset::SOFT);
      CHECK(gStarts[i].ranMs >= ETH_NO_LINK_RESTART_MS && gStarts[i].ranMs < ETH_NO_LINK_RESTART_MS + 100);
      CHECK_EQ(countOf(Serial.printed, restartLine(i + 1) + "\n"), 1);
    }
    CHECK(!gStarts.back().reset);
    CHECK_EQ(gStarts.back().begins, 1);
    CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
    CHECK_EQ(countOf(Serial.printed, upLine(stuck + 1) + "\n"), 1);
    CHECK(logged("info/network: " + upLine(stuck + 1)));
    CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart"), 1);
    CHECK_EQ(countOf(Serial.printed, "to start it anew\n"), stuck + 1);
    CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 0);
    CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
    CHECK_EQ(gBackupWrites, 2 * (stuck + 1));
    checkTheRules();
  }

  // A PHY that no restart brings back (the June review saw one that about four flashes in a row
  // did not): six restarts, and the server comes to rest without the network. A power cycle
  // starts the PHY anew: that start has its link at once, and it is no restart's.
  reset("a PHY that no restart brings back");
  gWorld.phyStuck = true;
  gWorld.stuckRestarts = 1000;
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 7);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 0);
  CHECK_EQ(countOf(Serial.printed, "Ethernet still down after restart 6 of 6 for it - staying up without it\n"), 1);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  restartFromOutside(false);
  runUntil(DAY + HOUR);
  CHECK_EQ(gStarts.size(), 8);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(gStarts.back().begins, 1);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart"), 0);
  CHECK_EQ(gBackupWrites, 2 * 6);
  checkTheRules();
}

// The cable is pulled while the server runs, for three days. The link worked since the start, so
// after four asks the server resets (as since v1.9.22). The starts after that never have a link:
// six restarts, 5 minutes apart, with the mark, and the eighth start stays up.
static void testCablePulledWhileRunning() {
  reset("cable pulled while running");
  at(10 * MINUTE, [] { setCable(false); });
  runUntil(3 * DAY);
  CHECK_EQ(gStarts.size(), 8);
  if (gStarts.size() != 8) return;
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  // Seen down within 5 s, asked again after 20 s and then every 30 s, reset at the fourth ask.
  const uint64_t firstEnd = gStarts[0].at + gStarts[0].ranMs;
  CHECK(firstEnd > 10 * MINUTE + ETH_RELINK_GRACE_MS + 3 * ETH_RECOVER_INTERVAL_MS);
  CHECK(firstEnd < 10 * MINUTE + 5 * SECOND + ETH_RELINK_GRACE_MS + 3 * ETH_RECOVER_INTERVAL_MS + SECOND);
  CHECK_EQ(gStarts[0].begins, 1 + ETH_RECOVER_MAX_ATTEMPTS);
  CHECK_EQ(gStarts[0].linkLost, 1);
  CHECK(logged("warn/network: Ethernet recovery exhausted; soft reset"));
  for (int i = 1; i <= RESTARTS; ++i) {
    CHECK(gStarts[i].reset && gStarts[i].kind == ServerReset::SOFT);
    CHECK(gStarts[i].ranMs >= ETH_NO_LINK_RESTART_MS && gStarts[i].ranMs < ETH_NO_LINK_RESTART_MS + 100);
    CHECK_EQ(countOf(Serial.printed, restartLine(i) + "\n"), 1);
  }
  CHECK(!gStarts[7].reset);
  // At rest 32 minutes after the pull: 2 to the reset, and six starts of 5.
  CHECK(gStarts[7].at > 10 * MINUTE + 31 * MINUTE && gStarts[7].at < 10 * MINUTE + 33 * MINUTE);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  CHECK_EQ(resets(ServerReset::SOFT), 7);
  CHECK_EQ(countOf(Serial.printed, "Ethernet recovery exhausted - soft reset to re-init the PHY stack\n"), 1);
  // "goes on waiting" is said after the last ask where the server does go on: by the seven starts
  // that never had a link, and not by the first, whose last ask the reset followed.
  CHECK_EQ(countOf(Serial.printed, "Ethernet still down - the network stack goes on waiting for the link\n"), 7);
  CHECK_EQ(countOf(Serial.printed.substr(0, Serial.printed.find("Ethernet recovery exhausted")),
                   "the network stack goes on waiting for the link"), 0);

  at(3 * DAY + MINUTE, [] { setCable(true); });
  runUntil(3 * DAY + 10 * MINUTE);
  CHECK_EQ(gStarts.size(), 8);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 2);
  CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart 6 of 6 for it\n"), 1);
  CHECK(gWebServer.listening);

  // The link is the eighth start's own now. Pulled again, it is reset for as at first, and the
  // count begins anew: seven more restarts, and the server stays up.
  at(4 * DAY, [] { setCable(false); });
  runUntil(6 * DAY);
  CHECK_EQ(gStarts.size(), 15);
  CHECK_EQ(resets(ServerReset::SOFT), 14);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 2);
  CHECK_EQ(countOf(Serial.printed, restartLine(1) + "\n"), 2);
  CHECK_EQ(countOf(Serial.printed, restartLine(6) + "\n"), 2);
  checkTheRules();
}

// The cable is out for 15 s: shorter than the grace time, so nothing is asked and the listener
// stays. Out for 70 s: the stack is asked twice, the link comes back by itself, and the listener
// is started afresh. No restart either time.
static void testCableOutBriefly() {
  reset("cable out for 15 s");
  at(10 * MINUTE, [] { setCable(false); });
  at(10 * MINUTE + 15 * SECOND, [] { setCable(true); });
  runUntil(20 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 1);
  CHECK_EQ(countOf(Serial.printed, "WARNING: Network link lost!\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 2);
  CHECK_EQ(gWebServer.begins, 1);
  CHECK_EQ(gWebServer.ends, 0);
  CHECK_EQ(gBackupWrites, 0);
  checkTheRules();

  reset("cable out for 70 s");
  at(10 * MINUTE, [] { setCable(false); });
  at(10 * MINUTE + 70 * SECOND, [] { setCable(true); });
  runUntil(20 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 1 + 2);
  // The first ask 20 s and some after the look that saw the drop, the second 30 s after it.
  CHECK_EQ(countOf(Serial.printed, "Ethernet down 20s - recovery attempt 1\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet down 50s - recovery attempt 2\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "recovery attempt"), 2);
  CHECK(logged("warn/network: Ethernet link down; asking the network stack again"));
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 2);
  CHECK_EQ(gWebServer.ends, 1);
  CHECK_EQ(gWebServer.begins, 2);
  CHECK(gWebServer.listening);
  CHECK_EQ(gBackupWrites, 0);
  checkTheRules();

  // A second time down in the same start is asked about anew, four times at most.
  reset("two times down in one start");
  at(10 * MINUTE, [] { setCable(false); });
  at(10 * MINUTE + 70 * SECOND, [] { setCable(true); });
  at(30 * MINUTE, [] { setCable(false); });
  at(30 * MINUTE + 100 * SECOND, [] { setCable(true); });
  runUntil(40 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 1 + 2 + 3);
  CHECK_EQ(countOf(Serial.printed, "s - recovery attempt 1\n"), 2);
  CHECK_EQ(countOf(Serial.printed, "s - recovery attempt 3\n"), 1);
  CHECK_EQ(gWebServer.ends, 2);
  CHECK_EQ(gWebServer.begins, 3);
  checkTheRules();
}

// The link comes back while the sketch is in its last ask (a call of begin() takes a little
// time): the ask's answer is "up", so the server is not reset for a link that it has, and does
// not say that the link is still down.
static void testTheLinkComesUpInTheLastAsk() {
  // Where the last ask falls: the same run with the cable left out.
  reset("the last ask, cable left out");
  gWorld.beginTakesMs = 20;
  at(10 * MINUTE, [] { setCable(false); });
  runUntil(10 * MINUTE + 110 * SECOND);
  CHECK_EQ(gStarts.size(), 1);
  CHECK_EQ(gBegins.size(), 1 + 3);
  runUntil(13 * MINUTE);
  CHECK_EQ(gStarts.size(), 2);
  CHECK_EQ(gStarts[0].begins, 1 + ETH_RECOVER_MAX_ATTEMPTS);
  if (gStarts[0].begins != 1 + ETH_RECOVER_MAX_ATTEMPTS) return;
  const uint64_t lastAsk = gBegins[ETH_RECOVER_MAX_ATTEMPTS].at;
  // The reset follows the last ask in the same pass.
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  CHECK_EQ(gStarts[0].at + gStarts[0].ranMs, lastAsk + gWorld.beginTakesMs);

  reset("the link comes up in the last ask");
  gWorld.beginTakesMs = 20;
  at(10 * MINUTE, [] { setCable(false); });
  at(lastAsk + 10 - gWorld.linkAfterMs, [] { setCable(true); });  // the link is up 10 ms into the ask
  runUntil(20 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 1 + ETH_RECOVER_MAX_ATTEMPTS);
  CHECK_EQ(countOf(Serial.printed, "s - recovery attempt 4\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet recovery exhausted"), 0);
  CHECK_EQ(countOf(Serial.printed, "the network stack goes on waiting for the link"), 0);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 2);
  CHECK_EQ(gWebServer.ends, 1);
  CHECK_EQ(gWebServer.begins, 2);
  CHECK_EQ(gBackupWrites, 0);
  CHECK_EQ(gLongestWatchMs, gWorld.beginTakesMs);
  checkTheRules();
}

// The link is there and no DHCP server answers, at the start and for two days: to the sketch the
// same as a cable that is out. Six restarts, then the server stays up, and when the DHCP server
// is back the stack takes its lease with no call.
static void testDhcpServerAway() {
  reset("DHCP server away");
  gWorld.dhcpServer = false;
  runUntil(2 * DAY);
  CHECK_EQ(gStarts.size(), 7);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK(!gStarts.back().reset);
  const size_t beginsBefore = gBegins.size();
  at(2 * DAY + MINUTE, [] { setDhcpServer(true); });
  runUntil(2 * DAY + 5 * MINUTE);
  CHECK_EQ(gStarts.size(), 7);
  CHECK_EQ(gBegins.size(), beginsBefore);
  CHECK_EQ(countOf(Serial.printed, "Network link established!\nLocal IP Address: 192.168.7.117\n"), 1);
  CHECK(!gStarts.back().reset);
  checkTheRules();
}

// The mark speaks of one start. A server that restarted for its link six times and came to rest
// without one is flashed over USB days later, with the network back by then and the PHY bringing
// no link up after the flash: that start is a new one, restarts after 5 minutes as the first of
// six, and the network is there. (With a mark that stayed in its register for as long as the
// link was down, this server would have waited for a power cycle.)
static void testAFlashAfterTheServerCameToRest() {
  reset("a flash after the server came to rest");
  gWorld.cable = false;
  runUntil(2 * DAY);
  CHECK_EQ(gStarts.size(), 7);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  setCable(true);
  restartFromOutside(true);
  runUntil(3 * DAY);
  CHECK_EQ(gStarts.size(), 9);
  if (gStarts.size() != 9) return;
  CHECK(gStarts[6].reset && gStarts[6].kind == ServerReset::OUTSIDE);
  CHECK(gStarts[7].reset && gStarts[7].kind == ServerReset::SOFT);
  CHECK(gStarts[7].ranMs >= ETH_NO_LINK_RESTART_MS && gStarts[7].ranMs < ETH_NO_LINK_RESTART_MS + 100);
  CHECK(!gStarts[8].reset);
  CHECK_EQ(gStarts[8].begins, 1);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, restartLine(1) + "\n"), 2);
  CHECK_EQ(countOf(Serial.printed, restartLine(2) + "\n"), 1);
  CHECK_EQ(countOf(Serial.printed, upLine(1) + "\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
  checkTheRules();

  // A reset by hand two minutes into the start after the first restart, with the cable still out:
  // the mark was taken as that start started its Ethernet, so the start after the reset is a new
  // one as well, with six restarts of its own.
  reset("a reset by hand after the restart");
  gWorld.cable = false;
  runUntil(ETH_NO_LINK_RESTART_MS + 2 * MINUTE);
  CHECK_EQ(gStarts.size(), 2);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  restartFromOutside(false);
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 9);
  CHECK_EQ(resets(ServerReset::SOFT), 7);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(countOf(Serial.printed, restartLine(1) + "\n"), 2);
  CHECK_EQ(countOf(Serial.printed, restartLine(2) + "\n"), 1);
  CHECK_EQ(countOf(Serial.printed, restLine() + "\n"), 1);
  checkTheRules();

  // The same at the end of setup() of the start after the restart, before any pass of loop().
  reset("a reset by hand at the end of setup after the restart");
  gWorld.cable = false;
  runUntil(ETH_NO_LINK_RESTART_MS + 200);  // the second start's setup() is done, no pass yet
  CHECK_EQ(gStarts.size(), 2);
  CHECK_EQ(gStarts[0].ranMs, ETH_NO_LINK_RESTART_MS);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  restartFromOutside(false);
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 9);
  CHECK_EQ(resets(ServerReset::SOFT), 7);
  CHECK(!gStarts.back().reset);
  checkTheRules();

  // A USB flash while the start after the restart is still starting its Ethernet, with the
  // network back by then and the PHY bringing no link up after the flash. The mark was taken
  // when that start began with its Ethernet, so the start after the flash is a new one: it
  // restarts after 5 minutes, as the first of six, and the network is there. (With the mark taken
  // at the first pass of loop(), the flashed server would have found it and gone on from its
  // number, with a restart fewer to come.)
  reset("a flash during the Ethernet's start after the restart");
  gWorld.cable = false;
  at(ETH_NO_LINK_RESTART_MS + 30 * SECOND, [] {
    setCable(true);
    gWorld.phyStuck = true;
    throw ServerReset{ServerReset::OUTSIDE};
  });
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 4);
  if (gStarts.size() != 4) return;
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  CHECK(gStarts[1].reset && gStarts[1].kind == ServerReset::OUTSIDE);
  CHECK_EQ(gStarts[1].ranMs, 30 * SECOND);
  CHECK(gStarts[2].reset && gStarts[2].kind == ServerReset::SOFT);
  CHECK(gStarts[2].ranMs >= ETH_NO_LINK_RESTART_MS && gStarts[2].ranMs < ETH_NO_LINK_RESTART_MS + 100);
  CHECK(!gStarts[3].reset);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, restartLine(1) + "\n"), 2);
  CHECK_EQ(countOf(Serial.printed, upLine(1) + "\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 0);
  checkTheRules();

  // The one exception: a reset by hand in the first seconds of the start after the restart,
  // before its Ethernet is started. The mark is still in its register, and the start after the
  // reset takes it and goes on from its number: restarts 2 to 6, and the server stays up. Six
  // restarts by the sketch in all, not seven.
  reset("a reset by hand before the Ethernet's start after the restart");
  gWorld.cable = false;
  at(ETH_NO_LINK_RESTART_MS + 2 * SECOND, [] { throw ServerReset{ServerReset::OUTSIDE}; });
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 8);
  if (gStarts.size() != 8) return;
  CHECK(gStarts[1].reset && gStarts[1].kind == ServerReset::OUTSIDE);
  CHECK_EQ(gStarts[1].ranMs, 2 * SECOND);
  CHECK_EQ(gStarts[1].begins, 0);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  CHECK_EQ(gBackupWrites, 2 * 6);  // set and taken out, six times
  for (int number = 1; number <= RESTARTS; ++number) {
    CHECK_EQ(countOf(Serial.printed, restartLine(number) + "\n"), 1);
  }
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
  checkTheRules();
}

// The link's watch looks for the mark itself where the Ethernet's start has not (a setup() that
// did not come to it): the restart for a link that never came up is not decided on without it.
static void testTheWatchLooksForTheMark() {
  reset("the watch looks for the mark, the last restart's");
  gBackup[RTC_BKP_DR20] = ETH_RESTART_MARK_VALUE + 6;
  hostMillis = ETH_NO_LINK_RESTART_MS;
  bool restarted = false;
  try {
    serviceEthernetLink(millis());
  } catch (const ServerReset &) {
    restarted = true;
  }
  CHECK(!restarted);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  CHECK_EQ(gBackupWrites, 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet still down after restart 6 of 6 for it - staying up without it\n"), 1);

  // The mark of an earlier restart: the same pass restarts the server, with the next number.
  reset("the watch looks for the mark, the second restart's");
  gBackup[RTC_BKP_DR20] = ETH_RESTART_MARK_VALUE + 2;
  hostMillis = ETH_NO_LINK_RESTART_MS;
  restarted = false;
  try {
    serviceEthernetLink(millis());
  } catch (const ServerReset &thrown) {
    restarted = thrown.kind == ServerReset::SOFT;
  }
  CHECK(restarted);
  CHECK_EQ(gBackup[RTC_BKP_DR20], ETH_RESTART_MARK_VALUE + 3);
  CHECK_EQ(gBackupWrites, 2);  // taken out, set
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - restart 3 of 6 to start it anew\n"), 1);

  // With no mark there the same pass restarts the server as well: the first of the six.
  reset("the watch looks for the mark, no mark");
  hostMillis = ETH_NO_LINK_RESTART_MS;
  restarted = false;
  try {
    serviceEthernetLink(millis());
  } catch (const ServerReset &thrown) {
    restarted = thrown.kind == ServerReset::SOFT;
  }
  CHECK(restarted);
  CHECK_EQ(gBackup[RTC_BKP_DR20], ETH_RESTART_MARK_VALUE + 1);
  CHECK_EQ(gBackupWrites, 1);
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - restart 1 of 6 to start it anew\n"), 1);
}

// A mark that does not keep what is written (a board without such a register): the server does
// not restart for a link that never came up, not even once.
static void testMarkThatDoesNotKeep() {
  reset("mark that does not keep");
  gWorld.cable = false;
  gWorld.markKeeps = false;
  runUntil(3 * DAY);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBackupWrites, 1);
  CHECK_EQ(gBackupReads, 2);  // looked for at the start, read back once after the write
  CHECK(logged("warn/network: Ethernet not up since the start; no restart (mark not kept)"));
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - no restart (its mark was not kept)\n"), 1);
  CHECK_EQ(gStarts[0].begins, ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS);
  checkTheRules();

  // A register that stops keeping what is written after two restarts: the third is not made,
  // and the server stays up.
  reset("mark that stops keeping");
  gWorld.cable = false;
  at(12 * MINUTE, [] { gWorld.markKeeps = false; });
  runUntil(DAY);
  CHECK_EQ(gStarts.size(), 3);
  CHECK_EQ(resets(ServerReset::SOFT), 2);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(countOf(Serial.printed, "to start it anew\n"), 2);
  CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - no restart (its mark was not kept)\n"), 1);
  CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
  checkTheRules();

  // A register that takes no write and holds something already: another value, one that ends in
  // the first restart's number, the mark of an earlier restart, or the last restart's. What is
  // read back after the write is not what was written, so the server does not restart, whatever
  // the register answers. (A read-back that asked only whether something is there, or looked at
  // a part of it, would restart this server every 5 minutes, for good.) The mark of the last
  // restart is read as that: the server stays up, and writes nothing more.
  const uint32_t held[] = {0x12345678u, 0x12345601u, ETH_RESTART_MARK_VALUE + 2, ETH_RESTART_MARK_VALUE + 6};
  for (uint32_t value : held) {
    const bool lastOne = value == ETH_RESTART_MARK_VALUE + 6;
    const bool aMark = value - (value & 0xFFu) == ETH_RESTART_MARK_VALUE;
    reset("a register that takes no write and holds a value");
    gWorld.cable = false;
    gWorld.markKeeps = false;
    gBackup[RTC_BKP_DR20] = value;
    runUntil(DAY);
    CHECK_EQ(gStarts.size(), 1);
    CHECK_EQ(resets(ServerReset::SOFT), 0);
    CHECK_EQ(gBackup[RTC_BKP_DR20], value);
    CHECK_EQ(countOf(Serial.printed, "to start it anew\n"), 0);
    CHECK_EQ(countOf(Serial.printed, "Ethernet has not come up since the start - no restart (its mark was not kept)\n"),
             lastOne ? 0 : 1);
    CHECK_EQ(countOf(Serial.printed, restLine() + "\n"), lastOne ? 1 : 0);
    // A mark found is tried to be taken out, and one that is to be set is written once.
    CHECK_EQ(gBackupWrites, (aMark ? 1 : 0) + (lastOne ? 0 : 1));
    checkTheRules(false);
  }

  // Another value in the register is not the mark: the start is one like any other, with six
  // restarts for its link before it. (The value is the mark's register's to lose: the first
  // restart's mark goes over it.) So with a restart's number and nothing else, or with another
  // upper part; and with a value that is close to a mark and is none that this build writes:
  // the mark's upper part alone, with a number past the last restart's, with the highest
  // number, and another word in letters, "NOLK" (an early build of this change wrote it as
  // its mark, with no number).
  const uint32_t others[] = {0x12345678u, 3u, 0x12345603u, ETH_RESTART_MARK_VALUE,
                             ETH_RESTART_MARK_VALUE + 7, ETH_RESTART_MARK_VALUE + 0xFF, 0x4E4F4C4Bu};
  for (uint32_t other : others) {
    reset("another value in the mark's register");
    gWorld.cable = false;
    gBackup[RTC_BKP_DR20] = other;
    runUntil(DAY);
    CHECK_EQ(gStarts.size(), 7);
    CHECK_EQ(resets(ServerReset::SOFT), 6);
    CHECK(!gStarts.back().reset);
    CHECK_EQ(gBackup[RTC_BKP_DR20], 0);
    CHECK_EQ(countOf(Serial.printed, restartLine(1) + "\n"), 1);
    CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
    checkTheRules(false);

    // With the network there nothing is written, and the value stays.
    reset("another value in the mark's register, with the network");
    gBackup[RTC_BKP_DR20] = other;
    runUntil(HOUR);
    CHECK_EQ(gStarts.size(), 1);
    CHECK_EQ(gBackupWrites, 0);
    CHECK_EQ(gBackup[RTC_BKP_DR20], other);
    CHECK_EQ(countOf(Serial.printed, "Ethernet link up after restart"), 0);
    checkTheRules(false);
  }
}

// The interface's hardware start fails at first. Twice: setup()'s third try makes the interface.
// Six times: all of setup()'s tries fail, and loop()'s second ask makes it, which is where an ask
// does something. The link then comes up with no restart.
static void testHardwareStartFails() {
  reset("hardware start fails twice");
  gWorld.startFails = 2;
  runUntil(10 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), 3);
  CHECK(Serial.printed.find("Initializing Ethernet... attempt 1 failed, retrying... attempt 2 failed, retrying... ok\n") == 0);
  CHECK_EQ(gBackupWrites, 0);
  checkTheRules();

  reset("hardware start fails six times");
  gWorld.startFails = 6;
  runUntil(10 * MINUTE);
  CHECK_EQ(gStarts.size(), 1);
  CHECK(!gStarts[0].reset);
  CHECK_EQ(gBegins.size(), ETH_START_ATTEMPTS + 1 + 2);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(gWebServer.ends, 1);
  CHECK_EQ(gWebServer.begins, 2);
  CHECK_EQ(gBackupWrites, 0);
  checkTheRules();
}

// With static settings the start and the asks use them, and the fallback is DHCP.
static void testStaticSettings() {
  reset("static settings");
  gConfig.useStaticIp = true;
  runUntil(10 * MINUTE);
  CHECK_EQ(gBegins.size(), 1);
  CHECK(gBegins[0].staticMode);
  CHECK(Serial.printed.find("Initializing Ethernet... ok\nUsing MAC: A8:61:0A:50:0B:07\nIP Address: 192.168.1.200\n") == 0);
  checkTheRules();

  reset("static settings, cable out");
  gConfig.useStaticIp = true;
  gWorld.cable = false;
  runUntil(4 * MINUTE);
  CHECK_EQ(gStarts[0].ethernetMs, setupWithNoLinkMs());  // the fallback's try waits as the others do
  CHECK_EQ(gBegins.size(), ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS);
  if (gBegins.size() == ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS) {
    for (size_t i = 0; i < gBegins.size(); ++i) {
      CHECK_EQ(gBegins[i].staticMode, i != ETH_START_ATTEMPTS);
    }
  }
  CHECK(Serial.printed.find(" FAILED - Could not configure Ethernet via Static IP!\n"
                            "Static IP failed after retries. Falling back to DHCP as safety...\n"
                            " FAILED - Could not configure Ethernet (even with fallback)!\n"
                            "ERROR: Static IP configuration failed.\n") != std::string::npos);
  checkTheRules();
}

// ethernetBegin()'s own wait kicks the watchdog, so a caller in loop() may wait as well. The call
// that sets the hardware up is kicked right before it: one that takes 29 s still ends in time.
static void testTheWaitKicks() {
  reset("the wait kicks");
  gWorld.cable = false;
  mbedWatchdog.start(static_cast<uint32_t>(WATCHDOG_MS));
  passTime(20 * SECOND);
  const uint64_t before = gWorldMs;
  bool up = true;
  try {
    up = ethernetBegin(false, 60000UL);
  } catch (const ServerReset &) {
    CHECK(false);
  }
  CHECK(!up);
  CHECK_EQ(gWorldMs - before, gWorld.hardwareStartMs + 60000);
  CHECK_EQ(gWatchdog.longestGap, 20 * SECOND);  // the time before the call
  CHECK_EQ(gBegins.size(), 1);
  CHECK_EQ(gBegins[0].waitMs, 0);

  reset("a slow hardware start");
  gWorld.hardwareStartMs = 29000;
  mbedWatchdog.start(static_cast<uint32_t>(WATCHDOG_MS));
  passTime(20 * SECOND);
  try {
    up = ethernetBegin(false, 20000UL);
  } catch (const ServerReset &) {
    CHECK(false);
  }
  CHECK(up);
  CHECK_EQ(gWatchdog.longestGap, 29000);

  // With waitMs 0 the answer is what the interface is at that moment.
  reset("no wait");
  passTime(SECOND);
  const uint64_t asked = gWorldMs;
  CHECK(!ethernetBegin(false, 0UL));
  CHECK_EQ(gWorldMs - asked, gWorld.hardwareStartMs);
  passTime(10 * SECOND);
  const uint64_t again = gWorldMs;
  CHECK(ethernetBegin(false, 0UL));
  CHECK_EQ(gWorldMs, again);
}

// The server's clock wraps after 49.7 days. A server whose link was down all that time (the start
// after the last of its restarts) does nothing new at the wrap, and the link still comes up when
// the cable is back. A link that drops right after the wrap is asked about four times and reset for, a
// little later than at any other time: the grace time counts from the wrap as from a start.
static void testTheClockWraps() {
  reset("the clock wraps with the link down");
  gWorld.cable = false;
  gPassMs = [] { return 1000UL; };
  const uint64_t wrap = 4294967296ULL;
  runUntil(wrap + DAY);
  CHECK_EQ(gStarts.size(), 7);
  CHECK_EQ(resets(ServerReset::SOFT), 6);
  CHECK(!gStarts.back().reset);
  CHECK_EQ(gBegins.size(), 7 * (ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS));
  CHECK_EQ(countOf(Serial.printed, "staying up without it\n"), 1);
  at(wrap + DAY + MINUTE, [] { setCable(true); });
  runUntil(wrap + DAY + 5 * MINUTE);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(gStarts.size(), 7);
  checkTheRules();

  reset("the link drops right after the wrap");
  gPassMs = [] { return 1000UL; };
  // The server's clock is the test's here: its one start began at 0.
  at(wrap + SECOND, [] { setCable(false); });
  runUntil(wrap + 10 * MINUTE);
  CHECK(gStarts.size() >= 2);
  if (gStarts.size() < 2) return;
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  CHECK_EQ(gStarts[0].begins, 1 + ETH_RECOVER_MAX_ATTEMPTS);
  // Not before the grace time after the wrap, and at the next 30 s after it.
  CHECK(gStarts[0].ranMs > wrap + ETH_RECOVER_BOOT_GRACE_MS);
  CHECK(gStarts[0].ranMs < wrap + ETH_RECOVER_BOOT_GRACE_MS + ETH_RECOVER_INTERVAL_MS + 2 * SECOND);
  checkTheRules();

  // The same with an outage a day into the start, which leaves the time of its last ask behind.
  // After the wrap the four asks then come as at any other time, the fourth some 115 s after the
  // drop, which is within the grace time of the wrap: the reset waits for the next 30 s.
  reset("the link drops right after the wrap, after an earlier outage");
  gPassMs = [] { return 1000UL; };
  at(DAY, [] { setCable(false); });
  at(DAY + 70 * SECOND, [] { setCable(true); });
  at(wrap + SECOND, [] { setCable(false); });
  runUntil(wrap + 10 * MINUTE);
  CHECK(gStarts.size() >= 2);
  if (gStarts.size() < 2) return;
  CHECK(gStarts[0].reset && gStarts[0].kind == ServerReset::SOFT);
  CHECK_EQ(gStarts[0].begins, 1 + 2 + ETH_RECOVER_MAX_ATTEMPTS);
  // The fourth ask of the second time down came before the reset, with nothing asked in between.
  const size_t exhausted = Serial.printed.find("Ethernet recovery exhausted");
  CHECK(exhausted != std::string::npos);
  if (exhausted == std::string::npos) return;
  const std::string before = Serial.printed.substr(0, exhausted);
  CHECK_EQ(countOf(before, "s - recovery attempt 4\n"), 1);
  CHECK_EQ(countOf(before, "recovery attempt"), 2 + ETH_RECOVER_MAX_ATTEMPTS);
  CHECK(gStarts[0].ranMs > wrap + ETH_RECOVER_BOOT_GRACE_MS);
  CHECK(gStarts[0].ranMs < wrap + ETH_RECOVER_BOOT_GRACE_MS + ETH_RECOVER_INTERVAL_MS + 2 * SECOND);
  checkTheRules();
}

// A walk through what a network and a person can do, by a fixed pseudo-random sequence: the cable
// goes and comes, the DHCP server goes and comes, the server is reset by hand or flashed (which
// can leave the PHY stuck for the start after it, and through some of the server's own restarts),
// at any moment, setup() included, and loop()'s passes take from 10 ms to 20 s. Whatever happens:
// the rules of checkTheRules(), no more than four asks for one time down, and no more restarts by
// the sketch than what happened allows: the reset for a link that worked needs the link to have
// come up in that start, and the restarts for a link that never came up are six in a row at the
// most, numbered as they come, beginning with 1 after a link or after anything else that
// restarted the server.
static uint32_t gSeed = 1;
static uint32_t nextRandom() {
  gSeed = gSeed * 1664525u + 1013904223u;
  return gSeed >> 8;
}
static uint64_t randomBetween(uint64_t low, uint64_t high) { return low + nextRandom() % (high - low + 1); }

static void testAWalk() {
  for (uint32_t seed = 1; seed <= 40; ++seed) {
    reset("a walk");
    gSeed = seed * 2654435761u;
    gWorld.cable = nextRandom() % 4 != 0;
    gWorld.dhcpServer = nextRandom() % 6 != 0;
    gWorld.phyStuck = nextRandom() % 3 == 0;
    gWorld.stuckRestarts = static_cast<int>(nextRandom() % 9);  // 0 to 8: some outlast the six
    gWorld.beginTakesMs = static_cast<unsigned long>(nextRandom() % 3) * 15;  // 0, 15 or 30 ms
    gPassMs = [] {
      const uint32_t kind = nextRandom() % 10;
      if (kind < 6) return static_cast<unsigned long>(randomBetween(10, 300));
      if (kind < 9) return static_cast<unsigned long>(randomBetween(300, 5000));
      return static_cast<unsigned long>(randomBetween(5000, 20000));
    };
    const uint64_t end = 4 * DAY;
    uint64_t when = 0;
    while (when < end) {
      const uint32_t kind = nextRandom() % 8;
      const uint64_t gap = kind < 3   ? randomBetween(SECOND, 2 * MINUTE)
                           : kind < 6 ? randomBetween(2 * MINUTE, 30 * MINUTE)
                                      : randomBetween(30 * MINUTE, 8 * HOUR);
      when += gap;
      const uint32_t change = nextRandom() % 20;
      if (change < 11) {
        const bool in = nextRandom() % 2 == 0;
        at(when, [in] { setCable(in); });
      } else if (change < 19) {
        const bool there = nextRandom() % 2 == 0;
        at(when, [there] { setDhcpServer(there); });
      } else {
        const bool stuck = nextRandom() % 2 == 0;
        const int through = static_cast<int>(nextRandom() % 9);
        at(when, [stuck, through] {
          gWorld.phyStuck = stuck;
          gWorld.stuckRestarts = through;
          throw ServerReset{ServerReset::OUTSIDE};
        });
      }
    }
    runUntil(end);
    checkTheRules();
    // The sketch's restarts: at most seven for each time it saw the link come up (the reset for
    // a link that worked, and the six restarts of the starts after it), six for the start of it
    // all, and six for each restart from outside.
    const size_t established = countOf(Serial.printed, "Network link established!");
    CHECK(static_cast<size_t>(resets(ServerReset::SOFT)) <=
          (1 + RESTARTS) * established + RESTARTS * (1 + static_cast<size_t>(resets(ServerReset::OUTSIDE))));
    int inARow = 0;  // starts, one after the other, that the sketch restarted for a link that never came up
    for (size_t i = 0; i < gStarts.size(); ++i) {
      const Start &start = gStarts[i];
      // setup()'s tries, and four asks for each time down that loop() saw (one of them from the
      // start, where the link was down from the first look).
      CHECK(start.begins <= ETH_START_ATTEMPTS + 1 + ETH_RECOVER_MAX_ATTEMPTS * (1 + start.linkLost));
      // A start that the sketch ended without a link of its own lost is one that it restarted
      // for a link that never came up: six of those in a row at the most.
      const bool bySketch = start.reset && start.kind == ServerReset::SOFT;
      inARow = (bySketch && start.linkLost == 0) ? inARow + 1 : 0;
      CHECK(inARow <= RESTARTS);
      // The sketch restarts no start before the grace time.
      if (bySketch) CHECK(start.ranMs > ETH_RECOVER_BOOT_GRACE_MS);
    }
    // The restarts' numbers as told, in their order: after a link that came up the next is the
    // first, and otherwise it is the first or the one after the last told (a restart from
    // outside begins the count anew, but for the one exception).
    const std::string restartHead = "Ethernet has not come up since the start - restart ";
    const std::string upHead = "Network link established!";
    int told = 0;
    for (size_t from = 0;;) {
      const size_t restartAt = Serial.printed.find(restartHead, from);
      const size_t upAt = Serial.printed.find(upHead, from);
      if (restartAt == std::string::npos) break;
      if (upAt < restartAt) {
        told = 0;
        from = upAt + 1;
        continue;
      }
      const int number = std::atoi(Serial.printed.c_str() + restartAt + restartHead.size());
      CHECK(number == 1 || number == told + 1);
      CHECK(number >= 1 && number <= RESTARTS);
      told = number;
      from = restartAt + 1;
    }
    if (gFailures != 0) {
      std::printf("  (a walk: seed %u)\n", static_cast<unsigned>(seed));
      return;
    }
  }
}

// The hardware address as a start prints it: the one that the network stack tells, in capitals,
// and nothing where the stack has none to tell. (The server read the address's bytes before its
// first begin(), where they are leftovers: a server's log said "Using MAC: 30:30:30:30:30:30"
// while the network had the board's own address.)
// ethernetHardwareAddress() is in the server sketch and in the viewer's, the same in both: each
// is asked.
typedef void (*AddressTeller)(char *out, size_t outSize);
struct Teller {
  const char *name;
  AddressTeller tell;
};
static const Teller TELLERS[] = {{"the server's ethernetHardwareAddress()", ethernetHardwareAddress},
                                 {"the viewer's ethernetHardwareAddress()", viewer::ethernetHardwareAddress}};

// Each teller writes the text wanted and its end into a place of the size given, and nothing
// else: the place stands in a row of 'x', and the whole row is looked at. (A place of no size is
// left as it was.)
static void checkTold(size_t size, const char *want) {
  const char *const theCase = gCase;
  for (const Teller &teller : TELLERS) {
    const std::string name = std::string(theCase) + ", " + teller.name;
    gCase = name.c_str();
    char row[32];
    char wanted[32];
    std::memset(row, 'x', sizeof(row));
    std::memset(wanted, 'x', sizeof(wanted));
    if (size > 0) std::memcpy(wanted, want, std::strlen(want) + 1);
    teller.tell(row, size);
    CHECK(std::memcmp(row, wanted, sizeof(row)) == 0);
    gCase = theCase;
  }
}

static void testTheHardwareAddress() {
  // Before the first begin() of a start there is no interface: no address.
  reset("hardware address, before the first begin()");
  checkTold(18, "");
  checkTheAddressRules();

  // With the network: the start prints it, once.
  reset("hardware address, with the network");
  runUntil(10 * SECOND);
  CHECK_EQ(countOf(Serial.printed, "Using MAC: "), 1);
  CHECK_EQ(countOf(Serial.printed, "Using MAC: A8:61:0A:50:0B:07\n"), 1);
  checkTold(18, "A8:61:0A:50:0B:07");
  checkTold(32, "A8:61:0A:50:0B:07");
  // A place too small for it takes what fits, with its end.
  checkTold(17, "A8:61:0A:50:0B:0");
  checkTold(5, "A8:6");
  checkTold(1, "");
  checkTold(0, "");
  checkTheRules();

  // The cable out at the start: the interface is there, so the stack tells the address, and the
  // start prints none, as it prints no IP address.
  reset("hardware address, cable out");
  gWorld.cable = false;
  runUntil(2 * MINUTE);
  CHECK_EQ(countOf(Serial.printed, "Using MAC"), 0);
  checkTold(18, "A8:61:0A:50:0B:07");
  // The cable in: the link's watch tells of the link, and no start's lines are printed again.
  setCable(true);
  runUntil(3 * MINUTE);
  CHECK_EQ(countOf(Serial.printed, "Network link established!"), 1);
  CHECK_EQ(countOf(Serial.printed, "Using MAC"), 0);
  checkTheRules();

  // The interface's hardware does not start: no interface, no address.
  reset("hardware address, hardware start fails");
  gWorld.startFails = 1000;
  runUntil(2 * MINUTE);
  CHECK_EQ(countOf(Serial.printed, "Using MAC"), 0);
  checkTold(18, "");
  checkTheRules();

  // The stand-in's own part in the rules: the bytes asked for with no interface there are
  // leftovers and the ask is counted, and so is an address handed to begin(). With the interface
  // there the bytes are the address's.
  reset("hardware address, the stand-in's counts");
  uint8_t bytes[6] = {0, 0, 0, 0, 0, 0};
  Ethernet.MACAddress(bytes);
  CHECK_EQ(gEarlyAddressReads, 1);
  CHECK(bytes[0] == 0x30 && bytes[5] == 0x30);
  CHECK_EQ(Ethernet.begin(bytes, 10000UL), 1);
  CHECK_EQ(gAddressesHandedOver, 1);
  Ethernet.MACAddress(bytes);
  CHECK_EQ(gEarlyAddressReads, 1);
  CHECK(bytes[0] == 0xA8 && bytes[5] == 0x07);
}

// ---- The viewer ----
// Its setup() as far as the network goes, then passes of loop() with the kick at their start and
// the address's look. What its page can be reached at is kept for every pass.
struct ViewerRun {
  bool started = false;
  uint64_t setupMs = 0;          // what the network took of setup()
  uint64_t longestLookMs = 0;    // the longest that a look held a pass of loop()
  uint64_t atRouters = 0;        // passes with the router's address
  uint64_t atFixed = 0;          // passes with the fixed one
  uint64_t nowhere = 0;          // passes with none
};
static ViewerRun gViewerRun;

static void runViewer(uint64_t until) {
  if (!gViewerRun.started) {
    viewer::initializeEthernet();
    gViewerRun.setupMs = gWorldMs;
    gViewerRun.started = true;
    mbedWatchdog.start(WATCHDOG_MS);
  }
  while (gWorldMs < until) {
    mbedWatchdog.kick();
    const uint64_t before = gWorldMs;
    viewer::serviceEthernet();
    if (gWorldMs - before > gViewerRun.longestLookMs) gViewerRun.longestLookMs = gWorldMs - before;
    const IPAddress at = Ethernet.localIP();
    if (at == IPAddress(192, 168, 7, 117)) {
      ++gViewerRun.atRouters;
    } else if (at == IPAddress(192, 168, 1, 15)) {
      ++gViewerRun.atFixed;
    } else {
      ++gViewerRun.nowhere;
    }
    passTime(100);
  }
}

static void resetViewer(const char *name) {
  reset(name);
  gViewerRun = ViewerRun();
}

static bool viewerIsAt(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  return Ethernet.localIP() == IPAddress(a, b, c, d);
}

// What holds at the end of each of the viewer's cases: the address rules, the library was never
// left to wait by itself, setup() waited no longer than it says, no look held loop() (but for a
// start of the interface's hardware), and the watchdog stayed away from its end.
static void checkTheViewersRules() {
  checkTheAddressRules();
  size_t waited = 0;
  for (const BeginCall &call : gBegins) {
    if (call.waitMs != 0) ++waited;
  }
  CHECK_EQ(waited, 0);
  CHECK(gViewerRun.setupMs <= 20 * SECOND);
  CHECK(gViewerRun.longestLookMs <= gWorld.hardwareStartMs);
  CHECK(gLongestGapOfAll < WATCHDOG_MS);
}

// The start prints the address that the network stack tells, and hands the Ethernet library none.
// (It used to work a hardware address out, hand it over and print it. The network never had it.)
static void testTheViewersStart() {
  resetViewer("the viewer's start");
  runViewer(1 * DAY);
  CHECK(Serial.printed == "Initializing Ethernet... (DHCP)  ok\nUsing MAC: A8:61:0A:50:0B:07\n"
                          "IP Address: 192.168.7.117\nGateway: 192.168.7.1\n");
  CHECK_EQ(gBegins.size(), 1);
  CHECK(!gBegins[0].staticMode);
  CHECK(viewer::gEthernetStarted);
  CHECK_EQ(gViewerRun.nowhere, 0);
  // The link is looked at once a second, not with every pass.
  CHECK(gLinkAsks < DAY / SECOND + 200);
  checkTheViewersRules();

  resetViewer("the viewer's start, static settings");
  viewer::gConfig.useStaticIp = true;
  runViewer(1 * DAY);
  CHECK(Serial.printed == "Initializing Ethernet... (static)  ok\nUsing MAC: A8:61:0A:50:0B:07\n"
                          "IP Address: 192.168.1.15\nGateway: 192.168.1.1\n");
  CHECK_EQ(gBegins.size(), 1);
  CHECK(gBegins.size() == 1 && gBegins[0].staticMode);
  CHECK_EQ(gViewerRun.nowhere, 0);
  checkTheViewersRules();
}

// The cable out at the start, for three hours: setup() goes on after 15 s, and loop() is never
// held. Without a link the fallback address is of no use, so the viewer goes back to the router's
// each time, and has the router's address within seconds of the cable.
static void testTheViewersCable() {
  resetViewer("the viewer's cable out at the start");
  gWorld.cable = false;
  runViewer(1 * MINUTE);
  CHECK(Serial.printed.find("no address yet") != std::string::npos);
  CHECK_EQ(countOf(Serial.printed, "IP Address"), 0);
  runViewer(3 * HOUR);
  CHECK_EQ(gViewerRun.atRouters + gViewerRun.atFixed, 0);
  CHECK_EQ(countOf(Serial.printed, "IP Address"), 0);
  // Asked of the router again and again, five minutes each time, and never left on the fallback.
  const size_t asked = countOf(Serial.printed, "No link: asking the router again");
  CHECK(asked >= 30 && asked <= 36);
  CHECK(viewer::gEthernetAddress == viewer::ETH_FROM_ROUTER);
  setCable(true);
  runViewer(3 * HOUR + 10 * SECOND);
  CHECK(viewerIsAt(192, 168, 7, 117));
  CHECK_EQ(countOf(Serial.printed, "IP Address: 192.168.7.117\n"), 1);
  runViewer(1 * DAY);
  CHECK(viewerIsAt(192, 168, 7, 117));
  CHECK_EQ(gViewerRun.atFixed, 0);
  checkTheViewersRules();

  // In whatever second it comes back, it is there again: also in those of a try of the fallback,
  // which then stays for a while, or in which the stack still knows of the DHCP asked for before.
  for (uint64_t second = 0; second < 320; ++second) {
    resetViewer("the viewer's cable back in any second");
    gWorld.cable = false;
    at(1 * HOUR + second * SECOND, [] { setCable(true); });
    runViewer(1 * HOUR + second * SECOND + 15 * SECOND);
    CHECK(viewerIsAt(192, 168, 7, 117) || viewerIsAt(192, 168, 1, 15));
    runViewer(1 * HOUR + second * SECOND + 6 * MINUTE);
    CHECK(viewerIsAt(192, 168, 7, 117));
    checkTheViewersRules();
  }

  // Pulled for an hour while it runs, and back.
  resetViewer("the viewer's cable pulled for an hour");
  at(2 * HOUR, [] { setCable(false); });
  at(3 * HOUR, [] { setCable(true); });
  runViewer(2 * HOUR + 30 * MINUTE);
  CHECK(Serial.printed.find("Ethernet lost its link or its address\n") != std::string::npos);
  CHECK(viewerIsAt(0, 0, 0, 0));
  runViewer(3 * HOUR + 6 * MINUTE);
  CHECK(viewerIsAt(192, 168, 7, 117));
  CHECK_EQ(countOf(Serial.printed, "IP Address: 192.168.7.117\n"), 2);
  checkTheViewersRules();

  // A switch that restarts, 20 s: no fallback, and the stack's own work.
  resetViewer("the viewer's link away for 20 s");
  at(2 * HOUR, [] { setCable(false); });
  at(2 * HOUR + 20 * SECOND, [] { setCable(true); });
  runViewer(3 * HOUR);
  CHECK_EQ(gBegins.size(), 1);
  CHECK(viewerIsAt(192, 168, 7, 117));
  checkTheViewersRules();

  // With static settings nothing is asked again: the stack has the address with the link.
  resetViewer("the viewer's cable, static settings");
  viewer::gConfig.useStaticIp = true;
  gWorld.cable = false;
  at(2 * HOUR, [] { setCable(true); });
  runViewer(2 * HOUR + 10 * SECOND);
  CHECK(viewerIsAt(192, 168, 1, 15));
  CHECK_EQ(gBegins.size(), 1);
  checkTheViewersRules();
}

// A router that gives no address: the fallback after five minutes. (Up to v2.3.1 it was asked for
// and never taken: a begin() changes nothing while the stack waits for the router.)
static void testTheViewersRouter() {
  // It never gives one: the page can be reached at the fallback address all the time but for the
  // tries at the router's, which come after 5, 10, 20, 40 minutes and then once an hour.
  resetViewer("the viewer's router gives no address");
  gWorld.dhcpServer = false;
  runViewer(5 * MINUTE + 10 * SECOND);
  CHECK(viewerIsAt(192, 168, 1, 15));
  CHECK_EQ(countOf(Serial.printed, "Ethernet up on the fallback address\n"), 1);
  CHECK_EQ(countOf(Serial.printed, "IP Address: 192.168.1.15\n"), 1);
  const uint64_t nowhereAtFirst = gViewerRun.nowhere;
  runViewer(2 * DAY);
  CHECK(viewerIsAt(192, 168, 1, 15));
  const size_t tries = countOf(Serial.printed, "asking the router again\n");
  CHECK(tries >= 48 && tries <= 52);
  CHECK((gViewerRun.nowhere - nowhereAtFirst) * 100 <= tries * (ETH_ROUTER_TRY_MS + 3 * SECOND));
  CHECK_EQ(gViewerRun.atRouters, 0);
  std::vector<uint64_t> asked;
  for (const BeginCall &call : gBegins) {
    if (!call.staticMode) asked.push_back(call.at);
  }
  CHECK(asked.size() > 6);
  for (size_t i = 1; i < asked.size() && i <= 6; ++i) {
    // The first pause includes the patience before the first fallback.
    static const uint64_t minutes[] = {0, 10, 10, 20, 40, 60, 60};
    const uint64_t pause = asked[i] - asked[i - 1];
    CHECK(pause >= minutes[i] * MINUTE && pause <= minutes[i] * MINUTE + 1 * MINUTE);
  }
  checkTheViewersRules();

  // One that is slow to start after a power cut, for as long as it takes: the usual address is
  // there again soon after it, and until then the page is at the fallback address.
  for (uint64_t minutes = 0; minutes <= 90; ++minutes) {
    resetViewer("the viewer's router is slow to start");
    gWorld.dhcpServer = false;
    at(minutes * MINUTE + 20 * SECOND, [] { setDhcpServer(true); });
    runViewer(minutes * MINUTE + 20 * SECOND);
    if (minutes == 6) CHECK(viewerIsAt(192, 168, 1, 15));
    const uint64_t until = minutes < 5 ? minutes * MINUTE + 25 * SECOND
                                       : 2 * minutes * MINUTE + 2 * MINUTE;
    runViewer(until);
    CHECK(viewerIsAt(192, 168, 7, 117));
    const size_t begins = gBegins.size();
    runViewer(until + 6 * HOUR);
    CHECK_EQ(gBegins.size(), begins);
    CHECK(viewerIsAt(192, 168, 7, 117));
    checkTheViewersRules();
  }

  // Away for three hours, back for four, and away again: the second time goes as the first. The
  // link lost for two minutes in between is no reason for the fallback address.
  resetViewer("the viewer's router away twice");
  gWorld.dhcpServer = false;
  at(3 * HOUR, [] { setDhcpServer(true); });
  at(6 * HOUR, [] { setCable(false); });
  at(6 * HOUR + 2 * MINUTE, [] { setCable(true); });
  at(7 * HOUR, [] {
    gWorld.dhcpServer = false;
    setCable(false);
    setCable(true);
  });
  runViewer(6 * HOUR + 10 * MINUTE);
  CHECK(viewerIsAt(192, 168, 7, 117));
  const size_t beginsBefore = gBegins.size();
  CHECK(gBegins.back().at < 6 * HOUR);
  runViewer(7 * HOUR + 5 * MINUTE + 10 * SECOND);
  CHECK(viewerIsAt(192, 168, 1, 15));
  CHECK_EQ(gBegins.size(), beginsBefore + 1);
  runViewer(7 * HOUR + 10 * MINUTE + 20 * SECOND);
  CHECK_EQ(gBegins.size(), beginsBefore + 2);
  checkTheViewersRules();

  // The cable pulled on the fallback address: back to the router, at once and with patience.
  resetViewer("the viewer's cable pulled on the fallback address");
  gWorld.dhcpServer = false;
  at(20 * MINUTE, [] { setCable(false); });
  at(50 * MINUTE, [] {
    gWorld.dhcpServer = true;
    setCable(true);
  });
  runViewer(20 * MINUTE + 5 * SECOND);
  CHECK(viewer::gEthernetAddress == viewer::ETH_FROM_ROUTER);
  runViewer(50 * MINUTE);
  CHECK(countOf(Serial.printed, "No link: asking the router again") <= 6);
  runViewer(56 * MINUTE);
  CHECK(viewerIsAt(192, 168, 7, 117));
  checkTheViewersRules();
}

// A network profile from the server: used at once, not after the next restart.
static void testTheViewersNewProfile() {
  resetViewer("the viewer's new profile");
  at(1 * HOUR, [] {
    viewer::gConfig.useStaticIp = true;
    viewer::beginEthernet();
  });
  runViewer(1 * HOUR + 2 * SECOND);
  CHECK(viewerIsAt(192, 168, 1, 15));
  CHECK_EQ(countOf(Serial.printed, "Ethernet up\nUsing MAC: A8:61:0A:50:0B:07\nIP Address: 192.168.1.15\n"), 1);
  at(2 * HOUR, [] {
    viewer::gConfig.useStaticIp = false;
    viewer::beginEthernet();
  });
  runViewer(2 * HOUR - 1 * SECOND);
  CHECK(viewerIsAt(192, 168, 1, 15));
  runViewer(2 * HOUR + 5 * SECOND);
  CHECK(viewerIsAt(192, 168, 7, 117));
  CHECK_EQ(gBegins.size(), 3);
  checkTheViewersRules();

  // One that comes while the viewer is on the fallback address for hours starts the pauses anew.
  resetViewer("the viewer's new profile on the fallback address");
  gWorld.dhcpServer = false;
  runViewer(4 * HOUR);
  viewer::beginEthernet();
  const size_t begins = gBegins.size();
  runViewer(4 * HOUR + 5 * MINUTE + 10 * SECOND);
  CHECK_EQ(gBegins.size(), begins + 1);  // the fallback
  CHECK(viewerIsAt(192, 168, 1, 15));
  runViewer(4 * HOUR + 10 * MINUTE + 20 * SECOND);
  CHECK_EQ(gBegins.size(), begins + 2);  // and the router again
  checkTheViewersRules();
}

// The interface's hardware does not start. There is no interface then, and nothing waits for a
// link: it is started again after 30 s, then after twice that, and so on up to an hour, for the
// address that was asked for. (With a fixed address it was not, until the viewer restarted.)
static bool viewerIsAtItsAddress(bool fixed) {
  return fixed ? viewerIsAt(192, 168, 1, 15) : viewerIsAt(192, 168, 7, 117);
}

static void testTheViewersHardware() {
  for (const bool fixed : {false, true}) {
    // The fourth try starts it: the address is there in the fourth minute, and nothing is asked
    // for any more.
    resetViewer(fixed ? "the viewer's hardware starts late, static settings"
                      : "the viewer's hardware starts late");
    viewer::gConfig.useStaticIp = fixed;
    gWorld.startFails = 3;
    runViewer(3 * MINUTE);
    CHECK_EQ(gViewerRun.atRouters + gViewerRun.atFixed, 0);
    runViewer(4 * MINUTE);
    CHECK(viewerIsAtItsAddress(fixed));
    CHECK_EQ(countOf(Serial.printed, "Using MAC: A8:61:0A:50:0B:07\n"), 1);
    runViewer(1 * DAY);
    CHECK_EQ(gBegins.size(), 4);
    checkTheViewersRules();

    // It does not start for two days: the pauses grow to an hour, and there is no try of the
    // fallback address, which would be the same try. An hour later at the most it is there.
    resetViewer(fixed ? "the viewer's hardware does not start, static settings"
                      : "the viewer's hardware does not start");
    viewer::gConfig.useStaticIp = fixed;
    gWorld.startFails = 1000;
    runViewer(2 * DAY);
    CHECK_EQ(gBegins.size(), 54);
    for (size_t i = 1; i < gBegins.size(); ++i) {
      static const uint64_t seconds[] = {30, 60, 120, 240, 480, 960, 1920};
      const uint64_t wanted = (i <= 7 ? seconds[i - 1] * SECOND : HOUR) + gWorld.hardwareStartMs;
      const uint64_t pause = gBegins[i].at - gBegins[i - 1].at;
      CHECK(pause >= wanted && pause <= wanted + 1200);
    }
    for (const BeginCall &call : gBegins) CHECK_EQ(call.staticMode, fixed);
    CHECK_EQ(countOf(Serial.printed, "fallback"), 0);
    CHECK_EQ(countOf(Serial.printed, "Using MAC"), 0);
    gWorld.startFails = 0;
    runViewer(2 * DAY + 1 * HOUR + 10 * SECOND);
    CHECK(viewerIsAtItsAddress(fixed));
    checkTheViewersRules();

    // The cable is out as well: once the hardware runs the stack waits for the link, and it is no
    // longer started again. With DHCP the router's five minutes count from then on.
    resetViewer(fixed ? "the viewer's hardware starts late, the cable out, static settings"
                      : "the viewer's hardware starts late, the cable out");
    viewer::gConfig.useStaticIp = fixed;
    gWorld.startFails = 1;
    gWorld.cable = false;
    runViewer(1 * HOUR);
    CHECK_EQ(countOf(Serial.printed, "The network hardware did not start: trying again\n"), 1);
    if (fixed) {
      CHECK_EQ(gBegins.size(), 2);
    } else {
      CHECK(gBegins.size() > 2 && gBegins[2].at - gBegins[1].at >= 5 * MINUTE);
      CHECK(gBegins.size() > 2 && gBegins[2].staticMode);
    }
    setCable(true);
    runViewer(1 * HOUR + (fixed ? 5 * SECOND : 6 * MINUTE));
    CHECK(viewerIsAtItsAddress(fixed));
    checkTheViewersRules();
  }

  // A network profile that comes while the hardware does not start: tried at once for its address,
  // and the pauses begin anew.
  resetViewer("the viewer's new profile while its hardware does not start");
  gWorld.startFails = 1000;
  runViewer(3 * HOUR);
  viewer::gConfig.useStaticIp = true;
  const size_t begins = gBegins.size();
  viewer::beginEthernet();
  CHECK_EQ(gBegins.size(), begins + 1);
  gWorld.startFails = 0;
  runViewer(3 * HOUR + 45 * SECOND);
  CHECK_EQ(gBegins.size(), begins + 2);
  CHECK(gBegins[begins].staticMode && gBegins[begins + 1].staticMode);
  CHECK(viewerIsAt(192, 168, 1, 15));
  checkTheViewersRules();
}

// The clock wraps after 49.7 days: the waits go on as they were.
static void testTheViewersClock() {
  for (uint32_t minutes : {0u, 3u, 7u}) {  // to the wrap: at the start, in the first wait, in the second
    resetViewer("the viewer's clock wraps");
    hostMillis = 0xFFFFFFFFu - minutes * 60000u - 1000u;
    gWorld.dhcpServer = false;
    runViewer(4 * MINUTE + 50 * SECOND);
    CHECK_EQ(gBegins.size(), 1);
    runViewer(5 * MINUTE + 10 * SECOND);
    CHECK(viewerIsAt(192, 168, 1, 15));
    at(9 * MINUTE, [] { setDhcpServer(true); });
    runViewer(9 * MINUTE + 50 * SECOND);
    CHECK_EQ(gBegins.size(), 2);
    runViewer(11 * MINUTE);
    CHECK(viewerIsAt(192, 168, 7, 117));
    checkTheViewersRules();
  }

  // The same in the pause before the hardware is started again.
  resetViewer("the viewer's clock wraps before its hardware is started again");
  hostMillis = 0xFFFFFFFFu - 20000u;
  viewer::gConfig.useStaticIp = true;
  gWorld.startFails = 1;
  runViewer(32 * SECOND);
  CHECK_EQ(gBegins.size(), 1);
  runViewer(40 * SECOND);
  CHECK_EQ(gBegins.size(), 2);
  CHECK(viewerIsAt(192, 168, 1, 15));
  checkTheViewersRules();
}

int main() {
  testStartWithTheNetwork();
  testStartWithTheCableOut();
  testTheLinkComesUpJustInTime();
  testASlowSetup();
  testFirstStartAfterAUsbFlash();
  testCablePulledWhileRunning();
  testCableOutBriefly();
  testTheLinkComesUpInTheLastAsk();
  testDhcpServerAway();
  testAFlashAfterTheServerCameToRest();
  testTheWatchLooksForTheMark();
  testMarkThatDoesNotKeep();
  testHardwareStartFails();
  testStaticSettings();
  testTheWaitKicks();
  testTheClockWraps();
  testTheHardwareAddress();
  testTheViewersStart();
  testTheViewersCable();
  testTheViewersRouter();
  testTheViewersNewProfile();
  testTheViewersHardware();
  testTheViewersClock();
  testAWalk();
  std::printf("ethernet_link: %d checks, %d failed\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
