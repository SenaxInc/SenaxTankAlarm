/*
  Tank Alarm Viewer 112025 - Arduino Opta + Blues Notecard
  Version: see FIRMWARE_VERSION in TankAlarm_Common.h

  Purpose:
  - Shows the readings of all clients on a web page in its own network, for places that cannot
    reach the server's
  - Gets them in a summary that the server sends through Notehub: every 6 hours (at 0, 6, 12 and
    18 h UTC), and when the page asks for one
  - Controls nothing. Two things go back to the server: the alarm contacts entered here, and the
    request for a fresh summary. The pages have no login

  Hardware:
  - Arduino Opta Lite (Ethernet)
  - Blues Wireless Notecard for Opta adapter

  Created: November 2025
*/

#define DEVICE_ROLE TANKALARM_ROLE_VIEWER

// Shared library - common constants and utilities
#include <TankAlarm_Common.h>

#include <Arduino.h>
#include <Wire.h>
#include <ArduinoJson.h>
// The text of an answer to a browser (host-tested in tests/host/web_answer)
#include <TankAlarm_WebAnswer.h>
#include <memory>
#include <new>
#if defined(ARDUINO_OPTA) || defined(ARDUINO_PORTENTA_H7_M7) || defined(ARDUINO_PORTENTA_H7_M4)
  #include <PortentaEthernet.h>
  #include <Ethernet.h>
#else
  #include <Ethernet.h>
#endif
#include <math.h>
#include <string.h>
#include "TankAlarm_ViewerPrint.h"  // daily report value lines (same rules as the dashboard)

// Debug mode - controls Serial output and Notecard debug logging
// For PRODUCTION: Leave commented out (default) to save power consumption
// For DEVELOPMENT: Uncomment the line below for troubleshooting and monitoring
//#define DEBUG_MODE

// Watchdog support - use shared library helper
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  static MbedWatchdogHelper mbedWatchdog;
#elif defined(ARDUINO_ARCH_STM32)
  #include <IWatchdog.h>
#endif

// The viewer's settings are those of its build: a "ViewerConfig.h" in this sketch folder
// (ViewerConfig.h.example is the pattern). Its Product UID can be set nowhere else, and without one
// the Notecard keeps the one it has. The network address alone can also come from the server.
#if __has_include("ViewerConfig.h")
  #include "ViewerConfig.h"
#endif

// How long the Notecard's sessions with Notehub last where it uses WiFi, so that it goes back to
// WiFi after an outage (host-tested in tests/host/notecard_session). Included after ViewerConfig.h,
// which can name another length, or 0 for none (TANKALARM_WIFI_SESSION_MINUTES).
#include <TankAlarm_NotecardSession.h>

#ifndef DEFAULT_VIEWER_PRODUCT_UID
#define DEFAULT_VIEWER_PRODUCT_UID ""  // Set in ViewerConfig.h
#endif

#ifndef VIEWER_SUMMARY_FILE
#define VIEWER_SUMMARY_FILE VIEWER_SUMMARY_INBOX_FILE  // "viewer_summary.qi" — viewer reads inbound
#endif

#ifndef VIEWER_NAME
#define VIEWER_NAME "Tank Alarm Viewer"
#endif

#ifndef WEB_REFRESH_SECONDS
#define WEB_REFRESH_SECONDS 21600
#endif

#ifndef WEB_REFRESH_MINUTES
#define WEB_REFRESH_MINUTES (WEB_REFRESH_SECONDS / 60)
#endif

// How often the viewer looks whether a summary has come in. The look asks the Notecard over I2C and
// uses no radio time: the Notecard itself takes a summary in as soon as Notehub has it
// (initializeNotecard()).
#ifndef SUMMARY_LOOK_INTERVAL_MS
#define SUMMARY_LOOK_INTERVAL_MS 30000UL
#endif

// The viewer accepts small POSTs (contact management, update requests); cap request
// bodies to avoid memory exhaustion.
#ifndef MAX_HTTP_BODY_BYTES
#define MAX_HTTP_BODY_BYTES 8192
#endif

// ---- Network Printer Configuration (JetDirect / Raw port 9100) ----
// Override in ViewerConfig.h to enable daily report printing.
// The printer must be reachable on the same LAN as the Viewer Opta.
#ifndef PRINT_ENABLED
#define PRINT_ENABLED false        // Set true in ViewerConfig.h to enable printing
#endif

#ifndef PRINTER_IP_1
#define PRINTER_IP_1 0             // Printer IPv4 octet 1
#endif
#ifndef PRINTER_IP_2
#define PRINTER_IP_2 0             // Printer IPv4 octet 2
#endif
#ifndef PRINTER_IP_3
#define PRINTER_IP_3 0             // Printer IPv4 octet 3
#endif
#ifndef PRINTER_IP_4
#define PRINTER_IP_4 0             // Printer IPv4 octet 4
#endif

#ifndef PRINTER_PORT
#define PRINTER_PORT 9100          // 9100 = JetDirect / Raw socket (default for most network printers)
#endif

#ifndef PRINT_DAILY_HOUR
#define PRINT_DAILY_HOUR 8         // UTC hour (0–23) at which the daily report is printed
#endif

// ---- Network configuration defaults (override in ViewerConfig.h for a custom build) ----
// #313 follow-up: the viewer tries DHCP first. If the router's DHCP pool is
// unavailable (or the site router hands out no lease), it falls back to the
// static profile below (see "The network address"). Defaults follow the Starlink
// router convention: gateway 192.168.1.1, subnet /24, DHCP pool
// 192.168.1.20-254 - so addresses .2-.19 are never auto-assigned and
// 192.168.1.15 is a safe manual choice.
// The server can also push a network profile over Notehub (viewer summary
// "net" object); a pushed profile overrides these compile-time defaults and
// persists across reboots when QSPI storage is available.
#ifndef VIEWER_USE_STATIC_IP
#define VIEWER_USE_STATIC_IP false // false = DHCP first with static fallback; true = static only
#endif
#ifndef VIEWER_STATIC_IP_1
#define VIEWER_STATIC_IP_1 192
#define VIEWER_STATIC_IP_2 168
#define VIEWER_STATIC_IP_3 1
#define VIEWER_STATIC_IP_4 15      // Starlink-safe manual range: .2-.19
#endif
#ifndef VIEWER_GATEWAY_1
#define VIEWER_GATEWAY_1 192
#define VIEWER_GATEWAY_2 168
#define VIEWER_GATEWAY_3 1
#define VIEWER_GATEWAY_4 1         // Starlink router IP
#endif
#ifndef VIEWER_SUBNET_1
#define VIEWER_SUBNET_1 255
#define VIEWER_SUBNET_2 255
#define VIEWER_SUBNET_3 255
#define VIEWER_SUBNET_4 0
#endif
#ifndef VIEWER_DNS_1
#define VIEWER_DNS_1 1
#define VIEWER_DNS_2 1
#define VIEWER_DNS_3 1
#define VIEWER_DNS_4 1             // Cloudflare DNS
#endif

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

// ---- The network address ----
// With DHCP the network stack asks the router by itself, again and again, and takes the address
// whenever the answer comes, also long after the start. The viewer looks how it stands with every
// pass of loop() (serviceEthernet()) and waits for nothing there:
//  - An address has come: it is printed.
//  - The router has given none for ETH_ROUTER_PATIENCE_MS: the viewer takes the fixed fallback
//    address, at which its page can then be reached. Where that does not come up within
//    ETH_FALLBACK_LOOK_MS there is no link either (no cable, the switch off), and it goes back to
//    asking the router.
//  - On the fallback address it asks the router again after ETH_ROUTER_RETRY_MS, then after twice
//    that, and so on up to ETH_ROUTER_RETRY_MAX_MS: a router that was only slow to start after a
//    power cut gives it its usual address again. The page cannot be reached during such a try,
//    ETH_ROUTER_TRY_MS at most.
//  - The interface's hardware did not start, so that nothing waits for a link: it is started again
//    after ETH_HARDWARE_RETRY_MS, then after twice that, and so on up to ETH_HARDWARE_RETRY_MAX_MS,
//    for a fixed address as well as for the router's. Such a try holds loop() for some seconds.
// Ethernet.begin() changes nothing while the interface is up or the stack still waits for the
// router. (That is why, up to v2.3.1, the fallback never took effect, and a network profile from
// the server only after the next restart.) So Ethernet.end() comes before it: askForAddress().
#define ETH_START_WAIT_MS 15000UL                 // setup() waits as long for the address, to print it
#define ETH_POLL_MS 100UL                         // between two looks in that wait
#define ETH_LOOK_INTERVAL_MS 1000UL               // between two looks of loop()
#define ETH_ROUTER_PATIENCE_MS (5UL * 60000UL)
#define ETH_FALLBACK_LOOK_MS 10000UL
#define ETH_ROUTER_RETRY_MS (5UL * 60000UL)
#define ETH_ROUTER_RETRY_MAX_MS (60UL * 60000UL)
#define ETH_ROUTER_TRY_MS 30000UL
#define ETH_HARDWARE_RETRY_MS 30000UL
#define ETH_HARDWARE_RETRY_MAX_MS (60UL * 60000UL)

enum EthernetAddress : uint8_t {
  ETH_FROM_ROUTER,  // DHCP
  ETH_FALLBACK,     // the fixed address, because the router gave none
  ETH_FIXED         // the fixed address, because the settings say so
};

// The settings: those of the build, and the network profile that the server may have sent
struct ViewerConfig {
  char viewerName[32];           // Name on the printed page
  char productUid[64];           // Notehub product UID
  bool useStaticIp;              // false = DHCP with the settings below as fallback (default)
  uint8_t staticIp[4];           // Static IP address
  uint8_t staticGateway[4];      // Gateway IP
  uint8_t staticSubnet[4];       // Subnet mask
  uint8_t staticDns[4];          // DNS server
  // Network printer (JetDirect / Raw socket printing)
  bool printEnabled;             // true = send daily fleet-snapshot report to the printer
  uint8_t printerIp[4];         // Network printer IPv4 address
  uint16_t printerPort;         // Printer TCP port (9100 = JetDirect/Raw — the only protocol implemented here)
  uint8_t printDailyHour;       // UTC hour (0–23) at which the daily report fires
  double netConfigRev;          // Revision epoch of the last server-pushed network profile (0 = none)
};

struct SensorRecord {
  char clientUid[48];
  char site[32];
  char label[24];
  uint8_t sensorIndex;
  uint8_t userNumber;           // Optional user-assigned display number (0 = unset)
  float currentValue;           // Latest reading in the sensor's own measurement unit
                                // (inches for level, psi for pressure, rpm for engines, etc.).
  bool alarmActive;
  char alarmType[24];
  double lastUpdateEpoch;
  float vinVoltage;  // Blues Notecard VIN voltage
  char objectType[16];       // e.g. "tank", "gas", "rpm"
  char sensorType[16];       // e.g. "ultrasonic", "pressure"
  char measurementUnit[16];  // e.g. "inches", "psi"
  float change24h;           // 24-hour level change
  bool hasChange24h;         // true if change24h was present in data
  float sensorMa;            // Raw current-loop reading in mA (0 = not reported)
  char contents[24];         // e.g. "Diesel", "Water" (empty = not configured)
  char fault[16];            // Transient current-loop fault tag (empty = none)
  uint32_t snoozeEpoch;      // Alarm reminders snoozed since (0 = not snoozed)
};

// Default network configuration lives in gConfig initializer below

// Global configuration instance with defaults
static ViewerConfig gConfig = {
  VIEWER_NAME,                   // viewerName
  DEFAULT_VIEWER_PRODUCT_UID,    // productUid - default, can be overridden
  VIEWER_USE_STATIC_IP,          // useStaticIp - DHCP by default (override in ViewerConfig.h)
  { VIEWER_STATIC_IP_1, VIEWER_STATIC_IP_2, VIEWER_STATIC_IP_3, VIEWER_STATIC_IP_4 },  // staticIp (Starlink-safe default)
  { VIEWER_GATEWAY_1, VIEWER_GATEWAY_2, VIEWER_GATEWAY_3, VIEWER_GATEWAY_4 },  // staticGateway
  { VIEWER_SUBNET_1, VIEWER_SUBNET_2, VIEWER_SUBNET_3, VIEWER_SUBNET_4 },  // staticSubnet
  { VIEWER_DNS_1, VIEWER_DNS_2, VIEWER_DNS_3, VIEWER_DNS_4 },  // staticDns
  // Printer defaults (override in ViewerConfig.h)
  PRINT_ENABLED,                 // printEnabled
  { PRINTER_IP_1, PRINTER_IP_2, PRINTER_IP_3, PRINTER_IP_4 },  // printerIp
  PRINTER_PORT,                  // printerPort
  PRINT_DAILY_HOUR,              // printDailyHour
  0.0                            // netConfigRev - no server-pushed profile yet
};

static SensorRecord gSensorRecords[MAX_SENSOR_RECORDS];
static uint8_t gSensorRecordCount = 0;

// Printer state
// NOTE: gLastPrintDay is RAM-only and resets to 0 on every power cycle.
// If the device reboots after the scheduled print hour but before midnight UTC,
// a second print job will be dispatched once the hour condition is met again.
// This is typically acceptable for daily reporting; if duplicates are a concern,
// power the device from an uninterrupted supply to minimize unexpected reboots.
static uint32_t gLastPrintDay = 0;            // Day number (epoch/86400) of last successful print
static uint32_t gLastPrintAttemptDay = 0;     // Day number of last print attempt (for throttle reset)
static unsigned long gLastPrintAttemptMs = 0; // millis() of last print attempt (success or fail)
// Retry failed print attempts at most once every 15 minutes within the same UTC day.
#define PRINT_RETRY_INTERVAL_MS (15UL * 60UL * 1000UL)

static Notecard notecard;
static EthernetServer gWebServer(ETHERNET_PORT);
static char gViewerUid[48] = {0};
static char gSourceServerName[32] = {0};
static char gSourceServerUid[48] = {0};
static uint32_t gSourceRefreshSeconds = VIEWER_SUMMARY_INTERVAL_SECONDS;
static uint8_t gSourceBaseHour = VIEWER_SUMMARY_BASE_HOUR;
static double gLastSummaryGeneratedEpoch = 0.0;
static double gLastSummaryFetchEpoch = 0.0;    // when the last summary was taken up
static unsigned long gLastSummaryLookMs = 0;   // millis() of the last look for one
static double gLastSyncedEpoch = 0.0;
static unsigned long gLastSyncMillis = 0;

// The network address (see the note above ViewerConfig)
static EthernetAddress gEthernetAddress = ETH_FROM_ROUTER;  // what the network stack was asked for
static unsigned long gEthernetAskedMs = 0;                  // when; the router's: when it was last held
static unsigned long gRouterPatienceMs = ETH_ROUTER_PATIENCE_MS;  // how long the router is waited for
static unsigned long gRouterRetryMs = ETH_ROUTER_RETRY_MS;  // on the fallback: when to ask it again
static unsigned long gHardwareRetryMs = ETH_HARDWARE_RETRY_MS;  // when to start the interface's hardware again
static unsigned long gLastEthernetLookMs = 0;
static bool gEthernetTold = false;                          // the address in force was printed

// DFU State
static unsigned long gLastDfuCheckMillis = 0;
static bool gDfuInProgress = false;
#if defined(TANKALARM_DFU_MCUBOOT)
static bool gDfuUpdateAvailable = false;
static char gDfuVersion[32] = {0};
static uint32_t gDfuFirmwareLength = 0;  // Firmware size in bytes (from dfu.status body)
static TankAlarmDfuStatus gDfuStatus;
#endif

// GitHub release check state
static bool gGitHubUpdateAvailable = false;
static char gGitHubLatestVersion[32] = {0};
static char gGitHubReleaseUrl[128] = {0};
static bool gGitHubAssetAvailable = false;
static char gGitHubAssetUrl[256] = {0};
static uint32_t gGitHubAssetSize = 0;
static unsigned long gLastGitHubCheckMs = 0;
static bool gGitHubBootCheckDone = false;
#define GITHUB_CHECK_INTERVAL_MS 86400000UL  // 24 hours
#define GITHUB_REPO_OWNER "SenaxInc"
#define GITHUB_REPO_NAME  "SenaxTankAlarm"

// Watchdog kick wrapper for IAP DFU callback
static void dfuKickWatchdog() {
  mbedWatchdog.kick();
}

// I2C bus health tracking (required by TankAlarm_I2C.h)
uint32_t gCurrentLoopI2cErrors = 0;    // Not used by Viewer but required by extern
uint32_t gI2cBusRecoveryCount = 0;
static bool gNotecardAvailable = true;
static uint16_t gNotecardFailureCount = 0;
static unsigned long gLastSuccessfulNotecardComm = 0;
// The length of the Notecard's sessions with Notehub, which serviceNotecardSession() gives it
// where it uses WiFi
static ncsession::Session gNotecardSession;

// ---- Viewer-managed contacts (auxiliary contact management) ----
// Contacts added here are sent to the MAIN SERVER via viewer_contacts.qo, stored in the
// server's contact directory with category "viewer", and enrolled as recipients of its alarm
// texts and emails. The server pushes the authoritative list back inside every viewer
// summary (field "vc"), so admin-side edits show up here too.
#define MAX_VIEWER_CONTACTS 12
// The list as the server sent it, or as it was last sent there: a JSON array of {id, name, phone,
// email}, empty until there is one. Kept as text, so that nothing in it is ever cut: what this
// viewer sends back takes the place of the server's list.
static String gViewerContacts;
static double gViewerContactsSyncedEpoch = 0.0;
// Whether that is the server's list. From a start until the first summary it is not (it is held in
// memory only), nor when the newest list found no memory here or the server could not read its own.
// Nothing is changed then: the change would go out with a list that lacks contacts, and take them
// from the server's.
static bool gViewerContactsKnown = false;

// ============================================================================
// Server-styled web pages (v2.2.0) — visual language mirrors the main server
// dashboard (same palette/card classes). Status-display focused: no config or
// settings pages; auxiliary contact management lives at /contacts.
// The dashboard follows the server's DASHBOARD_HTML: same header pills, stat
// cards, site sections with client status dots, and sensor cards (Float Switch
// ON/OFF, FAULT, mA, contents, stale badge, snoozed reminders). It has no
// server-side actions (Update/Snooze/Clear Relay): the viewer is read-only.
// ============================================================================

static const char VIEWER_DASHBOARD_HTML[] PROGMEM = R"HTML(<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Dashboard - TankAlarm Viewer</title><style>
:root{--primary:#0066cc;--primary-hover:#004c99;--bg:#f2f2f2;--card:#ffffff;--card-bg:var(--card);--text:#333333;--muted:#666666;--border:#cccccc;--danger:#cc0000;--warning:#ffc107;--card-border:#d7d7d7;--focus:#1d4ed8}
*{box-sizing:border-box}
body{font-family:system-ui,-apple-system,sans-serif;margin:0;background:var(--bg);color:var(--text);line-height:1.5}
header{background:var(--card);border-bottom:1px solid var(--border);position:sticky;top:0;z-index:100}
.bar{max-width:1200px;margin:0 auto;padding:0.75rem 1rem;display:flex;align-items:center;gap:1.75rem}
.brand{font-weight:700;font-size:1.1rem;white-space:nowrap;color:#201442}
.header-actions{display:flex;flex-wrap:wrap;gap:0.75rem;row-gap:0.4rem;margin-left:auto}
.pill{text-decoration:none;color:var(--text);padding:0.5rem 1rem;font-size:0.875rem;font-weight:600;background:var(--card);border:1px solid var(--border);white-space:nowrap;transition:all 0.2s;margin:0.25rem;font-family:inherit;line-height:1.5;cursor:pointer}
.pill:hover{background:#f0f0f0}
.pill.secondary{color:var(--muted)}
.pill.secondary:hover{background:#f7f7f7;color:var(--text)}
.pill:disabled{opacity:0.5;cursor:default}
button:focus-visible,a:focus-visible,.cdot:focus-visible{outline:2px solid var(--focus);outline-offset:2px}
main{max-width:1200px;margin:2.25rem auto;padding:0 1rem}
h2{font-size:1.25rem;font-weight:600}
#loading-overlay{position:fixed;inset:0;background:rgba(255,255,255,0.8);backdrop-filter:blur(4px);z-index:9999;display:flex;align-items:center;justify-content:center}
.spinner{width:32px;height:32px;border:3px solid var(--border);border-top-color:var(--primary);border-radius:50%;animation:spin 1s linear infinite}
@keyframes spin{to{transform:rotate(360deg)}}
#updBanner{display:none;background:#fef9c3;border-bottom:2px solid #ca8a04;padding:10px 20px;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px}
#updBanner button{background:none;border:none;cursor:pointer;font-size:1.2rem;line-height:1;padding:0 4px}
.stats-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:12px;margin-bottom:20px}
.stat-card{background:var(--card-bg);border:1px solid var(--card-border);border-radius:8px;padding:14px;text-align:center}
.stat-card span{font-size:0.8rem;color:var(--muted)}
.stat-card strong{display:block;font-size:1.6rem;margin-top:4px}
.stat-card strong.small{font-size:1.1rem;padding-top:0.3rem}
.stat-card.alarm strong{color:var(--danger)}
.stat-card.warn strong{color:#92400e}
#alarmSection{display:none;background:var(--card-bg);border:1px solid var(--danger);border-left:6px solid var(--danger);border-radius:10px;margin-bottom:16px;overflow:hidden}
#alarmSection.visible{display:block}
#alarmSection .site-head{background:rgba(204,0,0,0.06)}
#alarmSection .site-name{color:var(--danger)}
.site-section{background:var(--card-bg);border:1px solid var(--card-border);border-radius:10px;margin-bottom:16px;overflow:hidden}
.site-head{display:flex;justify-content:space-between;align-items:center;padding:14px 18px;border-bottom:1px solid var(--card-border);flex-wrap:wrap;gap:8px}
.site-name{font-size:1.15rem;font-weight:700}
.client-dots{display:flex;gap:6px;align-items:center}
.cdot{width:12px;height:12px;border-radius:50%;cursor:pointer;border:2px solid transparent;padding:0;transition:transform 0.15s}
.cdot:hover{transform:scale(1.4)}
.cdot.green{background:#10b981}
.cdot.yellow{background:#f59e0b}
.cdot.red{background:#ef4444}
.cdot-info{background:var(--bg);border:1px solid var(--card-border);border-radius:6px;padding:10px 14px;margin:8px 18px 0;font-size:0.85rem;animation:slideDown 0.15s ease-out}
@keyframes slideDown{from{opacity:0;transform:translateY(-6px)}to{opacity:1;transform:translateY(0)}}
.data-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(260px,1fr));gap:12px;padding:14px 18px}
.data-card{background:var(--bg);border:1px solid var(--card-border);border-radius:8px;padding:14px;position:relative}
.data-card.alarm-card{border-left:4px solid var(--danger)}
.dc-type{font-size:0.7rem;text-transform:uppercase;font-weight:600;color:var(--muted);letter-spacing:0.5px;margin-bottom:6px}
.dc-name{font-weight:600;font-size:0.95rem;margin-bottom:2px}
.dc-contents{font-size:0.78rem;color:var(--muted);font-style:italic}
.dc-value{font-size:1.5rem;font-weight:700;line-height:1.2}
.dc-value small{font-size:0.55em;font-weight:400;color:var(--muted)}
.dc-value.fault,.dc-value.fault small{color:var(--danger)}
.dc-ma{font-size:0.75rem;color:var(--muted);margin-top:-2px}
.dc-meta{font-size:0.8rem;color:var(--muted);margin-top:6px;display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:4px}
.dc-change{font-size:0.8rem;font-weight:500}
.dc-change.pos{color:#10b981}
.dc-change.neg{color:#ef4444}
.dc-alarm{font-size:0.8rem;font-weight:600;color:var(--danger);margin-top:4px}
.status-pill{font-size:0.75rem;padding:2px 8px;border-radius:10px;font-weight:600}
.status-pill.ok{background:#dcfce7;color:#166534}
.status-pill.alarm{background:#fee2e2;color:#991b1b}
.status-pill.stale{background:#fef3c7;color:#92400e}
.no-data{padding:40px 18px;text-align:center;color:var(--muted);background:var(--card-bg);border:1px solid var(--card-border);border-radius:10px}
.no-data.error{color:#dc2626}
.section-head{display:flex;justify-content:space-between;align-items:center;margin-bottom:12px;flex-wrap:wrap;gap:6px}
.section-head h2{margin:0}
.section-head span{font-size:0.85rem;color:var(--muted)}
.meta-line{font-size:0.85rem;color:var(--muted);margin:14px 4px;display:flex;gap:16px;flex-wrap:wrap}
#toast{position:fixed;bottom:2.25rem;right:2.25rem;background:var(--primary);color:#fff;padding:0.75rem 1.5rem;border:1px solid var(--border);opacity:0;visibility:hidden;transform:translateY(12px);pointer-events:none;transition:opacity 0.3s,transform 0.3s,visibility 0s 0.3s;z-index:200;max-width:min(420px,calc(100vw - 4.5rem))}
#toast.show{opacity:1;visibility:visible;transform:none;transition:opacity 0.3s,transform 0.3s}
footer{max-width:1200px;margin:0 auto;padding:0 1rem 1.5rem;color:var(--muted);font-size:0.85rem;text-align:center}
@media (max-width:900px){.bar{flex-direction:column;align-items:flex-start;gap:0.75rem}.header-actions{width:100%;flex-wrap:nowrap;overflow-x:auto;scrollbar-width:none;margin-left:0}.header-actions::-webkit-scrollbar{display:none}.header-actions .pill{flex:0 0 auto}}
@media (max-width:600px){main{margin:1.75rem auto;padding:0 0.75rem}#toast{right:1rem;left:1rem;bottom:1rem;max-width:none}}
</style></head><body><div id="loading-overlay"><div class="spinner"></div></div><script>setTimeout(function(){var o=document.getElementById('loading-overlay');if(o)o.style.display='none'},8000)</script><header><div class="bar"><div class="brand">TankAlarm Viewer</div><div class="header-actions"><a class="pill" href="/">Dashboard</a><a class="pill secondary" href="/contacts">Contacts</a><button class="pill secondary" id="requestUpdateBtn" title="Ask the server to publish a fresh summary now">Request Update</button></div></div></header><div id="updBanner" role="status"><span>&#x26A0; Viewer firmware update on GitHub: <strong id="updVersion"></strong><span id="updLinkWrap"> &mdash; <a id="updLink" href="#" target="_blank" rel="noopener noreferrer">View release notes</a></span></span><button type="button" aria-label="Dismiss" id="updDismiss">&times;</button></div><main><div id="alarmSection"><div class="site-head"><span class="site-name">&#9888; Active Alarms</span><span id="alarmCount" style="font-size:0.9rem;color:var(--danger);font-weight:600;"></span></div><div class="data-grid" id="alarmGrid"></div></div><div class="stats-grid"><div class="stat-card"><span>Total Clients</span><strong id="statClients">-</strong></div><div class="stat-card"><span>Active Sensors</span><strong id="statSensors">-</strong></div><div class="stat-card" id="statAlarmCard"><span>Active Alarms</span><strong id="statAlarms">-</strong></div><div class="stat-card"><span id="statStaleLabel">Stale</span><strong id="statStale">-</strong></div><div class="stat-card" id="statAgeCard"><span>Summary Age</span><strong class="small" id="statAge">-</strong></div><div class="stat-card"><span>Next Summary</span><strong class="small" id="statNext">-</strong></div></div><section><div class="section-head"><h2>Fleet Telemetry</h2><span>Mirrors the server's latest summary &middot; auto-refreshes while this page is open</span></div><div id="siteSections"><div class="no-data">Loading&hellip;</div></div></section><div class="meta-line"><span id="metaViewer"></span><span id="metaServer"></span></div></main><footer>Viewer node &mdash; read-only status display mirroring the TankAlarm server. Contact changes made here sync to the server.</footer><div id="toast" role="status" aria-live="polite"></div><script>
(()=>{
const STALE_MIN=2940;const REFRESH_S=60;const TYPE_ORDER=['tank','gas','rpm','flow','engine','pump'];
{const _sl=document.getElementById('statStaleLabel');if(_sl)_sl.textContent='Stale (>'+Math.round(STALE_MIN/60)+'h)';}
const els={sites:document.getElementById('siteSections'),alarmSection:document.getElementById('alarmSection'),alarmGrid:document.getElementById('alarmGrid'),alarmCount:document.getElementById('alarmCount'),toast:document.getElementById('toast')};
const state={sites:{},expandedDot:null,toastTimer:null};
function escapeHtml(u){if(u==null)return'';return String(u).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;').replace(/'/g,'&#039;');}
function isNum(v){return typeof v==='number'&&isFinite(v);}
function formatLevel(inches){if(!isNum(inches)||inches<0)return'--';const tenths=Math.round(inches*10);const ft=Math.floor(tenths/120);const rem=(tenths%120)/10;return ft>0?`${ft}' ${rem.toFixed(1)}"`:`${rem.toFixed(1)}"`;}
function formatEpoch(e){if(!e)return'--';const d=new Date(e*1000);if(isNaN(d.getTime()))return'--';return d.toLocaleString(undefined,{month:'numeric',day:'numeric',hour:'numeric',minute:'2-digit',hour12:true});}
function formatVoltage(v){return(isNum(v)&&v>0)?v.toFixed(2)+' V':'--';}
function timeAgo(epoch){if(!epoch)return'never';const s=Math.max(0,Date.now()/1000-epoch);if(s<120)return'just now';if(s<3600)return Math.floor(s/60)+'m ago';return Math.floor(s/3600)+'h ago';}
function timeUntil(epoch){if(!epoch)return'-';const s=epoch-Date.now()/1000;if(s<=0)return'due now';if(s<3600)return'in '+Math.ceil(s/60)+'m';const h=Math.floor(s/3600);const m=Math.floor((s%3600)/60);return'in '+h+'h '+m+'m';}
function isStale(epoch){return!epoch||(epoch*1000)<(Date.now()-STALE_MIN*60*1000);}
function hideLoading(){const ov=document.getElementById('loading-overlay');if(ov)ov.style.display='none';}
function showToast(m,err){if(!els.toast)return;els.toast.textContent=m;els.toast.style.background=err?'#dc2626':'#0284c7';els.toast.classList.add('show');clearTimeout(state.toastTimer);state.toastTimer=setTimeout(()=>els.toast.classList.remove('show'),Math.max(3500,String(m).split(' ').length*300));}
function objectTypeLabel(ot){const map={tank:'Tank Level',gas:'Gas Pressure',rpm:'RPM',flow:'Flow Rate',engine:'Engine',pump:'Pump'};return map[ot]||'Sensor';}
function unitLabel(mu,ot){const abr={inches:'in',psi:'psi',rpm:'rpm',gpm:'gpm'};if(mu){const k=mu.toLowerCase();return abr[k]||mu;}if(ot==='gas')return'psi';if(ot==='rpm')return'rpm';if(ot==='flow')return'gpm';return'in';}
function formatSwitch(v){if(!isNum(v))return'--';return v>0.5?'ON':'OFF';}
function inFeet(mu,ot){return(!ot||ot==='tank')&&(!mu||/^in(ches)?$/i.test(mu));}
function formatValue(val,mu,ot){if(!isNum(val))return'--';return inFeet(mu,ot)?formatLevel(val):val.toFixed(1);}
// One record per sensor in /api/sensors; group them into site -> client -> sensors like the
// server dashboard does with its /api/clients rows.
function buildSiteModel(rows){const sites={};rows.forEach(r=>{const uid=r.c||'';const site=r.s||'Unknown Site';if(!sites[site])sites[site]={name:site,clients:{}};if(!sites[site].clients[uid])sites[site].clients[uid]={uid:uid,alarm:false,lastUpdate:0,vinVoltage:0,sensors:[]};const cl=sites[site].clients[uid];if(r.a)cl.alarm=true;if((r.u||0)>cl.lastUpdate)cl.lastUpdate=r.u;if(isNum(r.v)&&r.v>0)cl.vinVoltage=r.v;cl.sensors.push({site:site,label:r.n||'',userNumber:r.un||0,currentValue:r.l,sensorMa:r.ma,sensorType:r.st||'',objectType:r.ot||'tank',measurementUnit:r.mu||'',contents:r.ct||'',alarm:!!r.a,alarmType:r.at||'',snoozeEpoch:r.sz||0,lastUpdate:r.u||0,change24h:r.d,fault:r.flt||'',_clientUid:uid});});Object.values(sites).forEach(s=>Object.values(s.clients).forEach(cl=>cl.sensors.forEach(t=>{t._vinVoltage=cl.vinVoltage;})));return sites;}
function clientStatusColor(cl){if(cl.alarm)return'red';if(!cl.lastUpdate||isStale(cl.lastUpdate))return'yellow';return'green';}
function sortByType(list){const rank=ot=>{const i=TYPE_ORDER.indexOf(ot);return i<0?TYPE_ORDER.length:i;};return list.slice().sort((a,b)=>rank(a.objectType)-rank(b.objectType));}
function renderDataCard(t,withSite){const card=document.createElement('div');card.className='data-card';if(t.alarm)card.classList.add('alarm-card');
const ot=t.objectType||'tank';const isDigital=t.sensorType==='digital';const mu=isDigital?'':unitLabel(t.measurementUnit,ot);const val=isDigital?formatSwitch(t.currentValue):formatValue(t.currentValue,t.measurementUnit,ot);const feetInches=!isDigital&&inFeet(t.measurementUnit,ot);
let changeHtml='';if(!isDigital&&isNum(t.change24h)){const cls=t.change24h>=0?'pos':'neg';const sign=t.change24h>=0?'+':'';changeHtml=`<span class="dc-change ${cls}">${sign}${t.change24h.toFixed(1)} ${escapeHtml(mu)}/24h</span>`;}
const alarmHtml=t.alarm?`<div class="dc-alarm">ALARM: ${escapeHtml(t.alarmType||'active')}${t.snoozeEpoch?' - reminders snoozed'+(t.snoozeEpoch>1e9?' '+timeAgo(t.snoozeEpoch):''):''}</div>`:'';
const contentsHtml=t.contents?`<div class="dc-contents">${escapeHtml(t.contents)}</div>`:'';
const staleBadge=isStale(t.lastUpdate)&&t.lastUpdate?' <span class="status-pill stale">Stale</span>':'';
const name=(withSite?escapeHtml(t.site)+' &mdash; ':'')+escapeHtml(t.label||'Sensor')+(t.userNumber?' #'+escapeHtml(t.userNumber):'');
const valueHtml=t.fault?`<div class="dc-value fault">FAULT <small>${escapeHtml(t.fault)}</small></div>`:`<div class="dc-value">${val} <small>${feetInches?'':escapeHtml(mu)}</small></div>${(!isDigital&&isNum(t.sensorMa)&&t.sensorMa>0)?`<div class="dc-ma">${t.sensorMa.toFixed(2)} mA</div>`:''}`;
card.innerHTML=`<div class="dc-type">${isDigital?'Float Switch':escapeHtml(objectTypeLabel(ot))}${staleBadge}</div><div class="dc-name">${name}</div>${contentsHtml}${valueHtml}${changeHtml}${alarmHtml}<div class="dc-meta"><span>${t.lastUpdate?'Updated '+timeAgo(t.lastUpdate):'No data yet'}</span>${t._vinVoltage>0?'<span>VIN: '+t._vinVoltage.toFixed(2)+'V</span>':''}</div>`;return card;}
function dotInfoHtml(cl){const color=clientStatusColor(cl);const statusText=cl.alarm?'ALARM':isStale(cl.lastUpdate)?'Stale / No Data':'Online';const n=cl.sensors.length;return `<div class="cdot-info"><strong>${escapeHtml(cl.uid||'Unknown client')}</strong><span class="status-pill ${color==='red'?'alarm':color==='yellow'?'stale':'ok'}" style="margin-left:8px;">${statusText}</span><div style="margin-top:6px;color:var(--muted);">${n} sensor${n!==1?'s':''} &middot; Last update: ${formatEpoch(cl.lastUpdate)} &middot; VIN: ${formatVoltage(cl.vinVoltage)}</div></div>`;}
// Re-rendering replaces every status dot, so focus moves to the new dot with the same key: the
// one just clicked (focusKey), or the one that had focus when the 60 s refresh re-rendered.
function renderSites(focusKey){const host=els.sites;const active=document.activeElement;if(!focusKey&&active&&active.classList&&active.classList.contains('cdot')&&host.contains(active))focusKey=active.dataset.key;host.innerHTML='';const names=Object.keys(state.sites).sort();if(!names.length){host.innerHTML='<div class="no-data">No sensor data yet. The server publishes a summary on its schedule &mdash; use Request Update to ask for one now.</div>';return;}
names.forEach(siteName=>{const site=state.sites[siteName];const clients=Object.values(site.clients);const section=document.createElement('div');section.className='site-section';const head=document.createElement('div');head.className='site-head';if(clients.some(c=>c.alarm))head.style.borderLeft='4px solid var(--danger)';const title=document.createElement('div');title.className='site-name';title.textContent=siteName;const dots=document.createElement('div');dots.className='client-dots';const infoSlot=document.createElement('div');
clients.forEach(cl=>{const dot=document.createElement('button');dot.type='button';dot.className='cdot '+clientStatusColor(cl);dot.title=cl.uid+' - click for details';dot.setAttribute('aria-label','Client '+cl.uid);const key=siteName+'|'+cl.uid;dot.setAttribute('aria-expanded',state.expandedDot===key?'true':'false');dot.dataset.key=key;dot.addEventListener('click',()=>{state.expandedDot=state.expandedDot===key?null:key;renderSites(key);});dots.appendChild(dot);if(state.expandedDot===key)infoSlot.innerHTML=dotInfoHtml(cl);});
head.appendChild(title);head.appendChild(dots);section.appendChild(head);section.appendChild(infoSlot);const grid=document.createElement('div');grid.className='data-grid';sortByType(clients.flatMap(c=>c.sensors)).forEach(t=>grid.appendChild(renderDataCard(t,false)));section.appendChild(grid);host.appendChild(section);});
if(focusKey){const again=[...host.querySelectorAll('.cdot')].find(d=>d.dataset.key===focusKey);if(again)again.focus();}}
function renderAlarms(all){const alarms=all.filter(t=>t.alarm);els.alarmGrid.innerHTML='';if(!alarms.length){els.alarmSection.classList.remove('visible');return;}alarms.forEach(t=>els.alarmGrid.appendChild(renderDataCard(t,true)));els.alarmCount.textContent=alarms.length+' alarm'+(alarms.length>1?'s':'');els.alarmSection.classList.add('visible');}
function setText(id,v){const e=document.getElementById(id);if(e)e.textContent=v;}
function applyData(d){state.sites=buildSiteModel(Array.isArray(d.sensors)?d.sensors:[]);const clients=Object.values(state.sites).flatMap(s=>Object.values(s.clients));const all=clients.flatMap(c=>c.sensors);const alarmCount=all.filter(t=>t.alarm).length;
setText('statClients',new Set(clients.map(c=>c.uid)).size);setText('statSensors',all.length);setText('statAlarms',alarmCount);setText('statStale',all.filter(t=>isStale(t.lastUpdate)).length);setText('statAge',d.ge?timeAgo(d.ge):'-');setText('statNext',timeUntil(d.nf));
document.getElementById('statAlarmCard').classList.toggle('alarm',alarmCount>0);
// The server publishes every rs seconds; a summary older than two periods means the viewer has missed one.
document.getElementById('statAgeCard').classList.toggle('warn',!!(d.ge&&d.rs&&(Date.now()/1000-d.ge)>2*d.rs));
setText('metaViewer','Viewer: '+(d.vn||'?')+' ('+(d.vi||'?')+')');setText('metaServer','Server: '+(d.sn||'?')+' ('+(d.si||'?')+')');
const dotKeys=new Set(Object.values(state.sites).flatMap(s=>Object.keys(s.clients).map(u=>s.name+'|'+u)));if(!dotKeys.has(state.expandedDot))state.expandedDot=null;
renderAlarms(all);renderSites();}
async function refreshData(){try{const ac=new AbortController();const tid=setTimeout(()=>ac.abort(),10000);const res=await fetch('/api/sensors',{signal:ac.signal,cache:'no-store'});clearTimeout(tid);if(!res.ok)throw new Error('HTTP '+res.status);applyData(await res.json());}catch(err){const msg=err.name==='AbortError'?'Request timed out (viewer busy)':err.message||'Refresh failed';showToast(msg,true);if(!Object.keys(state.sites).length)els.sites.innerHTML='<div class="no-data error">Failed to load: '+escapeHtml(msg)+'<br><small>Retrying shortly...</small></div>';}finally{hideLoading();}}
async function refreshUpdateBanner(){try{const r=await fetch('/api/github/update');if(!r.ok)return;const d=await r.json();const b=document.getElementById('updBanner');if(!d||!d.available){b.style.display='none';return;}setText('updVersion','v'+(d.latestVersion||''));const l=document.getElementById('updLink');if(d.releaseUrl&&/^https:\/\//.test(d.releaseUrl)){l.href=d.releaseUrl;document.getElementById('updLinkWrap').style.display='';}else{document.getElementById('updLinkWrap').style.display='none';}if(!state.bannerDismissed)b.style.display='flex';}catch(e){}}
document.getElementById('updDismiss').addEventListener('click',()=>{state.bannerDismissed=true;document.getElementById('updBanner').style.display='none';});
document.getElementById('requestUpdateBtn').addEventListener('click',async function(){const btn=this;btn.disabled=true;try{const r=await fetch('/api/request-update',{method:'POST'});const d=await r.json();if(d.success)showToast('Update requested. The server will push fresh data shortly.');else showToast(d.message||'Request failed',true);}catch(e){showToast('Request failed: '+e.message,true);}finally{setTimeout(()=>{btn.disabled=false;},5000);}});
refreshData();refreshUpdateBanner();setInterval(refreshData,REFRESH_S*1000);setInterval(refreshUpdateBanner,3600000);
})();
</script></body></html>)HTML";

static const char VIEWER_CONTACTS_HTML[] PROGMEM = R"HTML(<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Contacts - TankAlarm Viewer</title><style> :root{--primary:#0066cc;--primary-hover:#004c99;--bg:#f2f2f2;--card-bg:#ffffff;--text:#333333;--muted:#666666;--border:#cccccc;--danger:#cc0000;--card-border:#d7d7d7} body{font-family:system-ui,-apple-system,sans-serif;margin:0;background:var(--bg);color:var(--text);line-height:1.5} *{box-sizing:border-box} header{background:var(--card-bg);border-bottom:1px solid var(--border);position:sticky;top:0;z-index:100} .bar{max-width:1200px;margin:0 auto;padding:0.75rem 1rem;display:flex;align-items:center;gap:1.75rem} .brand{font-weight:700;font-size:1.1rem;white-space:nowrap;color:#201442} .header-actions{display:flex;flex-wrap:wrap;gap:0.75rem;row-gap:0.4rem;margin-left:auto} .pill{text-decoration:none;color:var(--text);padding:0.5rem 1rem;font-size:0.875rem;font-weight:600;background:var(--card-bg);border:1px solid var(--border);white-space:nowrap;transition:all 0.2s;margin:0.25rem} .pill:hover{background:#f0f0f0} .pill.secondary{color:var(--muted)} .pill.secondary:hover{background:#f7f7f7;color:var(--text)} button:focus-visible,a:focus-visible,input:focus-visible{outline:2px solid #1d4ed8;outline-offset:2px} @media (max-width:900px){.bar{flex-direction:column;align-items:flex-start;gap:0.75rem}.header-actions{width:100%;margin-left:0}} main{max-width:800px;margin:2.25rem auto;padding:0 1rem} .card{background:var(--card-bg);border:1px solid var(--card-border);border-radius:10px;padding:18px;margin-bottom:16px} .card h2{margin:0 0 6px;font-size:1.15rem} .note{font-size:0.85rem;color:var(--muted);margin-bottom:12px} .contact-row{display:flex;justify-content:space-between;align-items:center;gap:10px;padding:10px 12px;border:1px solid var(--card-border);border-radius:8px;background:var(--bg);margin-bottom:8px;flex-wrap:wrap} .contact-name{font-weight:600} .contact-details{font-size:0.85rem;color:var(--muted)} .btn{background:var(--primary);color:#fff;border:none;padding:8px 16px;font-size:0.9rem;cursor:pointer;border-radius:4px} .btn:hover{background:var(--primary-hover)} .btn.danger{background:var(--danger)} .btn:disabled{opacity:0.5;cursor:default} .form-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(180px,1fr));gap:10px;margin-bottom:10px} .field span{display:block;font-size:0.8rem;color:var(--muted);margin-bottom:2px} .field input{width:100%;padding:8px;border:1px solid var(--border);border-radius:4px;font-size:0.95rem} .empty-state{color:var(--muted);padding:16px;text-align:center} #toast{position:fixed;bottom:2.25rem;right:2.25rem;background:var(--primary);color:#fff;padding:0.75rem 1.5rem;border:1px solid var(--border);opacity:0;visibility:hidden;transform:translateY(12px);pointer-events:none;transition:opacity 0.3s,transform 0.3s,visibility 0s 0.3s;z-index:200;max-width:min(420px,calc(100vw - 4.5rem))} #toast.show{opacity:1;visibility:visible;transform:none;transition:opacity 0.3s,transform 0.3s} @media (max-width:600px){#toast{right:1rem;left:1rem;bottom:1rem;max-width:none}} .sync-line{font-size:0.8rem;color:var(--muted);margin-top:8px} </style></head><body> <header><div class="bar"><div class="brand">TankAlarm Viewer</div><div class="header-actions"><a class="pill secondary" href="/">Dashboard</a><a class="pill" href="/contacts">Contacts</a></div></div></header> <main> <div class="card"><h2>Alarm Notification Contacts</h2><div class="note">Contacts added here are sent to the main server, stored as <strong>viewer contacts</strong> in its directory, and automatically enrolled to receive its alarm texts and emails. The server administrator can also view and edit these contacts. Changes may take a moment to sync.</div> <div id="contactList"><div class="empty-state">Loading&hellip;</div></div> <div class="sync-line" id="lockLine"></div><div class="sync-line" id="syncLine"></div></div> <div class="card"><h2>Add Contact</h2><div class="form-grid"><label class="field"><span>Name *</span><input id="cName" maxlength="60"></label><label class="field"><span>Phone (E.164, e.g. +15551234567)</span><input id="cPhone" maxlength="19"></label><label class="field"><span>Email</span><input id="cEmail" maxlength="254" type="email"></label></div><button class="btn" id="addBtn">+ Add Contact</button><div class="note" style="margin-top:8px;">Provide at least a phone number (for SMS alerts) or an email address. Maximum 12 viewer contacts.</div></div> </main> <div id="toast"></div> <script> function escapeHtml(s){return String(s==null?'':s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));} function showToast(msg,isErr){const t=document.getElementById('toast');t.textContent=msg;t.style.background=isErr?'#dc2626':'#0284c7';t.classList.add('show');clearTimeout(t._t);t._t=setTimeout(()=>t.classList.remove('show'),Math.max(3500,String(msg).split(' ').length*300));} function timeAgo(epoch){if(!epoch)return'never';const s=Math.max(0,Date.now()/1000-epoch);if(s<120)return'just now';if(s<3600)return Math.floor(s/60)+'m ago';return Math.floor(s/3600)+'h ago';} let contacts=[];let locked='The contacts are not loaded yet.'; function render(){const host=document.getElementById('contactList');document.getElementById('lockLine').textContent=contacts.length?locked:'';if(contacts.length===0){host.innerHTML='<div class="empty-state">'+escapeHtml(locked||'No viewer contacts yet.')+'</div>';return;}host.innerHTML=contacts.map((c,i)=>'<div class="contact-row"><div><div class="contact-name">'+escapeHtml(c.name)+'</div><div class="contact-details">'+(c.phone?escapeHtml(c.phone):'')+(c.phone&&c.email?' &middot; ':'')+(c.email?escapeHtml(c.email):'')+'</div></div><button class="btn danger" data-i="'+i+'">Remove</button></div>').join('');host.querySelectorAll('button[data-i]').forEach(b=>b.addEventListener('click',()=>removeContact(parseInt(b.dataset.i,10))));} function load(){return fetch('/api/contacts').then(r=>{if(!r.ok)throw new Error('the viewer answered '+r.status);return r.json();}).then(d=>{contacts=d.contacts||[];locked=d.known?'':'This viewer does not have the server\'s newest contacts yet, so they cannot be changed here. Press Request Update on the dashboard and look again in a few minutes.';render();document.getElementById('syncLine').textContent=d.synced?('Last synced from server '+timeAgo(d.synced)):'Not yet synced from server.';}).catch(e=>{locked='The contacts could not be loaded, so they cannot be changed. Reload the page and try again.';render();showToast('Load failed: '+e.message,true);});} function save(){return fetch('/api/contacts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({contacts:contacts})}).then(r=>r.ok?r.json():r.text().then(t=>({success:false,message:t||('The viewer answered '+r.status)}))).catch(e=>({success:false,message:'Save failed: '+e.message})).then(d=>{if(d.success)showToast('Saved — syncing to server.');else showToast(d.message||'Save failed',true);return load().then(()=>!!d.success);});} /* A change goes out with the whole list, and the server drops the contacts that it lacks. */ function mayChange(){if(locked)showToast(locked,true);return !locked;} function removeContact(i){if(!mayChange())return;if(!confirm('Remove '+contacts[i].name+' from alarm notifications?'))return;contacts.splice(i,1);render();save();} document.getElementById('addBtn').addEventListener('click',()=>{if(!mayChange())return;const name=document.getElementById('cName').value.trim();const phone=document.getElementById('cPhone').value.trim();const email=document.getElementById('cEmail').value.trim(); if(!name){showToast('Name is required',true);return;} if(!phone&&!email){showToast('Provide a phone number or email',true);return;} if(phone&&!/^\+[0-9]{7,15}$/.test(phone)){showToast('Phone must be E.164 format, e.g. +15551234567',true);return;}if(email&&!document.getElementById('cEmail').checkValidity()){showToast('This is no email address: '+email,true);return;} if(contacts.length>=12){showToast('Maximum 12 viewer contacts',true);return;} contacts.push({name:name,phone:phone,email:email});render();save().then(ok=>{if(ok){document.getElementById('cName').value='';document.getElementById('cPhone').value='';document.getElementById('cEmail').value='';}});}); load();setInterval(load,120000); </script></body></html>)HTML";

static void initializeNotecard();
static void initializeEthernet();
static void beginEthernet();
static void askForAddress(EthernetAddress from);
static bool ethernetHasAddress();
static void printEthernetAddress();
static void serviceEthernet();
static void initializeNetConfigStorage();
static bool loadNetConfig();
static bool saveNetConfig();
static void applyServerNetConfig(JsonObjectConst net);
static void handleWebRequests();
static bool readHttpRequest(EthernetClient &client, unsigned long headersMs, String &method, String &path, String &body, size_t &contentLength, bool &bodyTooLarge);
static void respondJson(EthernetClient &client, const String &body);
static void respondStatus(EthernetClient &client, int status, const char *message);
static void sendDashboard(EthernetClient &client);
static void sendContactsPage(EthernetClient &client);
static void sendHtmlPage(EthernetClient &client, const char *html);
static void sendSensorJson(EthernetClient &client);
static void handleContactsGet(EthernetClient &client);
static void handleContactsPost(EthernetClient &client, const String &body);
static void handleRequestUpdatePost(EthernetClient &client);
static bool wholeText(JsonVariantConst source, String &out);
static bool viewerSendNote(const char *file, JsonDocument &doc);
static void ensureTimeSync();
static double currentEpoch();
static double nextSummaryEpoch();
static void serviceSummaryInbox();
static void serviceNotecardSession(unsigned long now);
static void fetchViewerSummary();
static void handleViewerSummary(JsonDocument &doc, double epoch);
static void checkForFirmwareUpdate();
#if defined(TANKALARM_DFU_MCUBOOT)
static void enableDfuMode();
#endif
static void checkGitHubForUpdate();
static void handleGitHubUpdateGet(EthernetClient &client);
static bool attemptGitHubDirectInstall(String &statusMessage);
static void epochToDateStr(double epoch, char *buf, size_t bufLen);
static void checkDailyPrint();
static void printGuardTick();
static bool connectPrinter(EthernetClient &printer, const IPAddress &address, uint16_t port);
static bool sendDailyPrintJob();

// ============================================================================
// Diagnostics Helpers
// ============================================================================

static void safeSleep(unsigned long ms) {
  if (ms == 0) {
    return;
  }

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  const unsigned long maxChunk = (WATCHDOG_TIMEOUT_SECONDS * 1000UL) / 2;
#else
  const unsigned long maxChunk = ms;
#endif

  unsigned long remaining = ms;
  while (remaining > 0) {
    unsigned long chunk = (remaining > maxChunk) ? maxChunk : remaining;
    delay(chunk);

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif

    remaining -= chunk;
  }
}

// ============================================================================
// Network profile persistence (QSPI partition 4, LittleFS)
// ============================================================================
// Mirrors the client's app-data mount: partition 4 only, never reformat the
// whole device. If the board has no MBR (never provisioned), the viewer runs
// without persistence - the server re-pushes the profile in every summary, so
// the configuration self-heals after the next fetch (cellular, not Ethernet).
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
#include "BlockDevice.h"
#include "MBRBlockDevice.h"
#include "LittleFileSystem.h"
#define VIEWER_NET_CONFIG_PATH "/vcfg/viewer_net.json"
#define VIEWER_APP_DATA_PARTITION 4
static BlockDevice *gNetCfgBD = nullptr;
static mbed::MBRBlockDevice *gNetCfgPart = nullptr;
static LittleFileSystem *gNetCfgFS = nullptr;
static bool gNetCfgStorageOk = false;
#endif
static bool gEthernetStarted = false;  // guards live re-init before first bring-up

static void initializeNetConfigStorage() {
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  gNetCfgStorageOk = false;
  gNetCfgBD = BlockDevice::get_default_instance();
  if (!gNetCfgBD) {
    Serial.println(F("Net config: no block device - profile will not persist"));
    return;
  }
  gNetCfgPart = new mbed::MBRBlockDevice(gNetCfgBD, VIEWER_APP_DATA_PARTITION);
  if (gNetCfgPart->init() != 0) {
    Serial.println(F("Net config: QSPI partition 4 not found - profile will not persist"));
    delete gNetCfgPart;
    gNetCfgPart = nullptr;
    return;
  }
  gNetCfgFS = new LittleFileSystem("vcfg");
  // Only a partition that holds no file system is formatted (tankalarm_mount_or_format()).
  // A mount that fails for another reason leaves the partition, and the profile on it, as
  // they are: the profile does not persist until the next start.
  int err = 0;
  const TankAlarmMount mounted = tankalarm_mount_or_format(*gNetCfgFS, gNetCfgPart, &err);
  if (mounted == TANKALARM_MOUNT_FORMATTED) {
    Serial.println(F("Net config: no file system on partition 4, a new one was formatted"));
  } else if (mounted != TANKALARM_MOUNT_MOUNTED) {
    Serial.print(mounted == TANKALARM_MOUNT_FORMAT_FAILED
                     ? F("Net config: format failed (error ")
                     : F("Net config: mount failed, partition 4 left as it is (error "));
    Serial.print(err);
    Serial.println(F(") - profile will not persist"));
    delete gNetCfgFS;
    gNetCfgFS = nullptr;
    return;
  }
  gNetCfgStorageOk = true;
  Serial.println(F("Net config storage ready (QSPI p4)"));
#endif
}

static bool loadNetConfig() {
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  if (!gNetCfgStorageOk) return false;
  // Also the .tmp of a save that did not reach its place
  FILE *f = tankalarm_posix_fopen_saved(VIEWER_NET_CONFIG_PATH, "r");
  if (!f) return false;
  char buf[256];
  size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = '\0';
  JsonDocument doc;
  if (deserializeJson(doc, buf) != DeserializationError::Ok) return false;
  gConfig.useStaticIp = doc["m"].as<int>() == 1;
  JsonArrayConst ip = doc["ip"], gw = doc["gw"], sn = doc["sn"], dns = doc["dns"];
  for (uint8_t i = 0; i < 4; i++) {
    if (ip.size() == 4) gConfig.staticIp[i] = ip[i].as<uint8_t>();
    if (gw.size() == 4) gConfig.staticGateway[i] = gw[i].as<uint8_t>();
    if (sn.size() == 4) gConfig.staticSubnet[i] = sn[i].as<uint8_t>();
    if (dns.size() == 4) gConfig.staticDns[i] = dns[i].as<uint8_t>();
  }
  gConfig.netConfigRev = doc["rev"] | 0.0;
  Serial.print(F("Net profile loaded ("));
  Serial.print(gConfig.useStaticIp ? F("static ") : F("DHCP, fallback "));
  Serial.print(gConfig.staticIp[0]); Serial.print('.');
  Serial.print(gConfig.staticIp[1]); Serial.print('.');
  Serial.print(gConfig.staticIp[2]); Serial.print('.');
  Serial.print(gConfig.staticIp[3]);
  Serial.println(F(")"));
  return true;
#else
  return false;
#endif
}

static bool saveNetConfig() {
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  if (!gNetCfgStorageOk) return false;
  JsonDocument doc;
  doc["m"] = gConfig.useStaticIp ? 1 : 0;
  JsonArray ip = doc["ip"].to<JsonArray>();
  JsonArray gw = doc["gw"].to<JsonArray>();
  JsonArray sn = doc["sn"].to<JsonArray>();
  JsonArray dns = doc["dns"].to<JsonArray>();
  for (uint8_t i = 0; i < 4; i++) {
    ip.add(gConfig.staticIp[i]);
    gw.add(gConfig.staticGateway[i]);
    sn.add(gConfig.staticSubnet[i]);
    dns.add(gConfig.staticDns[i]);
  }
  // Whole seconds: a double that fits a float would be written with only 7 digits, and a profile
  // whose time reads back as an earlier one is applied again after every restart.
  doc["rev"] = (uint32_t)gConfig.netConfigRev;
  char buf[256];
  size_t len = serializeJson(doc, buf, sizeof(buf));
  if (doc.overflowed() || len == 0 || len >= sizeof(buf)) return false;
  if (!tankalarm_posix_write_file_atomic(VIEWER_NET_CONFIG_PATH, buf, len)) return false;
  Serial.println(F("Net profile saved"));
  return true;
#else
  return false;
#endif
}

// Parse "a.b.c.d" into 4 octets; returns false on malformed input.
static bool parseIpString(const char *s, uint8_t out[4]) {
  if (!s || !*s) return false;
  unsigned int a, b, c, d;
  char extra;
  if (sscanf(s, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) return false;
  if (a > 255 || b > 255 || c > 255 || d > 255) return false;
  out[0] = (uint8_t)a; out[1] = (uint8_t)b; out[2] = (uint8_t)c; out[3] = (uint8_t)d;
  return true;
}

// Apply a server-pushed network profile from the viewer summary's "net" object.
// {m:0|1, ip:"a.b.c.d", gw:..., sn:..., dns:..., rev:<epoch>}
// rev guards re-application: profiles are applied once, survive reboots when
// storage is available, and are re-offered in every summary (self-healing when
// storage is unavailable).
static void applyServerNetConfig(JsonObjectConst net) {
  double rev = net["rev"] | 0.0;
  if (rev <= 0.0 || rev <= gConfig.netConfigRev) {
    return;  // nothing new
  }
  bool wantStatic = (net["m"] | 0) == 1;
  uint8_t ip[4], gw[4], sn[4], dns[4];
  if (wantStatic) {
    // Static mode requires at least a valid IP; gateway/subnet/DNS keep current
    // values when absent or malformed.
    if (!parseIpString(net["ip"] | "", ip)) {
      Serial.println(F("Server net profile rejected: bad ip"));
      return;
    }
    memcpy(gConfig.staticIp, ip, 4);
    if (parseIpString(net["gw"] | "", gw)) memcpy(gConfig.staticGateway, gw, 4);
    if (parseIpString(net["sn"] | "", sn)) memcpy(gConfig.staticSubnet, sn, 4);
    if (parseIpString(net["dns"] | "", dns)) memcpy(gConfig.staticDns, dns, 4);
  } else {
    // DHCP mode may still update the fallback profile when provided.
    if (parseIpString(net["ip"] | "", ip)) memcpy(gConfig.staticIp, ip, 4);
    if (parseIpString(net["gw"] | "", gw)) memcpy(gConfig.staticGateway, gw, 4);
    if (parseIpString(net["sn"] | "", sn)) memcpy(gConfig.staticSubnet, sn, 4);
    if (parseIpString(net["dns"] | "", dns)) memcpy(gConfig.staticDns, dns, 4);
  }
  gConfig.useStaticIp = wantStatic;
  gConfig.netConfigRev = rev;
  saveNetConfig();  // best effort; without storage the summary re-applies it

  Serial.print(F("Server net profile applied: "));
  Serial.print(wantStatic ? F("static ") : F("DHCP (fallback "));
  Serial.print(gConfig.staticIp[0]); Serial.print('.');
  Serial.print(gConfig.staticIp[1]); Serial.print('.');
  Serial.print(gConfig.staticIp[2]); Serial.print('.');
  Serial.print(gConfig.staticIp[3]);
  Serial.println(wantStatic ? F("") : F(")"));

  // Go over to the new profile. Only after the first bring-up: during boot the
  // summary is fetched before Ethernet starts and initializeEthernet() will use
  // the freshly applied profile anyway. serviceEthernet() prints the address.
  if (gEthernetStarted) {
    Serial.println(F("Going over to the new network profile..."));
    beginEthernet();
  }
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 2000) {
    safeSleep(10);
  }
  Serial.println();
  Serial.print(F("Tank Alarm Viewer 112025 v"));
  Serial.print(F(FIRMWARE_VERSION));
  Serial.print(F(" ("));
  Serial.print(F(FIRMWARE_BUILD_DATE));
  Serial.println(F(")"));

  Wire.begin();
  Wire.setTimeout(I2C_WIRE_TIMEOUT_MS);  // Guard against indefinite blocking on bus hang

  // I2C bus scan: verify Notecard is present
  {
    const uint8_t expectedAddrs[] = { NOTECARD_I2C_ADDRESS };
    const char *expectedNames[] = { "Notecard" };
    tankalarm_scanI2CBus(expectedAddrs, expectedNames, 1);
  }

  // Restore any persisted network profile BEFORE the first summary fetch and
  // Ethernet bring-up (rev dedupe + correct boot addressing).
  initializeNetConfigStorage();
  loadNetConfig();

  initializeNotecard();
#if defined(TANKALARM_DFU_MCUBOOT)
  tankalarm_resolvePendingOta(notecard);
#endif
  ensureTimeSync();
  fetchViewerSummary();  // Drain any queued summaries before serving UI
  initializeEthernet();
  gWebServer.begin();

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    uint32_t timeoutMs = WATCHDOG_TIMEOUT_SECONDS * 1000;
    if (mbedWatchdog.start(timeoutMs)) {
      Serial.print(F("Mbed Watchdog enabled ("));
      Serial.print(WATCHDOG_TIMEOUT_SECONDS);
      Serial.println(F(" s)"));
    } else {
      Serial.println(F("Warning: Watchdog initialization failed"));
    }
  #else
    IWatchdog.begin(WATCHDOG_TIMEOUT_SECONDS * 1000000UL);
    Serial.print(F("Watchdog enabled ("));
    Serial.print(WATCHDOG_TIMEOUT_SECONDS);
    Serial.println(F(" s)"));
  #endif
#else
  Serial.println(F("Watchdog not available on this platform"));
#endif

  tankalarm_printHeapStats();

  Serial.println(F("Viewer setup complete"));
}

void loop() {
#if defined(TANKALARM_DFU_MCUBOOT)
  // 15.6 Viewer Offline-Safe Local Health Gate
  if (gNotecardAvailable) {
    tankalarm_markFirmwareHealthy();
  }
#endif

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif

  serviceEthernet();  // The address: the router's, or the fallback while it gives none

  handleWebRequests();
  ensureTimeSync();

  // ---- Notecard I2C health check (with exponential backoff) ----
  {
    static unsigned long lastNcHealthCheck = 0;
    static unsigned long ncHealthInterval = NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS;
    unsigned long now = millis();
    if (!gNotecardAvailable && (now - lastNcHealthCheck > ncHealthInterval)) {
      lastNcHealthCheck = now;
      J *hcReq = notecard.newRequest("card.version");
      if (hcReq) {
        J *hcRsp = notecard.requestAndResponse(hcReq);
        if (hcRsp) {
          notecard.deleteResponse(hcRsp);
          gNotecardAvailable = true;
          gNotecardFailureCount = 0;
          gLastSuccessfulNotecardComm = millis();
          tankalarm_ensureNotecardBinding(notecard);
          ncHealthInterval = NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS;
          Serial.println(F("Notecard recovered - online (backoff reset)"));
        } else {
          gNotecardFailureCount++;
          if (gNotecardFailureCount >= I2C_NOTECARD_RECOVERY_THRESHOLD) {
            tankalarm_recoverI2CBus(gDfuInProgress, [](){
              #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
                mbedWatchdog.kick();
              #endif
            });
            Serial.print(F("I2C recovery event (trigger=HEALTH_CHECK, count="));
            Serial.print(gI2cBusRecoveryCount);
            Serial.println(F(")"));
            tankalarm_ensureNotecardBinding(notecard);
            gNotecardFailureCount = 0;
          }
          // Exponential backoff up to max
          if (ncHealthInterval < NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS) {
            ncHealthInterval *= 2;
            if (ncHealthInterval > NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS) {
              ncHealthInterval = NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS;
            }
          }
          Serial.print(F("Notecard health check backoff: next in "));
          Serial.print(ncHealthInterval / 60000UL);
          Serial.println(F(" min"));
        }
      }
    }
  }

  serviceSummaryInbox();

  // The length of the Notecard's sessions, where it uses WiFi: without one it stays on cellular
  // after a WiFi outage.
  serviceNotecardSession(millis());

  // Daily report printing (if printer is configured)
  checkDailyPrint();

  // Check for firmware updates every hour
  unsigned long currentMillis = millis();
  if (!gDfuInProgress && (currentMillis - gLastDfuCheckMillis >= DFU_CHECK_INTERVAL_MS)) {
    gLastDfuCheckMillis = currentMillis;
    bool attemptedDirect = false;
    if (gGitHubUpdateAvailable && gGitHubAssetAvailable) {
      String directStatus;
      attemptedDirect = attemptGitHubDirectInstall(directStatus);
      if (!attemptedDirect) {
        Serial.print(F("Viewer GitHub Direct unavailable: "));
        Serial.println(directStatus);
      }
    }
    if (!attemptedDirect) {
      checkForFirmwareUpdate();
    }
  }

  // Periodic GitHub release check (60s after boot, then every 24 hours).
  // Uses Notecard web.get proxy — works over cellular with or without Ethernet.
  {
    const unsigned long GITHUB_BOOT_DELAY_MS = 60000UL;
    if (!gGitHubBootCheckDone && (currentMillis >= GITHUB_BOOT_DELAY_MS) && gNotecardAvailable) {
      gGitHubBootCheckDone = true;
      gLastGitHubCheckMs = currentMillis;
      checkGitHubForUpdate();
    } else if (gGitHubBootCheckDone && gNotecardAvailable &&
               (currentMillis - gLastGitHubCheckMs) >= GITHUB_CHECK_INTERVAL_MS) {
      gLastGitHubCheckMs = currentMillis;
      checkGitHubForUpdate();
    }
  }
}

static void initializeNotecard() {
#ifdef DEBUG_MODE
  notecard.setDebugOutputStream(Serial);
#endif
  notecard.begin(NOTECARD_I2C_ADDRESS);
  Serial.println(F("Notecard initialized"));

  J *req = notecard.newRequest("hub.set");
  if (req) {
    // The build's Product UID. Without one the Notecard keeps the one it has.
    if (gConfig.productUid[0] != '\0') {
      JAddStringToObject(req, "product", gConfig.productUid);
    }
    JAddStringToObject(req, "mode", "continuous");
    // v2.2.0: sync:true so inbound viewer_summary.qi notes are pushed to the Notecard the
    // moment Notehub queues them — required for the Request Update round-trip to be prompt
    // (same fix as the server's v1.9.17 real-time inbound sync).
    JAddBoolToObject(req, "sync", true);
    // Its fleet (tankalarm-viewer, which the routes ask for) is set in Notehub: hub.set takes none.
    J *hubRsp = notecard.requestAndResponse(req);
    if (hubRsp) {
      const char *hubErr = JGetString(hubRsp, "err");
      if (hubErr && hubErr[0] != '\0') {
        Serial.print(F("WARNING: hub.set failed: "));
        Serial.println(hubErr);
      }
      notecard.deleteResponse(hubRsp);
    } else {
      Serial.println(F("WARNING: hub.set returned no response"));
    }
  }
  
  Serial.print(F("Product UID: "));
  Serial.println(gConfig.productUid);

  // Retrieve the Notecard's unique device identifier (e.g., "dev:860322068012345").
  // hub.get returns the device serial in the "device" field.
  // card.uuid does NOT exist in the Notecard API.
  req = notecard.newRequest("hub.get");
  if (req) {
    J *rsp = notecard.requestAndResponse(req);
    if (rsp) {
      const char *uid = JGetString(rsp, "device");
      if (uid && uid[0] != '\0') {
        strlcpy(gViewerUid, uid, sizeof(gViewerUid));
      }
      notecard.deleteResponse(rsp);
    }
  }

  Serial.print(F("Viewer Device UID: "));
  Serial.println(gViewerUid);

  // Enable IAP DFU — Wireless for Opta carrier does NOT route AUX pins
  // (BOOT0, NRST, UART) needed for outboard DFU (ODFU). Use IAP instead.
  tankalarm_enableIapDfu(notecard);
}

static void ensureTimeSync() {
  tankalarm_ensureTimeSync(notecard, gLastSyncedEpoch, gLastSyncMillis);
}

static double currentEpoch() {
  return tankalarm_currentEpoch(gLastSyncedEpoch, gLastSyncMillis);
}

// When the server sends its next summary by its own clock, for the dashboard to show (0 = not known).
static double nextSummaryEpoch() {
  return tankalarm_computeNextAlignedEpoch(currentEpoch(), gSourceBaseHour, gSourceRefreshSeconds);
}

// Gives the Notecard's sessions with Notehub a length where the Notecard uses WiFi, so that it
// goes back to WiFi after an outage: without one it stays on cellular for as long as the cellular
// session lasts that the outage began (TankAlarm_NotecardSession.h has the why and the rules; the
// server does the same). loop() calls it at every pass. It asks the Notecard at the first pass
// after a start and then every five minutes, until the Notecard uses WiFi and its sessions have
// their length; a Notecard without WiFi is only asked. Not while the Notecard is marked
// unavailable: loop()'s health check asks it then. Each of its requests is kicked for, as the
// library waits up to 30 seconds for an answer. What came of it is printed when that changes, so
// once at every start. A build that names 0 minutes asks nothing and prints nothing.
static void serviceNotecardSession(unsigned long now) {
  if (!gNotecardAvailable || !gNotecardSession.due(now)) {
    return;
  }
  const ncsession::Outcome before = gNotecardSession.outcome();
  const ncsession::Outcome outcome = gNotecardSession.ask(notecard, now, dfuKickWatchdog);
  if (outcome == before) {
    return;
  }
  char line[160];
  ncsession::words(outcome, line, sizeof(line));
  Serial.println(line);
}

// Takes a summary up soon after it came in. (Up to v2.3.1 the viewer looked at the hours at which
// the server sends, and found the summary before: the new one was still on its way, and waited for
// the next look, 6 hours later.)
static void serviceSummaryInbox() {
  // While the Notecard does not answer, its health check in loop() asks for it.
  if (!gNotecardAvailable || (millis() - gLastSummaryLookMs) < SUMMARY_LOOK_INTERVAL_MS) {
    return;
  }
  gLastSummaryLookMs = millis();
  fetchViewerSummary();
}

// The hardware (MAC) address of the Ethernet interface as text in capitals, such as
// "A8:61:0A:50:0B:07", or "" where the network stack has none to tell.
//
// It is the board's own, which the Opta keeps from the factory. A sketch cannot set another: the
// Opta's Ethernet driver does nothing with an address that Ethernet.begin() is given. (The
// viewer used to work one out, from its settings, the Notecard's UID or a default, and to hand
// it over. The network never had it.)
//
// The stack can tell the address once the interface is there, and the first Ethernet.begin() of
// a start makes it. Before that the library's text is "ff:ff:ff:ff:ff:ff". Its other form,
// Ethernet.MACAddress(bytes), is not to be called before that at all: it reads the text through
// a pointer that is null then, and hands back whatever was in memory.
static void ethernetHardwareAddress(char *out, size_t outSize) {
  if (outSize == 0) {
    return;
  }
  const String text = Ethernet.macAddress();
  const bool none = text.equalsIgnoreCase("ff:ff:ff:ff:ff:ff");
  strlcpy(out, none ? "" : text.c_str(), outSize);
  for (char *p = out; *p != '\0'; ++p) {
    *p = (char)toupper((unsigned char)*p);
  }
}

// The interface is up and holds an address. (linkStatus() alone also says so while a link that came
// back still waits for the router's new answer.)
static bool ethernetHasAddress() {
  return Ethernet.linkStatus() == LinkON && !(Ethernet.localIP() == IPAddress(0, 0, 0, 0));
}

// The first Ethernet.begin() of a start makes the interface, which starts its hardware. Where that
// has failed there is no interface, and so no hardware address to tell.
static bool ethernetInterfaceMade() {
  char hardwareAddress[18];  // "A8:61:0A:50:0B:07" and its end
  ethernetHardwareAddress(hardwareAddress, sizeof(hardwareAddress));
  return hardwareAddress[0] != '\0';
}

// Asks the network stack for an address anew, and waits for nothing: ethernetHasAddress() tells
// when it is there.
static void askForAddress(EthernetAddress from) {
  const unsigned long noWait = 0UL;
  // No hardware address is handed to Ethernet.begin(): the interface uses the board's own.
  uint8_t *const boardsOwnAddress = nullptr;
  gEthernetAddress = from;
  dfuKickWatchdog();  // the first begin() of a start sets the hardware up, which takes a while
  Ethernet.end();     // what was asked for before: begin() would change nothing of it
  if (from == ETH_FROM_ROUTER) {
    Ethernet.begin(boardsOwnAddress, noWait);
  } else {
    const IPAddress ip(gConfig.staticIp[0], gConfig.staticIp[1], gConfig.staticIp[2], gConfig.staticIp[3]);
    const IPAddress gateway(gConfig.staticGateway[0], gConfig.staticGateway[1], gConfig.staticGateway[2], gConfig.staticGateway[3]);
    const IPAddress subnet(gConfig.staticSubnet[0], gConfig.staticSubnet[1], gConfig.staticSubnet[2], gConfig.staticSubnet[3]);
    const IPAddress dns(gConfig.staticDns[0], gConfig.staticDns[1], gConfig.staticDns[2], gConfig.staticDns[3]);
    Ethernet.begin(boardsOwnAddress, ip, dns, gateway, subnet, noWait);
  }
  dfuKickWatchdog();
  gEthernetTold = false;
  gEthernetAskedMs = millis();
}

// Asks for the address that the settings name: at a start, and with a new network profile.
static void beginEthernet() {
  gRouterPatienceMs = ETH_ROUTER_PATIENCE_MS;
  gRouterRetryMs = ETH_ROUTER_RETRY_MS;
  gHardwareRetryMs = ETH_HARDWARE_RETRY_MS;
  askForAddress(gConfig.useStaticIp ? ETH_FIXED : ETH_FROM_ROUTER);
}

static void printEthernetAddress() {
  char hardwareAddress[18];  // "A8:61:0A:50:0B:07" and its end
  ethernetHardwareAddress(hardwareAddress, sizeof(hardwareAddress));
  Serial.print(F("Using MAC: "));
  Serial.println(hardwareAddress);
  Serial.print(F("IP Address: "));
  Serial.println(Ethernet.localIP());
  Serial.print(F("Gateway: "));
  Serial.println(Ethernet.gatewayIP());
  gEthernetTold = true;
}

static void initializeEthernet() {
  Serial.print(F("Initializing Ethernet..."));
  Serial.print(gConfig.useStaticIp ? F(" (static) ") : F(" (DHCP) "));
  beginEthernet();
  // As a rule the address is there within seconds. Where it is not, serviceEthernet() goes on.
  while (!ethernetHasAddress() && (millis() - gEthernetAskedMs) < ETH_START_WAIT_MS) {
    safeSleep(ETH_POLL_MS);
  }
  if (ethernetHasAddress()) {
    Serial.println(F(" ok"));
    printEthernetAddress();
  } else {
    Serial.println(F(" no address yet: is the cable in, and the router on? The viewer goes on asking."));
  }
  gEthernetStarted = true;
}

// The network address, from every pass of loop(): see the note above ViewerConfig. It waits for
// nothing.
static void serviceEthernet() {
  const unsigned long now = millis();
  if ((now - gLastEthernetLookMs) < ETH_LOOK_INTERVAL_MS) {
    return;
  }
  gLastEthernetLookMs = now;

  const bool up = ethernetHasAddress();
  if (up && !gEthernetTold) {
    Serial.println(gEthernetAddress == ETH_FALLBACK ? F("Ethernet up on the fallback address")
                                                    : F("Ethernet up"));
    printEthernetAddress();
  } else if (!up && gEthernetTold) {
    Serial.println(F("Ethernet lost its link or its address"));
    gEthernetTold = false;
  }

  if (!up && !ethernetInterfaceMade()) {
    if ((now - gEthernetAskedMs) >= gHardwareRetryMs) {
      Serial.println(F("The network hardware did not start: trying again"));
      gHardwareRetryMs = (gHardwareRetryMs < ETH_HARDWARE_RETRY_MAX_MS / 2) ? gHardwareRetryMs * 2 : ETH_HARDWARE_RETRY_MAX_MS;
      askForAddress(gEthernetAddress);
    }
    return;
  }

  switch (gEthernetAddress) {
    case ETH_FROM_ROUTER:
      if (up) {
        gEthernetAskedMs = now;
        gRouterPatienceMs = ETH_ROUTER_PATIENCE_MS;
        gRouterRetryMs = ETH_ROUTER_RETRY_MS;
      } else if ((now - gEthernetAskedMs) >= gRouterPatienceMs) {
        Serial.println(F("No address from the router: trying the fallback address"));
        askForAddress(ETH_FALLBACK);
      }
      break;
    case ETH_FALLBACK:
      if (!up) {
        if ((now - gEthernetAskedMs) >= ETH_FALLBACK_LOOK_MS) {
          Serial.println(F("No link: asking the router again, whenever the link comes"));
          gRouterPatienceMs = ETH_ROUTER_PATIENCE_MS;
          askForAddress(ETH_FROM_ROUTER);
        }
      } else if ((now - gEthernetAskedMs) >= gRouterRetryMs) {
        Serial.println(F("On the fallback address: asking the router again"));
        gRouterRetryMs = (gRouterRetryMs < ETH_ROUTER_RETRY_MAX_MS / 2) ? gRouterRetryMs * 2 : ETH_ROUTER_RETRY_MAX_MS;
        gRouterPatienceMs = ETH_ROUTER_TRY_MS;
        askForAddress(ETH_FROM_ROUTER);
      }
      break;
    case ETH_FIXED:
      break;  // nothing to ask for: the stack takes the address with the link, whenever that comes
  }
}

static void handleWebRequests() {
  EthernetClient client = gWebServer.available();
  if (!client) {
    return;
  }
  // A browser's spare connection, on which it asks for nothing, gets no answer
  const unsigned long requestMs = tankalarm_webRequestComes(client, safeSleep);
  if (requestMs == 0) {
    client.stop();
    return;
  }

  String method;
  String path;
  String body;
  size_t contentLength = 0;
  bool bodyTooLarge = false;

  if (!readHttpRequest(client, requestMs, method, path, body, contentLength, bodyTooLarge)) {
    respondStatus(client, 400, "Bad Request");
    client.stop();
    return;
  }

  if (bodyTooLarge) {
    respondStatus(client, 413, "Payload Too Large");
    client.stop();
    return;
  }

  if (method == "GET" && path == "/") {
    sendDashboard(client);
  } else if (method == "GET" && path == "/contacts") {
    sendContactsPage(client);
  } else if (method == "GET" && path == "/api/sensors") {
    sendSensorJson(client);
  } else if (method == "GET" && path == "/api/contacts") {
    handleContactsGet(client);
  } else if (method == "POST" && path == "/api/contacts") {
    handleContactsPost(client, body);
  } else if (method == "POST" && path == "/api/request-update") {
    handleRequestUpdatePost(client);
  } else if (method == "GET" && path == "/api/github/update") {
    handleGitHubUpdateGet(client);
  } else {
    respondStatus(client, 404, "Not Found");
  }

  safeSleep(1);
  client.stop();
}

// `headersMs`: what tankalarm_webRequestComes() leaves for the headers.
static bool readHttpRequest(EthernetClient &client, unsigned long headersMs, String &method, String &path, String &body, size_t &contentLength, bool &bodyTooLarge) {
  method = "";
  path = "";
  contentLength = 0;
  body = "";
  bodyTooLarge = false;

  String line;
  bool firstLine = true;
  // BugFix v1.6.2 (M-15): Cap header count to prevent memory exhaustion
  // from malformed or malicious requests with excessive headers.
  uint8_t headerCount = 0;

  unsigned long start = millis();
  while (client.connected() && millis() - start < headersMs) {
    if (!client.available()) {
      safeSleep(1);
      continue;
    }

    char c = client.read();
    if (c == '\r') {
      continue;
    }
    if (c == '\n') {
      if (line.length() == 0) {
        break;
      }
      if (firstLine) {
        int space = line.indexOf(' ');
        if (space < 0) {
          return false;
        }
        method = line.substring(0, space);
        int nextSpace = line.indexOf(' ', space + 1);
        if (nextSpace < 0) {
          return false;
        }
        path = line.substring(space + 1, nextSpace);
        firstLine = false;
      } else {
        if (++headerCount > 32) {
          return false;
        }
        int colonPos = line.indexOf(':');
        if (colonPos > 0) {
          String headerKey = line.substring(0, colonPos);
          headerKey.trim();
          String headerValue = line.substring(colonPos + 1);
          headerValue.trim();
          if (headerKey.equalsIgnoreCase("Content-Length")) {
            contentLength = headerValue.toInt();
            if (contentLength > MAX_HTTP_BODY_BYTES) {
              bodyTooLarge = true;
              contentLength = MAX_HTTP_BODY_BYTES;
            }
          }
        }
      }
      line = "";
    } else {
      line += c;
      if (line.length() > 512) {
        return false;
      }
    }
  }
  if (firstLine) {
    return false;  // No whole request line came, so nothing is asked for that could be "Not Found"
  }

  if (contentLength > 0) {
    size_t readBytes = 0;
    unsigned long bodyStart = millis();
    while (readBytes < contentLength && client.connected() && millis() - bodyStart < 5000UL) {
      while (client.available() && readBytes < contentLength) {
        char c = client.read();
        body += c;
        readBytes++;
      }
      if (readBytes >= MAX_HTTP_BODY_BYTES) {
        bodyTooLarge = true;
        break;
      }
      if (readBytes < contentLength) {
        safeSleep(1);  // Yield CPU + kick watchdog while waiting for more data
      }
    }
    // A character that found no memory is missing, and what is left may still be read as JSON.
    if (body.length() != readBytes) {
      return false;
    }
  }

  return true;
}

static void respondJson(EthernetClient &client, const String &body) {
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: application/json"));
  client.println(F("Connection: close"));
  client.print(F("Content-Length: "));
  client.println(body.length());
  client.println(F("Cache-Control: no-cache, no-store, must-revalidate"));
  client.println();

  TankAlarmWebAnswer<EthernetClient> answer(client);
  answer.text(body.c_str(), body.length());
  answer.end();
}

static void respondStatus(EthernetClient &client, int status, const char *message) {
  const char *msg = message ? message : "";
  size_t len = strlen(msg);

  client.print(F("HTTP/1.1 "));
  client.print(status);
  client.print(F(" "));
  switch (status) {
    case 200: client.println(F("OK")); break;
    case 400: client.println(F("Bad Request")); break;
    case 404: client.println(F("Not Found")); break;
    case 413: client.println(F("Payload Too Large")); break;
    case 500: client.println(F("Internal Server Error")); break;
    case 503: client.println(F("Service Unavailable")); break;
    default: client.println(F("Error")); break;
  }
  client.println(F("Content-Type: text/plain"));
  client.println(F("Connection: close"));
  client.print(F("Content-Length: "));
  client.println(len);
  client.println();
  client.print(msg);
}

static void sendDashboard(EthernetClient &client) {
  sendHtmlPage(client, VIEWER_DASHBOARD_HTML);
}

static void sendContactsPage(EthernetClient &client) {
  sendHtmlPage(client, VIEWER_CONTACTS_HTML);
}

static void sendHtmlPage(EthernetClient &client, const char *html) {
  size_t htmlLen = strlen_P(html);
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: text/html; charset=utf-8"));
  client.println(F("Connection: close"));
  client.print(F("Content-Length: "));
  client.println(htmlLen);
  client.println(F("Cache-Control: no-cache, no-store, must-revalidate"));
  client.println();

  TankAlarmWebAnswer<EthernetClient> answer(client);
  answer.text(html, htmlLen);
  answer.end();
}

static void sendSensorJson(EthernetClient &client) {
  std::unique_ptr<JsonDocument> docPtr(new (std::nothrow) JsonDocument());
  if (!docPtr) {
    respondStatus(client, 500, "Out of Memory");
    return;
  }
  JsonDocument &doc = *docPtr;

  doc["vn"] = VIEWER_NAME;
  doc["vi"] = gViewerUid;
  doc["sn"] = gSourceServerName;
  doc["si"] = gSourceServerUid;
  // Integer epochs: a double that fits a float would be written with only 7 digits.
  doc["ge"] = (uint32_t)gLastSummaryGeneratedEpoch;
  doc["lf"] = (uint32_t)gLastSummaryFetchEpoch;
  doc["nf"] = (uint32_t)nextSummaryEpoch();
  doc["rs"] = gSourceRefreshSeconds;
  doc["bh"] = gSourceBaseHour;
  doc["sf"] = VIEWER_SUMMARY_FILE;
  doc["rc"] = gSensorRecordCount;
  doc["ls"] = (uint32_t)gLastSyncedEpoch;

  JsonArray arr = doc["sensors"].to<JsonArray>();
  for (uint8_t i = 0; i < gSensorRecordCount; ++i) {
    JsonObject obj = arr.add<JsonObject>();
    obj["c"] = gSensorRecords[i].clientUid;
    obj["s"] = gSensorRecords[i].site;
    obj["n"] = gSensorRecords[i].label;
    obj["k"] = gSensorRecords[i].sensorIndex;
    if (gSensorRecords[i].userNumber > 0) {
      obj["un"] = gSensorRecords[i].userNumber;
    }
    obj["l"] = gSensorRecords[i].currentValue;
    obj["a"] = gSensorRecords[i].alarmActive;
    obj["at"] = gSensorRecords[i].alarmType;
    obj["u"] = (uint32_t)gSensorRecords[i].lastUpdateEpoch;
    if (gSensorRecords[i].vinVoltage > 0.0f) {
      obj["v"] = gSensorRecords[i].vinVoltage;
    }
    if (gSensorRecords[i].objectType[0] != '\0') {
      obj["ot"] = gSensorRecords[i].objectType;
    }
    if (gSensorRecords[i].sensorType[0] != '\0') {
      obj["st"] = gSensorRecords[i].sensorType;
    }
    if (gSensorRecords[i].measurementUnit[0] != '\0') {
      obj["mu"] = gSensorRecords[i].measurementUnit;
    }
    if (gSensorRecords[i].hasChange24h) {
      obj["d"] = gSensorRecords[i].change24h;
    }
    if (gSensorRecords[i].sensorMa > 0.0f) {
      obj["ma"] = gSensorRecords[i].sensorMa;
    }
    if (gSensorRecords[i].contents[0] != '\0') {
      obj["ct"] = gSensorRecords[i].contents;
    }
    if (gSensorRecords[i].fault[0] != '\0') {
      obj["flt"] = gSensorRecords[i].fault;
    }
    if (gSensorRecords[i].snoozeEpoch > 0) {
      obj["sz"] = gSensorRecords[i].snoozeEpoch;
    }
  }

  // BugFix v1.6.2 (M-14): the document goes out without a String of the whole answer.
  // measureJson() gives the Content-Length.
  size_t jsonLen = measureJson(doc);
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: application/json"));
  client.println(F("Connection: close"));
  client.print(F("Content-Length: "));
  client.println(jsonLen);
  client.println(F("Cache-Control: no-cache, no-store, must-revalidate"));
  client.println();
  TankAlarmWebAnswer<EthernetClient> answer(client);
  serializeJson(doc, answer);
  answer.end();
}

// ============================================================================
// Outbound notes + contact management (v2.2.0)
// ============================================================================

// The JSON of `source` in `out`, or false with `out` as it was. What finds no memory is missing from
// a String, and serializeJson() does not tell: its count is the same.
static bool wholeText(JsonVariantConst source, String &out) {
  String text;
  serializeJson(source, text);
  if (text.length() == 0 || text.length() != measureJson(source)) {
    return false;
  }
  out = std::move(text);
  return true;
}

// Queue a note to Notehub with sync:true. Returns true when the Notecard accepted it.
// No offline buffering: callers surface failures to the UI so the user can retry.
static bool viewerSendNote(const char *file, JsonDocument &doc) {
  if (!gNotecardAvailable) {
    return false;
  }
  doc["_sv"] = NOTEFILE_SCHEMA_VERSION;
  String payload;
  if (doc.overflowed() || !wholeText(doc, payload)) {
    Serial.println(F("viewerSendNote: no memory for the note"));
    return false;
  }
  J *req = notecard.newRequest("note.add");
  if (!req) {
    gNotecardFailureCount++;
    return false;
  }
  JAddStringToObject(req, "file", file);
  JAddBoolToObject(req, "sync", true);
  J *body = JParse(payload.c_str());
  if (!body) {
    JDelete(req);
    return false;
  }
  JAddItemToObject(req, "body", body);
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #endif
#endif
  J *rsp = notecard.requestAndResponse(req);
  bool ok = false;
  if (rsp) {
    const char *err = JGetString(rsp, "err");
    ok = !(err && err[0] != '\0');
    if (!ok) {
      Serial.print(F("viewerSendNote failed: "));
      Serial.println(err);
    }
    notecard.deleteResponse(rsp);
  } else {
    Serial.println(F("viewerSendNote: no response from Notecard"));
    gNotecardFailureCount++;
  }
  return ok;
}

// GET /api/contacts — the viewer's copy of its server-stored contacts, and whether it is the
// server's list ("known"). The page sends back all that it gets here, so it gets all or an error.
static void handleContactsGet(EthernetClient &client) {
  JsonDocument doc;
  doc["synced"] = (uint32_t)gViewerContactsSyncedEpoch;
  doc["known"] = gViewerContactsKnown;
  if (gViewerContacts.length() > 0) {
    doc["contacts"] = serialized(gViewerContacts.c_str());
  } else {
    doc["contacts"].to<JsonArray>();
  }
  String out;
  if (doc.overflowed() || !wholeText(doc, out)) {
    respondStatus(client, 503, "The viewer is short of memory. Try again in a minute.");
    return;
  }
  respondJson(client, out);
}

// POST /api/contacts — full-list replace. Validates, updates the local copy, and queues
// the list to the server (viewer_contacts.qo). The server stores these with category
// "viewer" and enrolls them as recipients of its alarm texts and emails; the authoritative
// list returns in the next viewer summary (field "vc").
static void handleContactsPost(EthernetClient &client, const String &body) {
  static const char SHORT_OF_MEMORY[] = "The viewer is short of memory, so nothing was saved. Try again in a minute.";
  if (!gViewerContactsKnown) {
    respondStatus(client, 503,
                  "This viewer does not have the server's newest contacts, so nothing was saved. "
                  "Press Request Update on the dashboard and try again in a few minutes.");
    return;
  }
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    const bool noMemory = (err == DeserializationError::NoMemory);
    respondStatus(client, noMemory ? 503 : 400, noMemory ? SHORT_OF_MEMORY : "Invalid JSON");
    return;
  }
  JsonArrayConst incoming = doc["contacts"];
  if (incoming.isNull()) {
    respondStatus(client, 400, "Missing contacts array");
    return;
  }
  if (incoming.size() > MAX_VIEWER_CONTACTS) {
    respondStatus(client, 400, "Too many contacts (max 12)");
    return;
  }

  const double now = currentEpoch();
  JsonDocument note;
  note["vi"] = gViewerUid;
  note["t"] = (uint32_t)now;
  JsonArray arr = note["contacts"].to<JsonArray>();
  for (JsonVariantConst v : incoming) {
    const char *name = v["name"] | "";
    const char *phone = v["phone"] | "";
    const char *email = v["email"] | "";
    if (name[0] == '\0' || (phone[0] == '\0' && email[0] == '\0')) {
      respondStatus(client, 400, "Each contact needs a name and a phone or email");
      return;
    }
    const char *id = v["id"] | "";
    char newId[28];
    if (id[0] == '\0') {
      snprintf(newId, sizeof(newId), "vc_%lu_%u", (unsigned long)(now > 0.0 ? now : millis()),
               (unsigned)arr.size());
      id = newId;
    }
    JsonObject o = arr.add<JsonObject>();
    o["id"] = id;
    o["name"] = name;
    if (phone[0] != '\0') o["phone"] = phone;
    if (email[0] != '\0') o["email"] = email;
  }

  // The note and this viewer's own copy have to be whole before anything goes out: the server takes
  // away the contacts that a list lacks.
  String list;
  if (note.overflowed() || !wholeText(arr, list)) {
    respondStatus(client, 503, SHORT_OF_MEMORY);
    return;
  }

  // Queue to the server first — only adopt locally when the note was accepted, so the
  // local view never silently diverges from what the server will store.
  bool queued = viewerSendNote(VIEWER_CONTACTS_OUTBOX_FILE, note);

  JsonDocument response;
  response["success"] = queued;
  response["queued"] = queued;
  if (queued) {
    gViewerContacts = std::move(list);
    response["message"] = "Contacts queued to server";
    Serial.print(F("Viewer contacts queued to server ("));
    Serial.print((unsigned)arr.size());
    Serial.println(F(" contacts)"));
  } else {
    response["message"] = "Notecard unavailable - changes not saved, try again";
  }
  String out;
  serializeJson(response, out);
  respondJson(client, out);
}

// POST /api/request-update — ask the server to publish a fresh viewer summary now.
static void handleRequestUpdatePost(EthernetClient &client) {
  JsonDocument note;
  note["vi"] = gViewerUid;
  note["t"] = (uint32_t)currentEpoch();
  bool queued = viewerSendNote(VIEWER_REQUEST_OUTBOX_FILE, note);
  if (queued) {
    // serviceSummaryInbox() finds the answer within half a minute of its arrival.
    Serial.println(F("Update request queued to server"));
  }
  JsonDocument response;
  response["success"] = queued;
  response["message"] = queued ? "Update requested" : "Notecard unavailable - try again";
  String out;
  serializeJson(response, out);
  respondJson(client, out);
}

static void fetchViewerSummary() {
  uint8_t notesProcessed = 0;
  while (true) {
    // Kick watchdog between iterations — each note.get is a blocking I2C transaction
    #ifdef TANKALARM_WATCHDOG_AVAILABLE
      #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();
      #endif
    #endif
    // Safety cap: don't drain more than 20 notes per call to stay responsive
    if (++notesProcessed > 20) {
      Serial.println(F("fetchViewerSummary: cap reached, will drain remaining next cycle"));
      break;
    }
    J *req = notecard.newRequest("note.get");
    if (!req) {
      gNotecardFailureCount++;
      if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD && gNotecardAvailable) {
        gNotecardAvailable = false;
        Serial.println(F("Notecard unavailable - I2C health check will attempt recovery"));
      }
      return;
    }
    JAddStringToObject(req, "file", VIEWER_SUMMARY_FILE);
    // Peek without deleting — delete after successful processing for crash safety
    J *rsp = notecard.requestAndResponse(req);
    if (!rsp) {
      gNotecardFailureCount++;
      if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD && gNotecardAvailable) {
        gNotecardAvailable = false;
        Serial.println(F("Notecard unavailable - I2C health check will attempt recovery"));
      }
      return;
    }

    // Notecard responded — reset failure tracking
    if (!gNotecardAvailable) {
      gNotecardAvailable = true;
      gNotecardFailureCount = 0;
      Serial.println(F("Notecard recovered"));
    }
    gNotecardFailureCount = 0;
    gLastSuccessfulNotecardComm = millis();

    J *body = JGetObject(rsp, "body");
    if (!body) {
      notecard.deleteResponse(rsp);
      break;
    }

    char *json = JConvertToJSONString(body);
    double epoch = JGetNumber(rsp, "time");
    bool processedOk = false;
    if (json) {
      std::unique_ptr<JsonDocument> docPtr(new (std::nothrow) JsonDocument());
      if (docPtr) {
        JsonDocument &doc = *docPtr;
        DeserializationError err = deserializeJson(doc, json);
        NoteFree(json);
        if (!err) {
          handleViewerSummary(doc, epoch);
          processedOk = true;
        } else {
          Serial.print(F("Summary parse failed: "));
          Serial.println(err.c_str());
        }
      } else {
        NoteFree(json);
        Serial.println(F("OOM processing summary"));
      }
    }

    notecard.deleteResponse(rsp);

    // Only consume the note after successful processing
    if (processedOk) {
      J *delReq = notecard.newRequest("note.get");
      if (delReq) {
        JAddStringToObject(delReq, "file", VIEWER_SUMMARY_FILE);
        JAddBoolToObject(delReq, "delete", true);
        J *delRsp = notecard.requestAndResponse(delReq);
        if (delRsp) notecard.deleteResponse(delRsp);
      }
    } else {
      gViewerContactsKnown = false;  // the note may have held a newer list than this viewer has
      Serial.println(F("Deleting malformed summary note"));
      J *delReq = notecard.newRequest("note.get");
      if (delReq) {
        JAddStringToObject(delReq, "file", VIEWER_SUMMARY_FILE);
        JAddBoolToObject(delReq, "delete", true);
        J *delRsp = notecard.requestAndResponse(delReq);
        if (delRsp) notecard.deleteResponse(delRsp);
      }
      break;
    }
  }
}

static void handleViewerSummary(JsonDocument &doc, double epoch) {
  // Schema version check — warn if unexpected version
  if (!doc["_sv"].isNull()) {
    uint8_t sv = doc["_sv"].as<uint8_t>();
    if (sv != NOTEFILE_SCHEMA_VERSION) {
      Serial.print(F("WARNING: Viewer summary schema version "));
      Serial.print(sv);
      Serial.print(F(" (expected "));
      Serial.print(NOTEFILE_SCHEMA_VERSION);
      Serial.println(F(") — fields may be missing or changed"));
    }
  }

  const char *serverName = doc["sn"] | doc["serverName"] | "Tank Alarm Server";
  const char *serverUid = doc["si"] | doc["serverUid"] | "";
  strlcpy(gSourceServerName, serverName, sizeof(gSourceServerName));
  strlcpy(gSourceServerUid, serverUid, sizeof(gSourceServerUid));

  if (!doc["rs"].isNull()) {
    gSourceRefreshSeconds = doc["rs"].as<uint32_t>();
  } else if (!doc["refreshSeconds"].isNull()) {
    gSourceRefreshSeconds = doc["refreshSeconds"].as<uint32_t>();
  }
  if (gSourceRefreshSeconds == 0) {
    gSourceRefreshSeconds = VIEWER_SUMMARY_INTERVAL_SECONDS;
  }
  // Clamp refresh interval to sane bounds (1 hour to 24 hours)
  if (gSourceRefreshSeconds < 3600UL) gSourceRefreshSeconds = 3600UL;
  if (gSourceRefreshSeconds > 86400UL) gSourceRefreshSeconds = 86400UL;

  if (!doc["bh"].isNull()) {
    gSourceBaseHour = doc["bh"].as<uint8_t>();
  } else if (!doc["baseHour"].isNull()) {
    gSourceBaseHour = doc["baseHour"].as<uint8_t>();
  }
  // Clamp base hour to valid range (0–23)
  if (gSourceBaseHour > 23) gSourceBaseHour = 6;

  if (!doc["ge"].isNull()) {
    gLastSummaryGeneratedEpoch = doc["ge"].as<double>();
  } else if (!doc["generatedEpoch"].isNull()) {
    gLastSummaryGeneratedEpoch = doc["generatedEpoch"].as<double>();
  } else {
    gLastSummaryGeneratedEpoch = (epoch > 0.0) ? epoch : currentEpoch();
  }

  gSensorRecordCount = 0;
  JsonArray arr = doc["sensors"].as<JsonArray>();
  if (arr) {
    for (JsonVariantConst item : arr) {
      if (gSensorRecordCount >= MAX_SENSOR_RECORDS) {
        break;
      }
      SensorRecord &rec = gSensorRecords[gSensorRecordCount++];
      memset(&rec, 0, sizeof(SensorRecord));
      strlcpy(rec.clientUid, item["c"] | "", sizeof(rec.clientUid));
      strlcpy(rec.site, item["s"] | "", sizeof(rec.site));
      // No "Tank" placeholder: the dashboard shows an unlabelled sensor as "Sensor".
      strlcpy(rec.label, item["n"] | "", sizeof(rec.label));
      rec.sensorIndex = item["k"].is<uint8_t>() ? item["k"].as<uint8_t>() : gSensorRecordCount;
      rec.userNumber = item["un"].is<uint8_t>() ? item["un"].as<uint8_t>() : 0;
      rec.currentValue = item["l"] | (float)NAN;  // null: the sensor has given no reading yet
      rec.alarmActive = item["a"].as<bool>();
      strlcpy(rec.alarmType, item["at"] | (rec.alarmActive ? "alarm" : "clear"), sizeof(rec.alarmType));
      rec.lastUpdateEpoch = item["u"].as<double>();
      rec.vinVoltage = item["v"].as<float>();
      strlcpy(rec.objectType, item["ot"] | "", sizeof(rec.objectType));
      strlcpy(rec.sensorType, item["st"] | "", sizeof(rec.sensorType));
      strlcpy(rec.measurementUnit, item["mu"] | "", sizeof(rec.measurementUnit));
      if (!item["d"].isNull()) {
        rec.change24h = item["d"].as<float>();
        rec.hasChange24h = true;
      }
      rec.sensorMa = item["ma"].as<float>();
      strlcpy(rec.contents, item["ct"] | "", sizeof(rec.contents));
      strlcpy(rec.fault, item["flt"] | "", sizeof(rec.fault));
      rec.snoozeEpoch = item["sz"].as<uint32_t>();
    }
  }

  gLastSummaryFetchEpoch = currentEpoch();

  // #313 follow-up: server-pushed network profile (server settings -> Notehub ->
  // viewer). Applied once per revision; persists across reboots when QSPI
  // storage is available.
  if (doc["net"].is<JsonObjectConst>()) {
    applyServerNetConfig(doc["net"].as<JsonObjectConst>());
  }

  // v2.2.0: viewer-managed contacts echoed back by the server (authoritative list,
  // including any admin-side edits made on the server's contact directory).
  if (doc["vc"].is<JsonArray>()) {
    gViewerContactsKnown = wholeText(doc["vc"], gViewerContacts);
    if (gViewerContactsKnown) {
      gViewerContactsSyncedEpoch = gLastSummaryFetchEpoch;
    } else {
      Serial.println(F("Viewer contacts: no memory for the server's list, the one before stays"));
    }
  } else {
    // With "vcu" the server could not read its contacts, and some can be newer than this list. With
    // neither it has none: it is one up to v2.3.1, which sends no empty list, or they are damaged.
    gViewerContactsKnown = !(doc["vcu"] | false);
  }

  Serial.print(F("Viewer summary applied ("));
  Serial.print(gSensorRecordCount);
  Serial.println(F(" sensors)"));
}

// ========================== DFU Functions ==========================

/**
 * @brief Check GitHub releases API for a newer firmware version.
 *
 * Uses the Notecard web.get proxy so this works over cellular regardless of
 * whether Ethernet is connected.  Updates gGitHubUpdateAvailable and friends.
 */
static void checkGitHubForUpdate() {
  Serial.println(F("Checking GitHub for firmware updates..."));
  J *req = notecard.newRequest("web.get");
  if (!req) { return; }
  JAddStringToObject(req, "url",
    "https://api.github.com/repos/" GITHUB_REPO_OWNER "/" GITHUB_REPO_NAME "/releases/latest");
  JAddNumberToObject(req, "timeout", 30);
  J *hdrs = JCreateObject();
  if (hdrs) {
    JAddStringToObject(hdrs, "User-Agent", "TankAlarm-Viewer/" FIRMWARE_VERSION);
    JAddStringToObject(hdrs, "Accept",     "application/vnd.github.v3+json");
    JAddItemToObject(req, "headers", hdrs);
  }
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) { return; }
  int result = JGetInt(rsp, "result");
  if (result != 200) {
    Serial.print(F("GitHub API HTTP "));
    Serial.println(result);
    notecard.deleteResponse(rsp);
    return;
  }
  const char *bodyStr = JGetString(rsp, "body");
  if (!bodyStr || bodyStr[0] == '\0') {
    notecard.deleteResponse(rsp);
    return;
  }
  StaticJsonDocument<384> filter;
  filter["tag_name"] = true;
  filter["html_url"] = true;
  for (uint8_t i = 0; i < 8; ++i) {
    filter["assets"][i]["name"] = true;
    filter["assets"][i]["browser_download_url"] = true;
    filter["assets"][i]["size"] = true;
  }
  StaticJsonDocument<2048> doc;
  auto err = deserializeJson(doc, bodyStr, DeserializationOption::Filter(filter));
  notecard.deleteResponse(rsp);
  if (err) { return; }
  const char *tag = doc["tag_name"] | "";
  const char *url = doc["html_url"]  | "";
  if (tag[0] == 'v' || tag[0] == 'V') { ++tag; }
  if (tag[0] == '\0') { return; }
  gGitHubAssetAvailable = false;
  gGitHubAssetUrl[0] = '\0';
  gGitHubAssetSize = 0;
  char expectedAssetName[96];
  snprintf(expectedAssetName, sizeof(expectedAssetName), "TankAlarm-Viewer-v%s.bin", tag);
  JsonArray assets = doc["assets"].as<JsonArray>();
  if (!assets.isNull()) {
    for (JsonObject asset : assets) {
      const char *assetName = asset["name"] | "";
      if (strcmp(assetName, expectedAssetName) == 0) {
        const char *assetUrl = asset["browser_download_url"] | "";
        if (assetUrl[0] != '\0') {
          strlcpy(gGitHubAssetUrl, assetUrl, sizeof(gGitHubAssetUrl));
          gGitHubAssetSize = asset["size"] | 0;
          gGitHubAssetAvailable = true;
        }
        break;
      }
    }
  }
  strlcpy(gGitHubReleaseUrl, url, sizeof(gGitHubReleaseUrl));
  if (strcmp(tag, FIRMWARE_VERSION) != 0) {
    strlcpy(gGitHubLatestVersion, tag, sizeof(gGitHubLatestVersion));
    if (!gGitHubUpdateAvailable) {
      Serial.print(F("GitHub update available: v"));
      Serial.println(gGitHubLatestVersion);
    }
    gGitHubUpdateAvailable = true;
  } else {
    gGitHubUpdateAvailable = false;
    gGitHubLatestVersion[0] = '\0';
    gGitHubAssetAvailable = false;
    gGitHubAssetUrl[0] = '\0';
    gGitHubAssetSize = 0;
    Serial.println(F("Viewer firmware is up to date."));
  }
}

static bool attemptGitHubDirectInstall(String &statusMessage) {
  // Placeholder for direct Ethernet HTTPS install path.
  // Viewer policy is direct-first then Notehub fallback; this build currently
  // falls back to Notehub when direct install is unavailable.
  if (!gGitHubAssetAvailable || gGitHubAssetUrl[0] == '\0') {
    statusMessage = "matching Viewer .bin asset is missing";
    return false;
  }
  statusMessage = "direct HTTPS installer unavailable on current build";
  return false;
}

static void handleGitHubUpdateGet(EthernetClient &client) {
  JsonDocument doc;
  doc["available"]      = gGitHubUpdateAvailable;
  doc["latestVersion"]  = gGitHubLatestVersion[0] ? gGitHubLatestVersion : FIRMWARE_VERSION;
  doc["currentVersion"] = FIRMWARE_VERSION;
  doc["releaseUrl"]     = gGitHubReleaseUrl;
  doc["assetAvailable"] = gGitHubAssetAvailable;
  doc["assetUrl"] = gGitHubAssetUrl;
  doc["assetSize"] = gGitHubAssetSize;
  doc["assetNamingConvention"] = "TankAlarm-Viewer-vX.Y.Z.bin";
  String responseStr;
  serializeJson(doc, responseStr);
  respondJson(client, responseStr);
}

/**
 * @brief Check for firmware updates via Blues Notecard IAP DFU
 *
 * Queries the Notecard for available firmware updates. If an update is found
 * and ready, a build with MCUboot applies it by itself (headless device with
 * no UI). The released builds have none and are updated over USB: they say that
 * an update waits, and leave it in the Notecard.
 */
static void checkForFirmwareUpdate() {
  Serial.println(F("Checking for firmware update..."));

  TankAlarmDfuStatus status;
  if (!tankalarm_checkDfuStatus(notecard, status)) {
    Serial.println(F("DFU status request failed (no response)"));
    return;
  }

  if (status.error) {
    Serial.print(F("DFU status error: "));
    Serial.println(status.errorMsg);
    return;
  }

  if (status.downloading) {
    // The Notecard's work, not this board's: the next check looks again.
    Serial.println(F("DFU download in progress..."));
    return;
  }

#if defined(TANKALARM_DFU_MCUBOOT)
  if (status.firmwareLength > 0) {
    gDfuFirmwareLength = status.firmwareLength;
  }

  if (status.updateAvailable && status.version[0] != '\0') {
    // Check blacklist first
    if (tankalarm_isVersionBlacklisted(status.version)) {
      Serial.print(F("DFU: Version "));
      Serial.print(status.version);
      Serial.println(F(" is locally blacklisted. Skipping download."));
      return;
    }

    gDfuStatus = status;

    Serial.print(F("Firmware update available: v"));
    Serial.println(status.version);
    gDfuUpdateAvailable = true;
    strlcpy(gDfuVersion, status.version, sizeof(gDfuVersion));

    // Auto-apply: headless device with no UI — apply updates automatically
    Serial.println(F("Auto-enabling IAP DFU (MCUboot)..."));
    enableDfuMode();
  } else {
    Serial.println(F("No firmware update available"));
    gDfuUpdateAvailable = false;
    gDfuVersion[0] = '\0';
    gDfuFirmwareLength = 0;
    memset(&gDfuStatus, 0, sizeof(gDfuStatus));
  }
#else
  if (status.updateAvailable && status.version[0] != '\0') {
    Serial.print(F("Firmware v"));
    Serial.print(status.version);
    Serial.println(F(" waits in the Notecard, but this build is updated over USB only"));
  } else {
    Serial.println(F("No firmware update available"));
  }
#endif
}

#if defined(TANKALARM_DFU_MCUBOOT)
static void enableDfuMode() {
  if (!gDfuUpdateAvailable) {
    Serial.println(F("No DFU update available to enable"));
    return;
  }

  if (gDfuFirmwareLength == 0) {
    Serial.println(F("ERROR: No firmware length — run checkForFirmwareUpdate first"));
    return;
  }

  Serial.print(F("Enabling IAP DFU (MCUboot) for version: "));
  Serial.println(gDfuVersion);

  gDfuInProgress = true;

  // Viewer always uses "continuous" mode (Ethernet / High Power)
  bool success = tankalarm_performMcubootUpdate(
      notecard, gDfuStatus, "continuous", DEVICE_ROLE, dfuKickWatchdog);

  // If we get here, update failed (success path reboots via NVIC_SystemReset)
  if (!success) {
    Serial.println(F("IAP DFU update failed (MCUboot) — resuming normal operation"));
    gDfuInProgress = false;
  }
}
#endif

// ============================================================================
// Network Printing (JetDirect / Raw socket, port 9100)
// ============================================================================

/**
 * Convert a Unix epoch (UTC seconds) to a human-readable "YYYY-MM-DD HH:MM UTC" string.
 * Seconds are dropped (truncated): the printed report only needs the minute.
 * Uses Howard Hinnant's civil_from_days algorithm; no stdlib time functions required.
 *
 * @param epoch  Unix timestamp (seconds since 1970-01-01 00:00:00 UTC)
 * @param buf    Output character buffer
 * @param bufLen Size of buf (must be at least 24 bytes)
 */
static void epochToDateStr(double epoch, char *buf, size_t bufLen) {
  if (epoch < 0.0 || !buf || bufLen < 24) {
    if (buf && bufLen > 0) strlcpy(buf, "--", bufLen);
    return;
  }
  uint32_t t = (uint32_t)epoch / 60;  // whole minutes
  uint32_t min  = t % 60;  t /= 60;
  uint32_t hour = t % 24;  t /= 24;
  uint32_t days = t;

  // Howard Hinnant civil_from_days
  uint32_t z   = days + 719468UL;
  uint32_t era = z / 146097UL;
  uint32_t doe = z - era * 146097UL;
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  uint32_t y   = yoe + era * 400UL;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp  = (5 * doy + 2) / 153;
  uint32_t d   = doy - (153 * mp + 2) / 5 + 1;
  uint32_t m   = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) y++;

  snprintf(buf, bufLen, "%04u-%02u-%02u %02u:%02u UTC",
           (unsigned)y, (unsigned)m, (unsigned)d,
           (unsigned)hour, (unsigned)min);
}

/**
 * Check whether it is time to send a daily print job and, if so, dispatch one.
 *
 * The job fires once per UTC calendar day when:
 *   1. gConfig.printEnabled is true
 *   2. gConfig.printerIp is not 0.0.0.0
 *   3. The current UTC hour >= gConfig.printDailyHour
 *   4. A job has not already been sent today (gLastPrintDay tracks the day)
 *
 * On connect failure the day is NOT marked as done; the job is retried at most
 * once every PRINT_RETRY_INTERVAL_MS (15 min) until it succeeds or a new
 * UTC day begins.
 *
 * Called from loop().
 */
static void checkDailyPrint() {
  if (!gConfig.printEnabled) return;

  // Require a non-zero printer IP
  if (gConfig.printerIp[0] == 0 && gConfig.printerIp[1] == 0 &&
      gConfig.printerIp[2] == 0 && gConfig.printerIp[3] == 0) {
    return;
  }

  // Validate configuration — warn once and bail if misconfigured
  if (gConfig.printDailyHour > 23 || gConfig.printerPort == 0) {
    static bool sWarnedBadConfig = false;
    if (!sWarnedBadConfig) {
      Serial.println(F("Daily print: invalid config — printDailyHour must be 0–23 and printerPort must be non-zero"));
      sWarnedBadConfig = true;
    }
    return;
  }

  double epoch = currentEpoch();
  if (epoch < 1000000.0) return;  // Clock not yet synced (pre-1982)

  uint32_t epochSeconds = (uint32_t)epoch;
  uint32_t today        = epochSeconds / 86400U;  // Day index since 1970-01-01
  if (today == gLastPrintDay) return;             // Already printed today

  // Only fire at or after the configured UTC hour
  uint32_t secondsOfDay = epochSeconds % 86400U;
  uint8_t  currentHour  = (uint8_t)(secondsOfDay / 3600U);
  if (currentHour < gConfig.printDailyHour) return;

  // Reset the per-attempt throttle when a new UTC day begins so the first
  // attempt on a given day is never delayed by the previous day's attempt.
  if (today != gLastPrintAttemptDay) {
    gLastPrintAttemptMs = 0;
  }

  // Throttle retries — don't hammer the printer every loop() iteration
  unsigned long now = millis();
  if (gLastPrintAttemptMs != 0 && (now - gLastPrintAttemptMs) < PRINT_RETRY_INTERVAL_MS) {
    return;
  }
  gLastPrintAttemptDay = today;
  gLastPrintAttemptMs  = now;

  if (sendDailyPrintJob()) {
    gLastPrintDay = today;  // Mark success; suppress further attempts today
  }
}

// A connect to a host that does not answer waits inside the network stack, with nothing of this
// sketch running: for about 31 s when a printer in this network is switched off (no ARP answer; the
// figure is from the stack's code run on a PC, not from an Opta). The watchdog's 30 s end before
// that. Up to v2.3.1 the viewer then restarted, tried the printer again at once, and so restarted
// for as long as the printer was off. So while the connect runs, a ticker kicks the watchdog from
// its interrupt, PRINT_GUARD_KICKS times at most: a connect that never returns is still ended.
#define PRINT_GUARD_TICK_SECONDS 10
#define PRINT_GUARD_KICKS 3
static volatile uint8_t gPrintGuardKicksLeft = 0;

static void printGuardTick() {
  if (gPrintGuardKicksLeft > 0) {
    gPrintGuardKicksLeft = gPrintGuardKicksLeft - 1;
    dfuKickWatchdog();
  }
}

static bool connectPrinter(EthernetClient &printer, const IPAddress &address, uint16_t port) {
  static mbed::Ticker ticker;
  dfuKickWatchdog();
  gPrintGuardKicksLeft = PRINT_GUARD_KICKS;
  ticker.attach(mbed::callback(printGuardTick), std::chrono::seconds(PRINT_GUARD_TICK_SECONDS));
  const bool connected = printer.connect(address, port) != 0;
  ticker.detach();
  dfuKickWatchdog();
  return connected;
}

// The report on its way to the printer: in blocks, by the rules of an answer to a browser
// (TankAlarm_WebAnswer.h). A printer that takes nothing more in the middle of it (out of paper,
// switched off) is given up after a few tries. Written straight into the connection, every further
// piece of the page would wait 1.5 s for it.
struct PrinterText : public Print {
  explicit PrinterText(EthernetClient &printer) : text_(printer) {}
  size_t write(uint8_t c) override { return text_.write(c); }
  size_t write(const uint8_t *data, size_t length) override { return text_.write(data, length); }
  // Sends the rest. False when the printer did not take everything.
  bool end() { return text_.end(); }

 private:
  TankAlarmWebAnswer<EthernetClient> text_;
};

/**
 * Connect to the configured network printer and transmit a plain-text daily
 * fleet-snapshot report via Raw / JetDirect printing (TCP port 9100).
 *
 * Most network-capable laser, inkjet, and thermal printers accept plain ASCII
 * on port 9100 without any additional driver or protocol overhead.  A form-feed
 * character (0x0C) is appended so that the page is automatically ejected.
 *
 * The function is intentionally synchronous: it blocks until the job is
 * transmitted, the connection fails, or the printer takes nothing more.
 *
 * @return true when the printer took the whole page.
 */
static bool sendDailyPrintJob() {
  IPAddress printerAddr(gConfig.printerIp[0], gConfig.printerIp[1],
                        gConfig.printerIp[2], gConfig.printerIp[3]);

  Serial.print(F("Daily print: connecting to "));
  Serial.print(printerAddr);
  Serial.print(':');
  Serial.println(gConfig.printerPort);

  EthernetClient connection;
  if (!connectPrinter(connection, printerAddr, gConfig.printerPort)) {
    Serial.println(F("Daily print: could not connect to printer — will retry in 15 min"));
    return false;
  }
  PrinterText printer(connection);

  // ---- Report header ----
  char dateBuf[28];
  epochToDateStr(currentEpoch(), dateBuf, sizeof(dateBuf));

  printer.println(F("================================"));
  printer.println(F("   TANK ALARM DAILY REPORT"));
  printer.print(F("   "));   printer.println(gConfig.viewerName);
  printer.print(F("   "));   printer.println(dateBuf);
  printer.println(F("================================"));
  printer.println();

  // ---- Sensor rows ----
  if (gSensorRecordCount == 0) {
    printer.println(F("   No sensor data available."));
  } else {
    for (uint8_t i = 0; i < gSensorRecordCount; i++) {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
  #endif
#endif
      const SensorRecord &rec = gSensorRecords[i];

      printer.println(F("--------------------------------"));

      // Site / label / user number
      printer.print(F("   "));
      printer.print(rec.site[0] ? rec.site : "Unknown");
      if (rec.label[0]) {
        printer.print(F(" / "));
        printer.print(rec.label);
      }
      if (rec.userNumber > 0) {
        printer.print(F(" #"));
        printer.print((int)rec.userNumber);
      }
      printer.println();

      // Contents (e.g. Diesel), when configured
      if (rec.contents[0]) {
        printer.print(F("   "));
        printer.println(rec.contents);
      }

      // Reading, by the dashboard's card rules (TankAlarm_ViewerPrint.h): FAULT, float
      // switch ON/OFF, tank level in feet and inches, or value and unit.
      char valueLabel[12];
      char valueBuf[40];
      viewerPrintValueLine(rec.objectType, rec.sensorType, rec.measurementUnit, rec.currentValue,
                           rec.fault, valueLabel, sizeof(valueLabel), valueBuf, sizeof(valueBuf));
      printer.print(F("   "));
      printer.print(valueLabel);
      printer.println(valueBuf);

      // 24-hour change
      char changeBuf[32];
      if (rec.hasChange24h &&
          viewerPrintChangeLine(rec.objectType, rec.sensorType, rec.measurementUnit, rec.change24h,
                                changeBuf, sizeof(changeBuf))) {
        printer.print(F("   Change: "));
        printer.println(changeBuf);
      }

      // Alarm status ("Sensor fault" while the reading is a fault and no alarm is active)
      char statusBuf[64];
      viewerPrintStatusLine(rec.alarmActive, rec.alarmType, rec.snoozeEpoch > 0, rec.fault,
                            statusBuf, sizeof(statusBuf));
      printer.print(F("   Status: "));
      printer.println(statusBuf);

      // Last updated
      char updBuf[28];
      epochToDateStr(rec.lastUpdateEpoch, updBuf, sizeof(updBuf));
      printer.print(F("   Upd:    "));
      printer.println(updBuf);
    }
    printer.println(F("--------------------------------"));
  }

  // ---- Report footer ----
  printer.println();
  printer.println(F("================================"));
  printer.print(F("   "));
  printer.println(gViewerUid[0] ? gViewerUid : "Viewer");
  printer.print(F("   Firmware v"));
  printer.println(F(FIRMWARE_VERSION));
  printer.println(F("================================"));
  printer.println('\f');  // Form-feed — ejects the page on most printers

  // The printer has to have taken every block, and to be there still: one that closed the
  // connection in the middle of the job did not print it.  Returning false causes
  // checkDailyPrint() to retry rather than marking today done.
  if (!printer.end() || !connection.connected()) {
    safeSleep(100);
    connection.stop();
    Serial.println(F("Daily print: the printer did not take the whole page — will retry in 15 min"));
    return false;
  }
  safeSleep(500);
  connection.stop();

  Serial.println(F("Daily print job sent successfully"));
  return true;
}
