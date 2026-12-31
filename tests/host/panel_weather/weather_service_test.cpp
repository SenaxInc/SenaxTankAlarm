// Host tests for the server sketch's requests to the weather service: one request over TLS with
// every way for it to go wrong (nwsHttpsRequest()), and which request or note is made when
// (servicePanelWeather()). With them the location that a client answers with
// (handleLocationResponse()), and the saved client metadata, which keeps what was forecast.
//
//   make -C tests/host/panel_weather test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
//
// The code under test is the sketch's own, lifted from it by the Makefile. Around it stand stand-ins
// for the board and the network: a clock that moves only while something waits or bytes come in, the
// RTC's backup registers, which keep their values over a restart, Mbed's TCP and TLS sockets, which
// do not block, and a weather service that answers what each test sets.

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <functional>
#include <new>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include <TankAlarm_PanelDay.h>
#include <TankAlarm_ChargerWatch.h>  // charger::Record, which a client's entry holds (ClientMetadata, lifted below)

#include "TankAlarm_PanelWeather.h"

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;

#define CHECK(cond)                                          \
  do {                                                       \
    ++gChecks;                                               \
    if (!(cond)) {                                           \
      ++gFailures;                                           \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                        \
  } while (0)

#define CHECK_TEXT(got, want)                                                                 \
  do {                                                                                        \
    ++gChecks;                                                                                \
    const std::string g(got), w(want);                                                        \
    if (g != w) {                                                                             \
      ++gFailures;                                                                            \
      printf("FAIL %s:%d: %s\n  got  %s\n  want %s\n", __FILE__, __LINE__, #got, g.c_str(), w.c_str()); \
    }                                                                                         \
  } while (0)

// ---------------------------------------------------------------------------------------------
// The board
// ---------------------------------------------------------------------------------------------

static uint64_t gMicros = 0;         // since the server's start
static uint64_t gStartedMicros = 0;  // ... which was so long after the test's
static uint32_t gFirstMillis = 0;    // what millis() was at the start (0 on the board: another value for the wrap)

static unsigned gDelays = 0;         // calls of delay()

static unsigned int millis() { return (unsigned int)(gMicros / 1000U) + gFirstMillis; }
static void delay(unsigned int ms) {
  gMicros += 1000ULL * ms;
  ++gDelays;
}

struct HostSerial {
  template <typename T>
  void print(T) {}
  void print(float, int) {}
  template <typename T>
  void println(T) {}
  void println(float, int) {}
};
static HostSerial Serial;
#define F(text) text

struct LogLine {
  std::string level, text;
};
static std::vector<LogLine> gLog;
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  CHECK_TEXT(source, "weather");
  CHECK(strlen(message) < 160);
  gLog.push_back({level, message});
}

// The STM32's RTC backup registers: they keep their values through a reset, and take a write only while
// their protection is off.
struct RTC_TypeDef {
  int unused;
};
static RTC_TypeDef gRtc;
#define RTC (&gRtc)
struct RTC_HandleTypeDef {
  RTC_TypeDef *Instance;
};
#define RTC_BKP_DR21 21u
static uint32_t gBackup[32];
static bool gBackupOpen = false;
static void HAL_PWR_EnableBkUpAccess() { gBackupOpen = true; }
static uint32_t HAL_RTCEx_BKUPRead(RTC_HandleTypeDef *rtc, uint32_t at) {
  CHECK(rtc->Instance == RTC);
  return gBackup[at];
}
static void HAL_RTCEx_BKUPWrite(RTC_HandleTypeDef *rtc, uint32_t at, uint32_t value) {
  CHECK(rtc->Instance == RTC && gBackupOpen);
  gBackup[at] = value;
}

// The watchdog: how long it was not served at the longest, with its guard on and without it.
static bool gGuardOn = false;
static uint64_t gServed = 0;
static uint64_t gLongestUnserved[2] = {0, 0};
static void serviceTransferWatchdog() {
  const uint64_t since = gMicros - gServed;
  if (since > gLongestUnserved[gGuardOn ? 1 : 0]) {
    gLongestUnserved[gGuardOn ? 1 : 0] = since;
  }
  gServed = gMicros;
}
static void ftpGuardStart() {
  CHECK(!gGuardOn);
  gGuardOn = true;
}
static void ftpGuardStop() {
  CHECK(gGuardOn);
  serviceTransferWatchdog();  // as the guard's own ticker did last
  gGuardOn = false;
}

// ---------------------------------------------------------------------------------------------
// The network, and the service at its other end
// ---------------------------------------------------------------------------------------------

typedef int nsapi_error_t;
typedef int nsapi_size_or_error_t;
typedef unsigned int nsapi_size_t;
enum {
  NSAPI_ERROR_OK = 0,
  NSAPI_ERROR_WOULD_BLOCK = -3001,
  NSAPI_ERROR_NO_SOCKET = -3005,
  NSAPI_ERROR_DNS_FAILURE = -3009,
  NSAPI_ERROR_AUTH_FAILURE = -3011,
  NSAPI_ERROR_DEVICE_ERROR = -3012,
  NSAPI_ERROR_IN_PROGRESS = -3013,
  NSAPI_ERROR_ALREADY = -3014,
  NSAPI_ERROR_IS_CONNECTED = -3015,
  NSAPI_ERROR_CONNECTION_TIMEOUT = -3017,
};
enum { NSAPI_SOCKET = 7000, NSAPI_LINGER = 7005 };
enum { MBEDTLS_SSL_VERIFY_NONE = 0, MBEDTLS_SSL_VERIFY_REQUIRED = 2 };

static const unsigned kNever = 0xFFFFFFFFu;

// How a request fares, as a test sets it. As it stands here, all goes well.
struct Network {
  bool interface = true;
  bool link = true;
  nsapi_error_t dns = NSAPI_ERROR_OK;
  unsigned dnsMs = 30;
  nsapi_error_t open = NSAPI_ERROR_OK;
  nsapi_error_t connect = NSAPI_ERROR_OK;
  unsigned connectMs = 40;
  bool config = true;                                  // TLS has memory for its settings
  nsapi_error_t handshake = NSAPI_ERROR_IS_CONNECTED;  // what it ends with,
  unsigned handshakeMs = 900;                          // and after how long
  size_t sendPiece = 100;                              // the request goes out in pieces of so many bytes,
  unsigned sendWaits = 2;                              // each after so many tries that would block
  nsapi_error_t send = NSAPI_ERROR_OK;                 // or not at all
  size_t packet = 1400;                                // the answer comes in packets of so many bytes,
  unsigned packetMs = 25;                              // one after so many ms
  long lostAfter = -1;                                 // the connection is lost after so many bytes (-1: it is not)
  bool closes = true;                                  // the service closes it at the answer's end
};
static Network gNetwork;

struct Request {
  double at;         // when, in seconds of the test
  std::string path;
};
static std::vector<Request> gRequests;
static std::string gRequestText;                                // the last one, whole
static std::function<std::string(const std::string &)> gServe;  // the whole answer to a path
static bool gCrash = false;                                     // the server restarts within the next request
struct Crashed {};

static double testSeconds() { return (double)(gStartedMicros + gMicros) / 1e6; }

static int gSockets = 0;  // of the sketch's that are there

struct SocketAddress {
  uint16_t port = 0;
  bool known = false;
  void set_port(uint16_t p) { port = p; }
};

struct NetworkInterface {
  nsapi_error_t gethostbyname(const char *host, SocketAddress *address) {
    CHECK_TEXT(host, "api.weather.gov");
    delay(gNetwork.dnsMs);
    address->known = gNetwork.dns == NSAPI_ERROR_OK;
    return gNetwork.dns;
  }
};
static NetworkInterface gInterface;

enum { LinkON = 1, LinkOFF = 2 };
struct HostEthernet {
  NetworkInterface *getNetwork() { return gNetwork.interface ? &gInterface : nullptr; }
  int linkStatus() { return gNetwork.link ? LinkON : LinkOFF; }
};
static HostEthernet Ethernet;

struct TCPSocket {
  bool opened = false, connected = false, blocking = true, reset = false;
  TCPSocket() { ++gSockets; }
  ~TCPSocket() {
    CHECK(!opened);
    --gSockets;
  }
  nsapi_error_t open(NetworkInterface *network) {
    CHECK(network == &gInterface);
    opened = gNetwork.open == NSAPI_ERROR_OK;
    return gNetwork.open;
  }
  nsapi_error_t connect(const SocketAddress &address) {
    CHECK(opened && address.known && address.port == 443);
    // The stack holds a connect for as long as it likes, and nothing serves the watchdog meanwhile.
    CHECK(gGuardOn);
    delay(gNetwork.connectMs);
    connected = gNetwork.connect == NSAPI_ERROR_OK;
    return gNetwork.connect;
  }
  int setsockopt(int level, int name, const void *value, unsigned size) {
    CHECK(level == NSAPI_SOCKET && name == NSAPI_LINGER && size == 2 * sizeof(int));
    const int *linger = static_cast<const int *>(value);
    reset = linger[0] == 1 && linger[1] == 0;
    return 0;
  }
  void set_blocking(bool on) { blocking = on; }
  nsapi_error_t close() {
    // A close that waits for the other side can hold the board for a minute.
    CHECK(reset && !blocking);
    if (!opened) {
      return NSAPI_ERROR_NO_SOCKET;
    }
    opened = connected = false;
    return NSAPI_ERROR_OK;
  }
};

struct mbedtls_ssl_config {
  int authmode = MBEDTLS_SSL_VERIFY_REQUIRED;
};
static void mbedtls_ssl_conf_authmode(mbedtls_ssl_config *config, int mode) { config->authmode = mode; }

class TLSSocketWrapper {
 public:
  enum control_transport { TRANSPORT_KEEP, TRANSPORT_CONNECT_AND_CLOSE };

  TLSSocketWrapper(TCPSocket *transport, const char *hostname, control_transport control) : tcp_(transport) {
    CHECK_TEXT(hostname, "api.weather.gov");
    CHECK(control == TRANSPORT_KEEP && transport->connected);
    ++gSockets;
  }
  ~TLSSocketWrapper() {
    // Its close would send the other side a word, and wait: the TCP socket is closed before.
    CHECK(!tcp_->opened);
    --gSockets;
  }
  mbedtls_ssl_config *get_ssl_config() { return gNetwork.config ? &config_ : nullptr; }
  void set_timeout(int ms) { timeout_ = ms; }

  nsapi_error_t connect() {
    CHECK(timeout_ == 0 && config_.authmode == MBEDTLS_SSL_VERIFY_NONE);
    tick();
    if (!started_) {
      started_ = true;
      startedAt_ = gMicros;
      return wait(NSAPI_ERROR_IN_PROGRESS);
    }
    if (gNetwork.handshakeMs == kNever || gMicros - startedAt_ < 1000ULL * gNetwork.handshakeMs) {
      return wait(NSAPI_ERROR_ALREADY);
    }
    done_ = gNetwork.handshake == NSAPI_ERROR_IS_CONNECTED || gNetwork.handshake == NSAPI_ERROR_OK;
    return gNetwork.handshake;
  }

  nsapi_size_or_error_t send(const void *data, nsapi_size_t size) {
    CHECK(done_ && size > 0);
    tick();
    if (gNetwork.send != NSAPI_ERROR_OK) {
      return gNetwork.send;
    }
    // A call that would block has to be made again with the same bytes.
    CHECK(waited_ == 0 || (waitedFor_ == data && waitedSize_ == size));
    if (waited_ < gNetwork.sendWaits) {
      ++waited_;
      waitedFor_ = data;
      waitedSize_ = size;
      return wait(NSAPI_ERROR_WOULD_BLOCK);
    }
    waited_ = 0;
    const size_t piece = size < gNetwork.sendPiece ? size : gNetwork.sendPiece;
    request_.append(static_cast<const char *>(data), piece);
    return (int)piece;
  }

  nsapi_size_or_error_t recv(void *out, nsapi_size_t size) {
    CHECK(done_);
    if (!asked_) {
      asked_ = true;
      askedAt_ = gMicros;
      gRequestText = request_;
      CHECK(request_.size() > 4 && request_.compare(request_.size() - 4, 4, "\r\n\r\n") == 0);
      const std::string line = request_.substr(0, request_.find("\r\n"));
      CHECK(line.compare(0, 4, "GET ") == 0 && line.size() > 13 && line.substr(line.size() - 9) == " HTTP/1.1");
      const std::string path = line.substr(4, line.size() - 13);
      gRequests.push_back({testSeconds(), path});
      if (gCrash) {
        throw Crashed();
      }
      answer_ = gServe ? gServe(path) : "";
    }
    tick();
    const uint64_t packets = (gMicros - askedAt_) / (1000ULL * gNetwork.packetMs);
    size_t here = packets * gNetwork.packet < answer_.size() ? (size_t)packets * gNetwork.packet : answer_.size();
    if (gNetwork.lostAfter >= 0 && here >= (size_t)gNetwork.lostAfter) {
      here = (size_t)gNetwork.lostAfter;
      if (taken_ >= here) {
        return NSAPI_ERROR_DEVICE_ERROR;
      }
    }
    if (taken_ >= here) {
      return taken_ >= answer_.size() && gNetwork.closes ? 0 : wait(NSAPI_ERROR_WOULD_BLOCK);
    }
    const size_t n = here - taken_ < size ? here - taken_ : size;
    memcpy(out, answer_.data() + taken_, n);
    taken_ += n;
    gMicros += n;  // a microsecond a byte to decrypt and parse it
    return (int)n;
  }

 private:
  void tick() {
    CHECK(gDelays != blockedAt_);  // no call follows one that would have blocked without a pause between
    gMicros += 20;
  }
  int wait(int error) {
    blockedAt_ = gDelays;
    return error;
  }

  TCPSocket *tcp_;
  mbedtls_ssl_config config_;
  int timeout_ = -1;
  bool started_ = false, done_ = false, asked_ = false;
  uint64_t startedAt_ = 0, askedAt_ = 0;
  unsigned blockedAt_ = kNever;
  unsigned waited_ = 0;
  const void *waitedFor_ = nullptr;
  nsapi_size_t waitedSize_ = 0;
  std::string request_, answer_;
  size_t taken_ = 0;
};

// ---------------------------------------------------------------------------------------------
// The rest of the sketch
// ---------------------------------------------------------------------------------------------

static double gClockAtStart = 0.0;  // UTC seconds at the test's start; 0 for a server without the time
static double currentEpoch() { return gClockAtStart <= 0.0 ? 0.0 : gClockAtStart + testSeconds(); }

static bool gDfuInProgress = false;
static bool gNotecardAvailable = true;
static bool gClientMetadataDirty = false;

#define TEMPERATURE_UNAVAILABLE -999.0f

struct Note {
  double at;
  std::string uid;
};
static std::vector<Note> gNotes;   // the notes to clients, asking for their location,
static bool gNotesFail = false;    // and whether the Notecard takes none
static unsigned gNotesFailed = 0;  // ... of so many tries
static bool sendLocationRequest(const char *uid) {
  CHECK(gNotecardAvailable);
  gNotesFailed += gNotesFail ? 1 : 0;
  if (!gNotesFail) {
    gNotes.push_back({testSeconds(), uid});
  }
  return !gNotesFail;
}

static size_t copyText(char *out, const char *text, size_t size) {
  const size_t length = strlen(text);
  if (size > 0) {
    const size_t n = length < size ? length : size - 1;
    memcpy(out, text, n);
    out[n] = '\0';
  }
  return length;
}
#define strlcpy copyText

static bool isValidClientUid(const char *uid) { return strncmp(uid, "dev:", 4) == 0; }

// The file of the clients' metadata.
#define FILESYSTEM_AVAILABLE
#define ARDUINO_OPTA
static const bool mbedFS = true;
enum { STORE_METADATA, STORE_COUNT };
enum { TANKALARM_STORED_NONE, TANKALARM_STORED_READ };
enum { TANKALARM_STORED_LOAD_ATTEMPTS = 5 };
static int gStored[STORE_COUNT];
static std::string gMetadataFile;
static unsigned gMetadataSaves = 0;  // how often the file was written
static bool storeFits(int, size_t length) { return length < 16384; }
static bool storeMaySave(int) { return true; }
static bool loadStoreJson(int store, JsonDocument &doc, uint8_t, bool wantArray) {
  CHECK(store == STORE_METADATA && wantArray);
  return deserializeJson(doc, gMetadataFile) == DeserializationError::Ok;
}
static bool posix_write_file(const char *path, const char *text, size_t length) {
  CHECK_TEXT(path, "/fs/client_metadata.json");
  gMetadataFile.assign(text, length);
  ++gMetadataSaves;
  return true;
}

// The lifted code's longs have 32 bits here as on the Opta, so that its clock arithmetic wraps as
// it does there. (A format's %lu then stands for an int: what is written for it is not looked at.)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat"
#define long int
#include <weather_service_defines.inc>
static void transferGuardBegin();  // NwsConnection's
static void transferGuardEnd();
#include <weather_service_blocks.inc>

static PanelClient gPanelClients[MAX_CLIENT_METADATA];
static uint8_t gPanelClientCount = 0;
static ClientMetadata gClientMetadata[MAX_CLIENT_METADATA];
static uint8_t gClientMetadataCount = 0;

// The table never gives a client's place to another here: that is not this suite's to test.
static ClientMetadata *findOrCreateClientMetadata(const char *uid);

// The History page's outdoor temperature (NwsTemperature.h, tests/host/nws_temp): a location that
// comes asks the client's entry in its store to find its weather stations again. This suite's
// server keeps no such entries.
#define NWS_LOCATION_SAME_DEG 0.005f  // as NwsTemperature.h has it
struct NwsClientTemp {};
static bool gNwsTempDirty = false;
static NwsClientTemp *nwsWeatherSlot(const char *) { return nullptr; }
static void nwsNoteMoved(NwsClientTemp &, double) {}
static void nwsNoteLocationChanged(NwsClientTemp &) {}

#include <weather_service_lifted.inc>
#undef long
#pragma GCC diagnostic pop

static ClientMetadata *findOrCreateClientMetadata(const char *uid) {
  ClientMetadata *meta = findClientMetadata(uid);
  if (meta == nullptr && gClientMetadataCount < MAX_CLIENT_METADATA) {
    meta = &gClientMetadata[gClientMetadataCount++];
    memset(meta, 0, sizeof(*meta));
    strlcpy(meta->clientUid, uid, sizeof(meta->clientUid));
  }
  return meta;
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

static uint32_t utc(const char *text) {
  double at = 0.0;
  if (!nwsParseIso8601(text, &at)) {
    printf("not a time: %s\n", text);
    exit(2);
  }
  return (uint32_t)at;
}

static std::string iso(uint32_t at) {
  int y, m, d;
  nwsCivilFromDays((int32_t)(at / 86400), &y, &m, &d);
  char out[40];
  snprintf(out, sizeof(out), "%04d-%02d-%02dT%02u:%02u:%02u+00:00", y, m, d, (unsigned)(at / 3600 % 24),
           (unsigned)(at / 60 % 60), (unsigned)(at % 60));
  return out;
}

static std::string http(int status, const std::string &body) {
  char head[160];
  snprintf(head, sizeof(head), "HTTP/1.1 %d %s\r\nContent-Type: application/geo+json\r\nContent-Length: %u\r\n\r\n", status,
           status == 200 ? "OK" : "Something", (unsigned)body.size());
  return head + body;
}

static const char *const kPoints = "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":47,\"gridY\":98}}";

// A forecast made at `at` for the week from six hours before it: the snow of `snowMm` in each period from
// `snowFrom` on for `snowPeriods`, a sky of `cloud` percent and air of `degrees`.
static std::string forecastBody(uint32_t at, double snowMm, uint32_t snowFrom, unsigned snowPeriods, int cloud,
                                double degrees) {
  const uint32_t from = at / 3600 * 3600 - 6 * 3600;
  std::string snow;
  for (uint32_t start = from; start < at + 4 * 86400;) {
    const uint32_t end = (start / 21600 + 1) * 21600;
    const bool falls = start >= snowFrom && start < snowFrom + snowPeriods * 21600;
    char entry[120];
    snprintf(entry, sizeof(entry), "%s{\"validTime\":\"%s/PT%uH\",\"value\":%g}", snow.empty() ? "" : ",",
             iso(start).c_str(), (unsigned)((end - start) / 3600), falls ? snowMm : 0.0);
    snow += entry;
    start = end;
  }
  char rest[400];
  snprintf(rest, sizeof(rest),
           "\"skyCover\":{\"uom\":\"wmoUnit:percent\",\"values\":[{\"validTime\":\"%s/P7DT1H\",\"value\":%d}]},"
           "\"temperature\":{\"uom\":\"wmoUnit:degC\",\"values\":[{\"validTime\":\"%s/P7DT1H\",\"value\":%g}]}",
           iso(from).c_str(), cloud, iso(from).c_str(), degrees);
  return "{\"properties\":{\"weather\":{\"values\":[{\"value\":[1,2,3]}]},\"snowfallAmount\":{\"uom\":\"wmoUnit:mm\","
         "\"values\":[" + snow + "]}," + rest + "}}";
}

static std::string mildForecast() { return forecastBody((uint32_t)currentEpoch(), 0.0, 0, 0, 75, 2.0); }

// The service as it is when it works.
static std::string goodService(const std::string &path) {
  return http(200, path.compare(0, 8, "/points/") == 0 ? kPoints : mildForecast());
}

static const char *const kSilas = "dev:860000000000001";
static const char *const kOther = "dev:860000000000002";
static const char *const kThird = "dev:860000000000003";
static const char *const kPointsPath = "/points/36.15,-95.99";
static const char *const kForecastPath = "/gridpoints/TSA/47,98";

// The server starts: RAM as it is then, but for the clients, which their files bring back.
static void startServer() {
  gStartedMicros += gMicros;
  gMicros = 0;
  gServed = 0;
  gGuardOn = false;
  gFtpGuardDepth = 0;
  gBackupOpen = false;
  gPanelWeatherMarkSought = false;
  gPanelWeatherStepMs = gFirstMillis;
  gPanelWeatherWaitMs = PANEL_WEATHER_START_MS;
  gPanelWeatherRetryMs = 0;
  gPanelWeatherFirst = 0;
  gPanelWeatherDueMs = 0;
  gPanelWeatherAskFailedMs = 0;
  gLastWebRequestMs = 0;
  for (ClientMetadata &meta : gClientMetadata) {
    meta.weatherTriedMs = 0;
  }
}

// The server restarts with nothing more saved: of the clients' metadata it has what their file has.
static void restartServer() {
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  loadClientMetadataCache();
  startServer();
}

// A new server at noon in Tulsa on 21 December 2026, that knows no client.
static void newServer() {
  gStartedMicros = gMicros = 0;
  gFirstMillis = 0;
  gClockAtStart = (double)utc("2026-12-21T18:00:00Z");
  gNetwork = Network();
  gServe = goodService;
  gCrash = false;
  gRequests.clear();
  gNotes.clear();
  gNotesFail = false;
  gNotesFailed = 0;
  gLog.clear();
  gDfuInProgress = false;
  gNotecardAvailable = true;
  gClientMetadataDirty = false;
  gMetadataFile.clear();
  gMetadataSaves = 0;
  memset(gBackup, 0, sizeof(gBackup));
  memset(gPanelClients, 0, sizeof(gPanelClients));
  gPanelClientCount = 0;
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  startServer();
}

// A solar client that the server heard of last at `heardAt`: its panel, its metadata, and where it is.
static ClientMetadata *solarClient(const char *uid, uint32_t heardAt, float latitude = 36.1539f,
                                   float longitude = -95.9929f) {
  PanelClient *client = &gPanelClients[gPanelClientCount++];
  strlcpy(client->clientUid, uid, sizeof(client->clientUid));
  client->panel.saidAt = heardAt;
  ClientMetadata *meta = findOrCreateClientMetadata(uid);
  meta->latitude = latitude;
  meta->longitude = longitude;
  meta->locationEpoch = latitude != 0.0f || longitude != 0.0f ? currentEpoch() : 0.0;
  return meta;
}

// loop() for so many seconds: the clients' notes every five seconds and this right after them. Every
// client is heard of all the while, but for those in `silent`.
static std::vector<std::string> gSilent;
static void runFor(double seconds, const std::function<void()> &pass = nullptr) {
  const double end = testSeconds() + seconds;
  while (testSeconds() < end) {
    gMicros += 5000000;
    serviceTransferWatchdog();
    for (uint8_t i = 0; i < gPanelClientCount; ++i) {
      bool heard = true;
      for (const std::string &uid : gSilent) {
        heard = heard && uid != gPanelClients[i].clientUid;
      }
      if (heard) {
        gPanelClients[i].panel.saidAt = (uint32_t)currentEpoch();
      }
    }
    if (pass) {
      pass();
    }
    servicePanelWeather();
    CHECK(gSockets == 0 && !gGuardOn && gFtpGuardDepth == 0 && gBackup[21] == 0);
  }
}

static const double kMinute = 60.0;
static const double kHour = 3600.0;
static const double kDay = 86400.0;

// The requests as text, with their times in hours and minutes of the test: "0:03 /points/...".
static std::string requestsText(size_t from = 0) {
  std::string text;
  for (size_t i = from; i < gRequests.size(); ++i) {
    const unsigned minutes = (unsigned)(gRequests[i].at / 60.0);
    char line[120];
    snprintf(line, sizeof(line), "%s%u:%02u %s", text.empty() ? "" : ", ", minutes / 60, minutes % 60,
             gRequests[i].path.c_str());
    text += line;
  }
  return text;
}

static bool logged(const char *level, const char *text) {
  for (const LogLine &line : gLog) {
    if (line.level == level && line.text.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------------------------
// One request
// ---------------------------------------------------------------------------------------------

struct Outcome {
  int status;
  bool whole;
  double seconds;
  std::string answer;
};

static Outcome request(const char *path = kPointsPath) {
  JsonDocument filter;
  JsonDocument doc;
  DeserializationError error;
  panelweather::pointsFilter(&filter);
  doc["before"] = 1;
  gLongestUnserved[0] = gLongestUnserved[1] = 0;
  gServed = gMicros;
  const double at = testSeconds();
  Outcome outcome;
  outcome.status = nwsHttpsGetJson(path, filter, doc, error);
  outcome.whole = error == DeserializationError::Ok;
  outcome.seconds = testSeconds() - at;
  serializeJson(doc["properties"], outcome.answer);
  // Whatever came of it: the sockets are gone, the guard is off, and the watchdog was served within
  // a second but for the calls that the stack holds, under the guard.
  CHECK(gSockets == 0 && !gGuardOn && gFtpGuardDepth == 0);
  CHECK(gLongestUnserved[0] < 1000000);
  CHECK(gLongestUnserved[1] <= 1000ULL * (gNetwork.dnsMs > gNetwork.connectMs ? gNetwork.dnsMs : gNetwork.connectMs) + 1000000);
  return outcome;
}

static void testGoodRequest() {
  newServer();
  Outcome out = request();
  CHECK(out.status == 200 && out.whole);
  CHECK_TEXT(out.answer, "{\"gridId\":\"TSA\",\"gridX\":47,\"gridY\":98}");
  CHECK_TEXT(gRequestText,
             "GET /points/36.15,-95.99 HTTP/1.1\r\nHost: api.weather.gov\r\n"
             "User-Agent: remote-site-monitor/1.0 (solar panel weather check)\r\nAccept: application/geo+json\r\n"
             "Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
  CHECK(out.seconds > 0.9 && out.seconds < 1.2);
  CHECK(gLog.size() == 1 && logged("info", "GET /points/36.15,-95.99: HTTP 200 in "));

  // A forecast of the size of the service's (about 300 KB), over a line with 100 ms to and from it and
  // 2 KB at a time: three quarters of the time that a request is given (NWS_REQUEST_BUDGET_MS).
  gNetwork.packet = 2144;
  gNetwork.packetMs = 100;
  gServe = [](const std::string &) {
    return http(200, "{\"other\":\"" + std::string(300000, 'x') + "\"," + std::string(kPoints).substr(1));
  };
  out = request();
  CHECK(out.status == 200 && out.whole && out.seconds > 14.0 && out.seconds < 16.0);
  CHECK_TEXT(out.answer, "{\"gridId\":\"TSA\",\"gridX\":47,\"gridY\":98}");

  // The limit on an answer's length (NWS_HTTP_BODY_MAX) has room for one with an entry for each
  // hour in every layer that the service filled in December 2026 (about 840 KB), here over a line
  // as fast as the server's own. A longer one than the limit is not taken for a whole one.
  gNetwork.packet = 8192;
  gNetwork.packetMs = 10;
  gServe = [](const std::string &) {
    return http(200, "{\"other\":\"" + std::string(840000, 'x') + "\"," + std::string(kPoints).substr(1));
  };
  out = request();
  CHECK(out.status == 200 && out.whole && out.seconds < 3.0);
  CHECK_TEXT(out.answer, "{\"gridId\":\"TSA\",\"gridX\":47,\"gridY\":98}");
  CHECK(!logged("warn", ": HTTP 200, incomplete in "));
  gServe = [](const std::string &) {
    return http(200, "{\"other\":\"" + std::string(1100000, 'x') + "\"," + std::string(kPoints).substr(1));
  };
  out = request();
  CHECK(out.status == 200 && !out.whole && out.seconds < 3.0);
  CHECK(logged("warn", ": HTTP 200, incomplete in "));

  // The answer is there at its end, whether or not the service closes the connection.
  gNetwork = Network();
  gNetwork.closes = false;
  gServe = goodService;
  out = request();
  CHECK(out.status == 200 && out.whole && out.seconds < 1.2);
  // One that names no length ends with the connection.
  gServe = [](const std::string &) { return std::string("HTTP/1.1 200 OK\r\n\r\n") + kPoints; };
  gNetwork.closes = true;
  CHECK(request().whole);
  // ... in order: where it is lost instead, or stays open, more may have been to come.
  gNetwork.lostAfter = (long)gServe("").size();
  out = request();
  CHECK(out.status == 200 && !out.whole && out.seconds < 1.2);
  gNetwork.lostAfter = -1;
  gNetwork.closes = false;
  out = request();
  CHECK(out.status == 200 && !out.whole && out.seconds > 19.9 && out.seconds < 20.1);
}

static void testFailedRequests() {
  // What fails before an answer: no status, and no waiting beyond what the stack itself takes.
  const struct {
    const char *what;
    std::function<void()> set;
    double atMost;  // seconds
  } kNoAnswer[] = {
      {"no interface", [] { gNetwork.interface = false; }, 0.1},
      {"no address", [] { gNetwork.dns = NSAPI_ERROR_DNS_FAILURE; gNetwork.dnsMs = 15000; }, 15.1},
      {"no socket", [] { gNetwork.open = NSAPI_ERROR_NO_SOCKET; }, 0.2},
      {"no connection", [] { gNetwork.connect = NSAPI_ERROR_CONNECTION_TIMEOUT; gNetwork.connectMs = 31000; }, 31.2},
      {"no memory for TLS", [] { gNetwork.config = false; }, 0.2},
      {"TLS refused", [] { gNetwork.handshake = NSAPI_ERROR_AUTH_FAILURE; }, 1.2},
      {"TLS without an end", [] { gNetwork.handshakeMs = kNever; }, 20.1},
      {"the request refused", [] { gNetwork.send = NSAPI_ERROR_DEVICE_ERROR; }, 1.2},
      {"nothing sent", [] { gNetwork.sendPiece = 0; }, 1.2},
      {"the request held up", [] { gNetwork.sendWaits = kNever; }, 20.1},
      {"closed without a word", [] { gServe = [](const std::string &) { return std::string(); }; }, 1.2},
      {"no word at all", [] { gServe = [](const std::string &) { return std::string(); }; gNetwork.closes = false; }, 20.1},
      {"lost in the head", [] { gNetwork.lostAfter = 30; }, 1.2},
      {"half a head", [] { gServe = [](const std::string &) { return std::string("HTTP/1.1 200 OK\r\nConte"); }; }, 1.2},
      {"a head without an end",
       [] {
         gServe = [](const std::string &) { return "HTTP/1.1 200 OK\r\nX: " + std::string(40000000, 'x'); };
         gNetwork.packet = 1000000;
         gNetwork.packetMs = 1;
       },
       20.1},
  };
  for (const auto &failure : kNoAnswer) {
    newServer();
    failure.set();
    const Outcome out = request();
    if (out.status != NWS_GET_NETWORK || out.whole || out.answer != "null" || out.seconds > failure.atMost) {
      printf("  %s: %d after %.2f s\n", failure.what, out.status, out.seconds);
    }
    CHECK(out.status == NWS_GET_NETWORK && !out.whole && out.seconds <= failure.atMost);
    CHECK_TEXT(out.answer, "null");
    CHECK(gLog.size() == 1 && logged("warn", "GET /points/36.15,-95.99: no answer in "));
  }

  // An answer that is no HTTP.
  newServer();
  gServe = [](const std::string &) { return std::string("SSH-2.0-OpenSSH_9.6\r\n\r\n"); };
  CHECK(request().status == NWS_GET_BAD_RESPONSE);
  CHECK(logged("warn", ": not HTTP in "));

  // Another status: its body is not read.
  const int kStatuses[] = {301, 403, 404, 429, 500, 503};
  for (int status : kStatuses) {
    newServer();
    gServe = [status](const std::string &) { return http(status, kPoints); };
    const Outcome out = request();
    CHECK(out.status == status && !out.whole);
    char line[80];
    snprintf(line, sizeof(line), ": HTTP %d in ", status);
    CHECK(gLog.size() == 1 && logged("warn", line));
  }

  // A 200 whose body does not come whole, or that is no JSON.
  const struct {
    const char *what;
    std::function<void()> set;
    double atMost;
  } kNotWhole[] = {
      {"lost in the body", [] { gNetwork.lostAfter = 120; }, 1.2},
      {"cut short",
       [] {
         gServe = [](const std::string &) {
           return std::string("HTTP/1.1 200 OK\r\nContent-Length: 500\r\n\r\n") + kPoints;
         };
       },
       1.2},
      {"no JSON", [] { gServe = [](const std::string &) { return http(200, "{\"properties\":{\"gridId\":<b>}}"); }; }, 1.2},
      {"no body", [] { gServe = [](const std::string &) { return http(200, ""); }; }, 1.2},
      {"a byte a second", [] { gNetwork.packet = 1; gNetwork.packetMs = 1000; }, 20.1},
      {"a body without an end",
       [] {
         gServe = [](const std::string &) { return "HTTP/1.1 200 OK\r\n\r\n{\"a\":\"" + std::string(3000000, 'x'); };
         gNetwork.packet = 100000;
       },
       2.5},  // given up at half a megabyte
  };
  for (const auto &failure : kNotWhole) {
    newServer();
    failure.set();
    const Outcome out = request();
    const bool slowHead = strcmp(failure.what, "a byte a second") == 0;  // ... of which not even the head is there
    if (out.status != (slowHead ? NWS_GET_NETWORK : 200) || out.whole || out.seconds > failure.atMost) {
      printf("  %s: %d after %.2f s\n", failure.what, out.status, out.seconds);
    }
    CHECK(out.status == (slowHead ? NWS_GET_NETWORK : 200) && !out.whole && out.seconds <= failure.atMost);
    CHECK(gLog.size() == 1 && logged("warn", slowHead ? ": no answer in " : ": HTTP 200, incomplete in "));
  }
}

// ---------------------------------------------------------------------------------------------
// Which request when
// ---------------------------------------------------------------------------------------------

static void testSchedule() {
  // A client whose location is known: its cell three minutes after the start, the forecast a minute
  // later, and then every six hours.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0);
  // (Each answer that was of use is one to save.)
  runFor(3 * kMinute + 30.0);
  CHECK(gRequests.size() == 1 && gClientMetadataDirty);
  gClientMetadataDirty = false;
  runFor(kMinute);
  CHECK(gRequests.size() == 2 && gClientMetadataDirty);
  // The log has a line for each, and the record that the forecast left.
  CHECK(gLog.size() == 3 && silas->weather[0] != '\0');
  CHECK(logged("info", (std::string("record of ") + kSilas + ": " + silas->weather).c_str()));
  runFor(29 * kHour);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 0:04 /gridpoints/TSA/47,98, 6:04 /gridpoints/TSA/47,98, "
             "12:04 /gridpoints/TSA/47,98, 18:04 /gridpoints/TSA/47,98, 24:04 /gridpoints/TSA/47,98");
  CHECK(gNotes.empty());
  CHECK(silas->nwsGridValid && strcmp(silas->nwsGridOffice, "TSA") == 0 && silas->nwsGridX == 47 && silas->nwsGridY == 98);
  // What the forecasts said, for an alarm of the last day and of the last ten hours.
  panelday::AlertWeather weather;
  const uint32_t at = (uint32_t)currentEpoch();
  panelweather::weatherOf(silas->weather, at, 26, at - 26 * 3600, silas->longitude, &weather);
  CHECK(weather.snow == panelday::WEATHER_NO_SNOW && weather.sky != nullptr);
  CHECK_TEXT(weather.sky ? weather.sky : "", "mostly cloudy");

  // Another start: the cell is known, and the forecast is asked for again.
  gRequests.clear();
  gStartedMicros = gMicros = 0;
  startServer();
  runFor(7 * kHour);
  CHECK_TEXT(requestsText(), "0:03 /gridpoints/TSA/47,98, 6:03 /gridpoints/TSA/47,98");

  // Nobody to ask for: nothing is asked.
  newServer();
  findOrCreateClientMetadata(kSilas)->latitude = 36.0f;  // a client without a solar panel
  runFor(kDay);
  CHECK(gRequests.empty() && gNotes.empty() && gLog.empty());

  // Several clients: a step a minute, and none is asked for more often for the others' sake. One in
  // the table of panels without metadata, and one that has not been heard of for three days, are
  // passed over.
  newServer();
  solarClient(kSilas, 0);
  solarClient(kOther, 0, 39.7392f, -104.9903f);
  solarClient(kThird, 0, 61.2176f, -149.8997f);
  strlcpy(gPanelClients[gPanelClientCount++].clientUid, "dev:860000000000009", 48);
  gSilent = {kThird};
  gPanelClients[2].panel.saidAt = (uint32_t)currentEpoch() - 2 * 86400;
  gServe = [](const std::string &path) {
    if (path == "/points/39.74,-104.99") {
      return http(200, "{\"properties\":{\"gridId\":\"BOU\",\"gridX\":62,\"gridY\":60}}");
    }
    if (path == "/points/61.22,-149.9") {
      return http(200, "{\"properties\":{\"gridId\":\"AER\",\"gridX\":143,\"gridY\":236}}");
    }
    return goodService(path);
  };
  runFor(36 * kHour);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 0:04 /gridpoints/TSA/47,98, 0:05 /points/39.74,-104.99, "
             "0:06 /gridpoints/BOU/62,60, 0:07 /points/61.22,-149.9, 0:08 /gridpoints/AER/143,236, "
             "6:04 /gridpoints/TSA/47,98, 6:06 /gridpoints/BOU/62,60, 6:08 /gridpoints/AER/143,236, "
             "12:04 /gridpoints/TSA/47,98, 12:06 /gridpoints/BOU/62,60, 12:08 /gridpoints/AER/143,236, "
             "18:04 /gridpoints/TSA/47,98, 18:06 /gridpoints/BOU/62,60, 18:08 /gridpoints/AER/143,236, "
             "24:04 /gridpoints/TSA/47,98, 24:06 /gridpoints/BOU/62,60, "
             "30:04 /gridpoints/TSA/47,98, 30:06 /gridpoints/BOU/62,60");
  gSilent.clear();

  // Twenty clients that all come up at once: a request a minute, and each its share.
  newServer();
  for (int i = 0; i < MAX_CLIENT_METADATA; ++i) {
    char uid[48];
    snprintf(uid, sizeof(uid), "dev:86000000000%04d", i);
    solarClient(uid, 0, 30.0f + (float)i, -100.0f);
  }
  runFor(kDay - 1.0);
  CHECK(gRequests.size() == 20 + 4 * 20);
  double closest = kDay;
  for (size_t i = 1; i < gRequests.size(); ++i) {
    closest = fmin(closest, gRequests[i].at - gRequests[i - 1].at);
  }
  CHECK(closest >= kMinute);

  // The clock of millis() starts over in the third hour: nothing comes sooner or later for it.
  newServer();
  gFirstMillis = 0xFFFFFFFFu - 9000000u;
  startServer();
  solarClient(kSilas, 0);
  runFor(13 * kHour);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 0:04 /gridpoints/TSA/47,98, 6:04 /gridpoints/TSA/47,98, "
             "12:04 /gridpoints/TSA/47,98");
}

static void testLocations() {
  // A client whose location is not known is asked for it once a day, until it answers.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0, 0.0f, 0.0f);
  runFor(3 * kDay);
  CHECK(gRequests.empty() && gNotes.size() == 3 && silas->weatherTriedMs == 0);
  CHECK(gMetadataSaves == 3);  // one with each note, and none for a step without one
  for (size_t i = 0; i < gNotes.size(); ++i) {
    CHECK_TEXT(gNotes[i].uid, kSilas);
    CHECK(fabs(gNotes[i].at - 180.0 - (double)i * kDay) < 60.0);
  }
  CHECK(silas->locationAskedEpoch > 0.0 && gClientMetadataDirty && logged("info", "asked dev:860000000000001 for its location"));
  JsonDocument answer;
  deserializeJson(answer, "{\"client\":\"dev:860000000000001\",\"valid\":true,\"lat\":36.1539,\"lon\":-95.9929}");
  handleLocationResponse(answer, currentEpoch());
  const double answeredAt = testSeconds();
  runFor(29 * kDay);
  CHECK(gNotes.size() == 3 && gRequests.size() == 1 + 29 * 4);
  CHECK_TEXT(gRequests.empty() ? "" : gRequests[0].path, kPointsPath);
  CHECK(!gRequests.empty() && gRequests[0].at - answeredAt < 10.0);
  // When it is 30 days old it is asked for again: the forecasts go on meanwhile, and after an answer
  // from the same place the cell is looked up again when the next forecast is due.
  runFor(3 * kDay);
  CHECK(gNotes.size() == 5);
  const std::string before = silas->weather;
  handleLocationResponse(answer, currentEpoch());
  CHECK_TEXT(silas->weather, before);
  CHECK(!silas->nwsGridValid);
  const size_t had = gRequests.size();
  runFor(12 * kHour);
  CHECK(gNotes.size() == 5 && gRequests.size() >= had + 3);
  CHECK_TEXT(gRequests[had].path, kPointsPath);
  CHECK_TEXT(gRequests[had + 1].path, kForecastPath);
  CHECK_TEXT(gRequests[had + 2].path, kForecastPath);
  CHECK(gRequests[had].at - gRequests[had - 1].at >= 6 * kHour);

  // A day counts from a note that went out: with the Notecard away none is tried, and one that it did
  // not take is tried again an hour later. The other clients' forecasts go on.
  newServer();
  solarClient(kSilas, 0, 0.0f, 0.0f);
  solarClient(kOther, 0);
  gNotecardAvailable = false;
  runFor(6 * kHour);
  CHECK(gNotes.empty() && gRequests.size() == 2);
  gNotecardAvailable = true;
  gNotesFail = true;
  runFor(12 * kHour);
  CHECK(gNotes.empty() && gNotesFailed >= 11 && gNotesFailed <= 12 && gRequests.size() == 4);
  CHECK(findClientMetadata(kSilas)->locationAskedEpoch == 0.0 && gMetadataSaves == 0);
  gNotesFail = false;
  runFor(12 * kHour);
  CHECK(gNotes.size() == 1 && gRequests.size() == 6);
  // ... also over a restart, as the time of the last note is saved.
  restartServer();
  CHECK(gClientMetadataCount == 2);
  runFor(6 * kHour);
  CHECK(gNotes.size() == 1);
  runFor(12 * kHour);
  CHECK(gNotes.size() == 2);

  // It is saved with the note, and not with the next periodic save of the clients' metadata: a
  // restart in between would have the server ask again. (On the board the restart for a link that
  // had not come up since the start came two minutes after the note, and before that save: a second
  // note went out three minutes after it.)
  newServer();
  solarClient(kSilas, 0, 0.0f, 0.0f);
  saveClientMetadataCache();  // the file as it was: the client, and nothing of a note
  CHECK(gMetadataFile.find("\"c\":\"dev:860000000000001\"") != std::string::npos);
  CHECK(gMetadataFile.find("\"la\":") == std::string::npos);
  runFor(5 * kMinute);
  CHECK(gNotes.size() == 1 && gMetadataFile.find("\"la\":") != std::string::npos);
  restartServer();
  CHECK(gClientMetadataCount == 1 && findClientMetadata(kSilas) != nullptr &&
        findClientMetadata(kSilas)->locationAskedEpoch > 0.0);
  runFor(23 * kHour);
  CHECK(gNotes.size() == 1);
  runFor(2 * kHour);
  CHECK(gNotes.size() == 2);
  // ... and so over six such restarts in a row, as of a server that has no network.
  newServer();
  solarClient(kSilas, 0, 0.0f, 0.0f);
  solarClient(kOther, 0, 0.0f, 0.0f);
  saveClientMetadataCache();
  for (int i = 0; i < 6; ++i) {
    runFor(5 * kMinute);
    restartServer();
  }
  runFor(kHour);
  CHECK(gNotes.size() == 2 && gNotes[0].uid == kSilas && gNotes[1].uid == kOther);

  // Two clients: both are asked, the one after the other.
  newServer();
  solarClient(kSilas, 0, 0.0f, 0.0f);
  solarClient(kOther, 0, 0.0f, 0.0f);
  runFor(kHour);
  CHECK(gNotes.size() == 2 && gNotes[0].uid == kSilas && gNotes[1].uid == kOther);
  CHECK(gNotes.size() < 2 || gNotes[1].at - gNotes[0].at >= kMinute);

  // An answer that is of no use changes nothing.
  const char *const kUseless[] = {
      "{\"client\":\"dev:860000000000001\",\"valid\":false,\"error\":\"no fix\"}",
      "{\"client\":\"dev:860000000000001\",\"valid\":true,\"lat\":91,\"lon\":0}",
      "{\"valid\":true,\"lat\":36,\"lon\":-96}",
  };
  for (const char *text : kUseless) {
    JsonDocument useless;
    deserializeJson(useless, text);
    handleLocationResponse(useless, currentEpoch());
    CHECK(findClientMetadata(kSilas)->latitude == 0.0f && gClientMetadataCount == 2);
  }

  // Another place, to the west or to the south: what was forecast for the old one is dropped, and the
  // new one's comes at once.
  newServer();
  silas = solarClient(kSilas, 0);
  runFor(kHour);
  const struct {
    const char *answer;
    const char *path;
  } kMoves[] = {
      {"{\"client\":\"dev:860000000000001\",\"valid\":true,\"lat\":36.1539,\"lon\":-96.30}", "/points/36.15,-96.3"},
      {"{\"client\":\"dev:860000000000001\",\"valid\":true,\"lat\":35.80,\"lon\":-96.30}", "/points/35.8,-96.3"},
  };
  for (const auto &move : kMoves) {
    const size_t asked = gRequests.size();
    CHECK(silas->weather[0] != '\0');
    JsonDocument moved;
    deserializeJson(moved, move.answer);
    handleLocationResponse(moved, currentEpoch());
    CHECK_TEXT(silas->weather, "");
    runFor(2 * kMinute);
    CHECK(gRequests.size() == asked + 2 && silas->weather[0] != '\0');
    CHECK_TEXT(gRequests.size() > asked ? gRequests[asked].path : "", move.path);
  }
}

static void testNoAnswers() {
  // Without an answer the next request waits an hour, then two, and so on up to a day. A client's turn
  // is not used up by it.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0);
  gNetwork.connect = NSAPI_ERROR_CONNECTION_TIMEOUT;
  unsigned tries = 0;
  double last = 0.0;
  std::string waits;
  runFor(6 * kDay, [&] {
    if (gLog.size() / 2 > tries) {
      ++tries;
      char wait[32];
      snprintf(wait, sizeof(wait), "%s%.0f", waits.empty() ? "" : " ", (testSeconds() - last) / kHour);
      waits += wait;
      last = testSeconds();
    }
  });
  CHECK_TEXT(waits, "0 1 2 4 8 16 24 24 24 24");
  CHECK(silas->weatherTriedMs == 0 && gRequests.empty() && logged("warn", "no request for "));
  // The line is back: the cell and, a minute later, the forecast. After that an hour comes first again.
  gNetwork = Network();
  runFor(kDay + kHour);
  CHECK(gRequests.size() >= 2 && silas->weather[0] != '\0');
  CHECK(gRequests.size() < 2 || gRequests[1].at - gRequests[0].at < 70.0);
  CHECK(gPanelWeatherRetryMs == 0);
  gNetwork.dns = NSAPI_ERROR_DNS_FAILURE;
  gLog.clear();
  while (gLog.empty()) {
    runFor(kMinute);
  }
  CHECK(gPanelWeatherRetryMs == PANEL_WEATHER_RETRY_MS && logged("warn", "no request for 1 h"));

  // The look-up of the cell answers and the forecast never does: the wait grows all the same.
  newServer();
  silas = solarClient(kSilas, 0);
  gServe = [](const std::string &path) {
    return path.compare(0, 8, "/points/") == 0 ? http(200, kPoints) : std::string();
  };
  runFor(3 * kDay);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 0:04 /gridpoints/TSA/47,98, 1:04 /gridpoints/TSA/47,98, "
             "3:04 /gridpoints/TSA/47,98, 7:04 /gridpoints/TSA/47,98, 15:04 /gridpoints/TSA/47,98, "
             "31:04 /gridpoints/TSA/47,98, 55:04 /gridpoints/TSA/47,98");
  CHECK_TEXT(silas->weather, "");
  // ... also from where it stood when the look-up was answered at last.
  newServer();
  solarClient(kSilas, 0);
  gServe = [](const std::string &path) {
    return path.compare(0, 8, "/points/") == 0 && testSeconds() > 5 * kHour ? http(200, kPoints) : std::string();
  };
  runFor(20 * kHour);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 1:03 /points/36.15,-95.99, 3:03 /points/36.15,-95.99, "
             "7:03 /points/36.15,-95.99, 7:04 /gridpoints/TSA/47,98, 15:04 /gridpoints/TSA/47,98");
}

static void testOneWithoutAnswers() {
  // The service closes the connection on every request for one client's place, and works for the
  // others'. That client's turn comes round between theirs; it keeps none of them from their
  // forecasts, nor a third one from the note that asks for its location, or from its forecast then.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0);
  ClientMetadata *other = solarClient(kOther, 0, 39.7392f, -104.9903f);
  ClientMetadata *third = solarClient(kThird, 0, 0.0f, 0.0f);
  gServe = [](const std::string &path) {
    if (path == "/points/39.74,-104.99") {
      return http(200, "{\"properties\":{\"gridId\":\"BOU\",\"gridX\":62,\"gridY\":60}}");
    }
    if (path == "/points/61.22,-149.9") {
      return http(200, "{\"properties\":{\"gridId\":\"AER\",\"gridX\":143,\"gridY\":236}}");
    }
    return path == kPointsPath ? std::string() : http(200, mildForecast());
  };
  runFor(30 * kMinute);
  CHECK(gNotes.size() == 1 && gNotes[0].uid == kThird);
  CHECK_TEXT(requestsText(), "0:04 /points/36.15,-95.99");
  JsonDocument answer;
  deserializeJson(answer, "{\"client\":\"dev:860000000000003\",\"valid\":true,\"lat\":61.2176,\"lon\":-149.8997}");
  handleLocationResponse(answer, currentEpoch());
  runFor(14 * kHour);
  CHECK_TEXT(requestsText(1),
             "1:04 /points/39.74,-104.99, 1:05 /gridpoints/BOU/62,60, 1:06 /points/61.22,-149.9, "
             "1:07 /gridpoints/AER/143,236, 1:08 /points/36.15,-95.99, 2:08 /points/36.15,-95.99, "
             "4:08 /points/36.15,-95.99, 8:08 /gridpoints/BOU/62,60, 8:09 /gridpoints/AER/143,236, "
             "8:10 /points/36.15,-95.99, 9:10 /points/36.15,-95.99, 11:10 /points/36.15,-95.99");
  CHECK_TEXT(silas->weather, "");
  CHECK(other->weather[0] != '\0' && third->weather[0] != '\0');

  // No answer for anybody: each has its turn, and the waits are those of one.
  newServer();
  solarClient(kSilas, 0);
  solarClient(kOther, 0, 39.7392f, -104.9903f);
  solarClient(kThird, 0, 61.2176f, -149.8997f);
  gServe = [](const std::string &) { return std::string(); };
  runFor(4 * kDay);
  CHECK_TEXT(requestsText(),
             "0:03 /points/36.15,-95.99, 1:03 /points/39.74,-104.99, 3:03 /points/61.22,-149.9, "
             "7:03 /points/36.15,-95.99, 15:03 /points/39.74,-104.99, 31:03 /points/61.22,-149.9, "
             "55:03 /points/36.15,-95.99, 79:03 /points/39.74,-104.99");
  // ... also when the one after the last was the table's last, and then the table is shorter.
  gPanelClientCount = 1;
  const size_t had = gRequests.size();
  runFor(kDay + kHour);
  CHECK_TEXT(gRequests.size() > had ? gRequests[had].path : "", kPointsPath);
}

static void testAnswersOfNoUse() {
  // A place that the service has no cell for (outside the United States): asked again six hours later.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0, 51.5f, -0.12f);
  gServe = [](const std::string &) { return http(404, "{}"); };
  runFor(13 * kHour);
  CHECK_TEXT(requestsText(), "0:03 /points/51.5,-0.12, 6:03 /points/51.5,-0.12, 12:03 /points/51.5,-0.12");
  CHECK(gPanelWeatherRetryMs == 0 && !silas->nwsGridValid);

  // An answer without the cell's name.
  gServe = [](const std::string &) { return http(200, "{\"properties\":{\"gridId\":null,\"gridX\":1,\"gridY\":2}}"); };
  runFor(6 * kHour);
  CHECK(gRequests.size() == 4 && !silas->nwsGridValid);

  // The service has trouble with a cell: its record stays as it was, and the other client is served.
  newServer();
  silas = solarClient(kSilas, 0);
  solarClient(kOther, 0, 39.74f, -104.99f);
  runFor(kHour);
  const std::string before = silas->weather;
  CHECK(gRequests.size() == 4 && !before.empty());
  gLog.clear();
  const char *const kBodies[] = {"{\"properties\":{}}", "{\"properties\":{\"snowfallAmount\":{\"values\":[]}}}", "[1]",
                                 "{\"title\":\"Unexpected Problem\"}"};
  for (int trouble = 0; trouble < 7; ++trouble) {
    gServe = [&](const std::string &) {
      return trouble < 4 ? http(200, kBodies[trouble]) : trouble < 6 ? http(trouble == 4 ? 500 : 503, "{}")
                                                                     : http(200, mildForecast().substr(0, 900));
    };
    const size_t had = gRequests.size();
    runFor(6 * kHour);
    CHECK(gRequests.size() == had + 2);
    CHECK_TEXT(silas->weather, before);
    CHECK(silas->nwsGridValid && gPanelWeatherRetryMs == 0);
  }
  CHECK(gLog.size() == 14 && !logged("info", "record of "));

  // The service has redrawn its grid: the cell is looked up again.
  gServe = [](const std::string &path) {
    return path == kForecastPath ? http(404, "{}")
                                 : path.compare(0, 8, "/points/") == 0
                                       ? http(200, "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":48,\"gridY\":99}}")
                                       : http(200, mildForecast());
  };
  runFor(6 * kHour);
  CHECK(!silas->nwsGridValid);
  runFor(6 * kHour);
  CHECK(silas->nwsGridValid && silas->nwsGridX == 48 && silas->nwsGridY == 99);
  CHECK(before != silas->weather);
}

static void testQuietMoment() {
  // A dashboard that asks every five seconds: the request waits ten minutes for a quiet moment.
  newServer();
  solarClient(kSilas, 0);
  runFor(20 * kMinute, [] { gLastWebRequestMs = millis(); });
  CHECK_TEXT(requestsText(), "0:13 /points/36.15,-95.99");
  // ... and the next one its own ten.
  runFor(10 * kMinute, [] { gLastWebRequestMs = millis(); });
  CHECK(gRequests.size() == 2 && gRequests[1].at - gRequests[0].at > 10 * kMinute);

  // One that asks once: ten seconds after it.
  newServer();
  solarClient(kSilas, 0);
  double asked = 0.0;
  runFor(10 * kMinute, [&] {
    if (asked == 0.0 && testSeconds() >= 178.0) {
      gLastWebRequestMs = millis();
      asked = testSeconds();
    }
  });
  CHECK(!gRequests.empty() && gRequests[0].at - asked >= 10.0 && gRequests[0].at - asked < 17.0);

  // A note to a client holds nothing up, and waits for no quiet moment.
  newServer();
  solarClient(kSilas, 0, 0.0f, 0.0f);
  runFor(4 * kMinute, [] { gLastWebRequestMs = millis(); });
  CHECK(gNotes.size() == 1);
}

static void testHeldOff() {
  // Not without the time, during a firmware update, or without the link. (A client can be asked for its
  // location without the link.)
  newServer();
  solarClient(kSilas, 0);
  solarClient(kOther, 0, 0.0f, 0.0f);
  gClockAtStart = 0.0;
  runFor(kHour);
  CHECK(gRequests.empty() && gNotes.empty());
  gClockAtStart = (double)utc("2026-12-21T18:00:00Z");
  gDfuInProgress = true;
  runFor(kHour);
  CHECK(gRequests.empty() && gNotes.empty());
  gDfuInProgress = false;
  gNetwork.link = false;
  runFor(kHour);
  CHECK(gRequests.empty() && gNotes.size() == 1 && gPanelWeatherRetryMs == 0);
  gNetwork.link = true;
  runFor(5 * kMinute);
  CHECK(gRequests.size() == 2);
}

static void testRestartInRequest() {
  // The server restarts in the middle of a request, whatever for. The start after it makes none for a
  // day; the one after that goes on as usual.
  newServer();
  solarClient(kSilas, 0);
  gCrash = true;
  bool crashed = false;
  try {
    runFor(kHour);
  } catch (const Crashed &) {
    crashed = true;
  }
  CHECK(crashed && gBackup[21] == PANEL_WEATHER_MARK && gRequests.size() == 1);
  gCrash = false;
  gSockets = 0;  // RAM is gone
  startServer();
  const double at = testSeconds();
  gLog.clear();
  runFor(2 * kDay);
  CHECK(logged("warn", "the server restarted during its last request: none for "));
  CHECK(gRequests.size() >= 3 && gRequests[1].at - at >= kDay && gRequests[1].at - at < kDay + kMinute);
  CHECK(gRequests[2].at - gRequests[1].at < 70.0);
  const size_t had = gRequests.size();
  startServer();
  const double again = testSeconds();
  runFor(kHour);
  CHECK(gRequests.size() == had + 1 && gRequests[had].at - again < 200.0);
  // Another value in the register is not the mark, and is left alone.
  newServer();
  solarClient(kSilas, (uint32_t)currentEpoch());
  gBackup[21] = 12345;
  gMicros = 200000000;
  servicePanelWeather();
  CHECK(gRequests.size() == 1);
}

// ---------------------------------------------------------------------------------------------
// The record: over a restart, and in an alarm
// ---------------------------------------------------------------------------------------------

static void testSaved() {
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0);
  solarClient(kOther, 0, 0.0f, 0.0f);
  runFor(8 * kHour);
  const std::string record = silas->weather;
  const double asked = findClientMetadata(kOther)->locationAskedEpoch;
  CHECK(record.size() == 78 && asked > 0.0);
  saveClientMetadataCache();
  CHECK(gMetadataFile.find("\"wx\":\"" + record + "\"") != std::string::npos);
  memset(gClientMetadata, 0x55, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  loadClientMetadataCache();
  CHECK(gClientMetadataCount == 2);
  silas = findClientMetadata(kSilas);
  const ClientMetadata *other = findClientMetadata(kOther);
  CHECK(silas != nullptr && other != nullptr);
  if (silas == nullptr || other == nullptr) {
    return;
  }
  CHECK_TEXT(silas->weather, record);
  CHECK(silas->locationAskedEpoch == 0.0 && silas->weatherTriedMs == 0 && silas->nwsGridValid);
  CHECK_TEXT(other->weather, "");
  CHECK(other->locationAskedEpoch == floor(asked) && other->weatherTriedMs == 0);

  // A file from before this, and one that somebody wrote by hand.
  gMetadataFile = "[{\"c\":\"dev:860000000000001\",\"lat\":36.1,\"lon\":-95.9},"
                  "{\"c\":\"dev:860000000000002\",\"wx\":\"" + std::string(300, 'x') + "\",\"la\":\"soon\"},"
                  "{\"c\":\"dev:860000000000003\",\"wx\":17}]";
  loadClientMetadataCache();
  CHECK(gClientMetadataCount == 3);
  CHECK_TEXT(gClientMetadata[0].weather, "");
  CHECK_TEXT(gClientMetadata[1].weather, std::string(panelweather::RECORD_SIZE - 1, 'x'));
  CHECK(gClientMetadata[1].locationAskedEpoch == 0.0);
  CHECK_TEXT(gClientMetadata[2].weather, "");

  // The widest file there can be is one that the start reads.
  gClientMetadataCount = MAX_CLIENT_METADATA;
  for (int i = 0; i < MAX_CLIENT_METADATA; ++i) {
    ClientMetadata &meta = gClientMetadata[i];
    memset(&meta, 'W', sizeof(meta));
    meta.clientUid[47] = meta.nwsGridOffice[3] = meta.firmwareVersion[15] = meta.expectedFirmwareVersion[15] = '\0';
    meta.otaState[15] = meta.otaDetail[47] = meta.signalRat[7] = meta.lastSystemAlarmType[15] = '\0';
    meta.weather[sizeof(meta.weather) - 1] = '\0';
    meta.latitude = meta.longitude = -123.456789f;
    meta.vinVoltage = 12.3456789f;
    meta.vinVoltageEpoch = meta.locationEpoch = meta.otaStateEpoch = 1796371290.123456;
    meta.signalEpoch = meta.lastSystemAlarmEpoch = meta.locationAskedEpoch = 1796371290.123456;
    meta.nwsGridValid = meta.staleAlertSent = meta.staleDeletionPending = true;
    meta.nwsGridX = meta.nwsGridY = 65535;
    meta.otaAttempts = 255;
    meta.signalBars = 4;
    meta.signalRssi = meta.signalRsrp = meta.signalRsrq = -1234;
  }
  gMetadataFile.clear();
  saveClientMetadataCache();
  CHECK(gMetadataFile.size() > 10000 && gMetadataFile.size() < 16384);
  printf("  (the widest file of client metadata: %u bytes of 16383)\n", (unsigned)gMetadataFile.size());
}

static void testSnowInAnAlarm() {
  // Snow in the night before last, from the service to the alarm's text: the forecasts of two days,
  // made while it was ahead, while it fell and when it was over.
  newServer();
  ClientMetadata *silas = solarClient(kSilas, 0);
  const uint32_t falls = utc("2026-12-23T00:00:00Z");
  gServe = [falls](const std::string &path) {
    return http(200, path.compare(0, 8, "/points/") == 0
                         ? std::string(kPoints)
                         : forecastBody((uint32_t)currentEpoch(), 25.4, falls, 2, 96, -3.0));
  };
  runFor(3 * kDay);  // to noon on the 24th
  CHECK_TEXT(iso((uint32_t)currentEpoch()).substr(0, 13), "2026-12-24T18");
  panelday::AlertWeather weather;
  char text[panelday::SMS_TEXT_MAX];
  panelday::Alert alert;
  memset(&alert, 0, sizeof(alert));
  alert.dark = true;
  alert.voltsRead = true;
  alert.panelMaxV = 12.7f;
  const struct {
    uint16_t hours;
    uint16_t sunMin;  // of sun in bursts
    const char *text;
  } kAlarms[] = {
      {50, 0, "Silas: no sun on the solar panel for 50 h: it read 12.7V at most (battery 11.9V). "
              "2 in of snow was forecast there for Dec 22 to 23: check for snow first."},
      {26, 0, "Silas: no sun on the solar panel for 26 h: it read 12.7V at most (battery 11.9V). "
              "Forecast there: cloudy, no snow. Check the panel and its connections."},
      // The snow began seconds less than a day after the sun of 66 hours ago (it is 18:00:03), and an
      // hour more after that of 67: to a panel that had been without sun for a day it is told as it
      // was forecast, and where to look is what the panel's input read.
      {66, 0, "Silas: no sun on the solar panel for 66 h: it read 12.7V at most (battery 11.9V). "
              "2 in of snow was forecast there for Dec 22 to 23: check for snow first."},
      {67, 0, "Silas: no sun on the solar panel for 67 h: it read 12.7V at most (battery 11.9V). "
              "2 in of snow was forecast for Dec 22 to 23. Check the panel and its wiring."},
      {74, 0, "Silas: no sun on the solar panel for 74 h: it read 12.7V at most (battery 11.9V). "
              "2 in of snow was forecast for Dec 22 to 23. Check the panel and its wiring."},
      // An alarm that tells of sun in bursts: the snow is told as it was forecast, that of the first
      // day (50 hours) as that of a later one (74), with the bursts' own advice. Two days of it leave
      // no room for how much. Of a forecast without snow such an alarm says nothing.
      {50, 19, "Silas: no steady sun on the solar panel for 50 h, only 19 min in bursts (battery 11.9V). "
               "Snow was forecast for Dec 22 to 23. Look for a loose connection."},
      {74, 12, "Silas: no steady sun on the solar panel for 74 h, only 12 min in bursts (battery 11.9V). "
               "Snow was forecast for Dec 22 to 23. Look for a loose connection."},
      {26, 19, "Silas: no steady sun on the solar panel for 26 h, only 19 min in bursts (battery 11.9V). "
               "Look for a loose or corroded connection."},
  };
  for (const auto &alarm : kAlarms) {
    alert.hours = alarm.hours;
    alert.sunMin = alarm.sunMin;
    const uint32_t at = (uint32_t)currentEpoch();
    panelweather::weatherOf(silas->weather, at, alarm.hours, at - alarm.hours * 3600u, silas->longitude, &weather);
    panelday::describeAlert(alert, "Silas", 11.9f, 12.4f, text, sizeof(text), &weather);
    CHECK_TEXT(text, alarm.text);
  }
}

int main() {
  testGoodRequest();
  testFailedRequests();
  testSchedule();
  testLocations();
  testNoAnswers();
  testOneWithoutAnswers();
  testAnswersOfNoUse();
  testQuietMoment();
  testHeldOff();
  testRestartInRequest();
  testSaved();
  testSnowInAnAlarm();
  printf("weather_service: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
