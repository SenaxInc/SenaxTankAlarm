// Sample answers for the web pages of the server and the viewer (used by page_screenshots.js).
//
// Everything here is invented: the sites, the devices, the people and the readings. The field names
// are those the sketches send (sendClientDataJson(), sendHistoryJson(), handleContactsGet() and so
// on), so a field that is renamed in a sketch has to be renamed here too, or the page shows a gap.
//
// answersAt() gives them for a moment, in seconds since 1970. The pictures are all taken at NOW, where
// the browser's clock starts too: a picture changes only when its page does. The pages that --serve
// shows go by the computer's clock, as a browser does.

'use strict';

const NOW = Date.UTC(2026, 5, 15, 15, 0, 0) / 1000;  // 2026-06-15 10:00 AM in Chicago
const MINUTE = 60;
const HOUR = 3600;
const DAY = 86400;

const NORTH = 'dev:860000000000001';
const SOUTH = 'dev:860000000000002';
const STATION = 'dev:860000000000003';
const NEW_UNIT = 'dev:860000000000004';

function answersAt(now) {
  // One entry per sensor, as the server's registry holds it.
  const SENSORS = [
    { c: NORTH, s: 'North Lease', n: 'Crude Tank', k: 1, un: 1, l: 112.4, ma: 11.02, st: 'currentLoop',
      ot: 'tank', mu: 'inches', ct: 'Crude oil', d: 9.3, a: false, at: '', u: now - 22 * MINUTE },
    { c: NORTH, s: 'North Lease', n: 'Water Tank', k: 2, un: 2, l: 121.8, ma: 11.61, st: 'currentLoop',
      ot: 'tank', mu: 'inches', ct: 'Produced water', d: 14.6, a: true, at: 'high', u: now - 22 * MINUTE },
    { c: SOUTH, s: 'South Lease', n: 'Wellhead', k: 1, un: 3, l: 31.8, ma: 14.17, st: 'currentLoop',
      ot: 'gas', mu: 'psi', ct: 'Natural gas', d: -1.9, a: false, at: '', u: now - 5 * HOUR },
    { c: STATION, s: 'Pump Station', n: 'Pump Engine', k: 1, un: 4, l: 1185, st: 'pulse',
      ot: 'engine', mu: 'rpm', ct: '', d: 12, a: false, at: '', u: now - 8 * MINUTE },
    { c: STATION, s: 'Pump Station', n: 'Sump Float', k: 2, un: 5, l: 0, st: 'digital',
      ot: 'tank', mu: '', ct: 'Rain water', a: false, at: '', u: now - 8 * MINUTE },
  ];

  const CLIENTS = [
    { c: NORTH, s: 'North Lease', a: true, at: 'high', v: 12.98, ve: now - 9 * HOUR, fv: '2.3.1', os: 'ok' },
    { c: SOUTH, s: 'South Lease', a: false, v: 13.31, ve: now - 9 * HOUR, fv: '2.3.0', os: 'ok',
      sig: { bars: 1, rssi: -89, rsrp: -114, rat: 'lte', epoch: now - 9 * HOUR },
      sol: { init: 1, ok: 1, last: 1, spv: 1, ever: 1, epoch: now - 9 * HOUR } },
    { c: STATION, s: 'Pump Station', a: false, v: 13.62, ve: now - 9 * HOUR, fv: '2.3.1', os: 'ok' },
  ];

  function clientList() {
    const list = CLIENTS.map((client) => {
      const ts = SENSORS.filter((s) => s.c === client.c).map((s) => {
        const { c, s: site, ...rest } = s;
        return rest;
      });
      const newest = ts.reduce((a, b) => (b.u > a.u ? b : a));
      return { ...client, n: newest.n, k: newest.k, un: newest.un, l: newest.l, ma: newest.ma, u: newest.u,
               ot: newest.ot, mu: newest.mu, ts, tc: ts.length };
    });
    // Straight from the factory: the firmware's own names, and an input with nothing on it.
    const first = { n: 'Primary Tank', k: 1, l: 0, a: false, at: 'none', u: now - 14 * MINUTE, ot: 'tank', st: 'analog',
                    mu: 'inches' };
    list.push({ c: NEW_UNIT, s: 'Opta Tank Site', a: false, fv: '2.3.1', os: 'ok', n: first.n, k: first.k, l: first.l,
                u: first.u, ot: first.ot, mu: first.mu, ts: [first], tc: 1 });
    return list;
  }

  function serverPart() {
    return {
      n: 'Tank Alarm Server', cf: 'tankalarm-clients', pu: 'com.example.dispatch:tankalarm', gra: '',
      sp: '', ss: '', de: '', dh: 6, dm: 0, wrs: 60, soh: true, sol: true, soc: false, srh: 6, sds: true, ve: true,
      vn: { m: 0, ip: '192.168.1.15', gw: '192.168.1.1', sn: '255.255.255.0', dns: '1.1.1.1' },
      up: 1, ccva: true, cvva: false, pc: true, ps: false,
      ftp: { enabled: true, passive: true, backupOnChange: true, backupDaily: true, backupDailyHour: 2,
             backupDailyMinute: 0, restoreOnBoot: false, port: 21,
             host: '192.168.1.50', user: 'tankalarm', path: '/tankalarm/server', passwordSet: true,
             archiveHistory: true, ftpsEnabled: true, ftpsTrustMode: 0,
             ftpsFingerprint: 'AB'.repeat(32), ftpsTlsServerName: 'nas.example.com' },
    };
  }

  function clients() {
    return { srv: serverPart(), si: 'dev:860000000000099', nde: now + 20 * HOUR, lse: now - 30,
             fwv: '2.3.1', fwb: 'Jun 01 2026', sv: 5.02, sve: now - 10 * MINUTE, ncv: 5.02,
             dfuAvail: false, dfuProg: false, cs: clientList() };
  }

  // Two readings a day, the last one the sensor's value now: `step` per reading, and back to the bottom
  // every `period` readings, when a truck has emptied the tank.
  function readings(sensor, step, period, noise) {
    const out = [];
    for (let i = 89; i >= 0; i--) {
      const level = sensor.l - (i % period) * step + (i ? noise * Math.sin(i * 1.7) : 0);
      out.push({ timestamp: sensor.u - i * DAY / 2, level: Math.round(level * 10) / 10 });
    }
    return out;
  }

  function history() {
    const sensors = [
      { s: SENSORS[0], heightInches: 180, readings: readings(SENSORS[0], 4.6, 21, 0.6) },
      { s: SENSORS[1], heightInches: 144, readings: readings(SENSORS[1], 7.2, 15, 0.8) },
      { s: SENSORS[2], heightInches: 0, readings: readings(SENSORS[2], -0.03, 90, 1.2) },
    ].map((e) => ({ client: e.s.c, site: e.s.s, sensorIndex: e.s.k, userNumber: e.s.un, label: e.s.n,
                    heightInches: e.heightInches, objectType: e.s.ot, measurementUnit: e.s.mu, sensorType: e.s.st,
                    currentLevel: e.s.l, change24h: e.s.d, readings: e.readings }));
    const voltage = [];
    [[NORTH, 12.9], [SOUTH, 13.2]].forEach(([uid, v]) => {
      for (let i = 60; i >= 0; i--) {
        voltage.push({ timestamp: now - i * DAY / 2, client: uid,
                       voltage: Math.round((v + 0.25 * Math.sin(i * 0.9)) * 100) / 100 });
      }
    });
    const alarms = [
      { timestamp: now - 40 * MINUTE, site: 'North Lease', clientUid: NORTH, sensorIndex: 2, type: 'HIGH', level: 120.4,
        cleared: false },
      { timestamp: now - 8 * DAY, site: 'North Lease', clientUid: NORTH, sensorIndex: 2, type: 'HIGH', level: 120.9,
        cleared: true, clearedAt: now - 8 * DAY + 5 * HOUR },
      { timestamp: now - 19 * DAY, site: 'North Lease', clientUid: NORTH, sensorIndex: 1, type: 'LOW', level: 11.7,
        cleared: true, clearedAt: now - 18 * DAY },
    ];
    return { sensors, alarms, voltage,
             settings: { hotTierDays: 90, warmTierMonths: 24, ftpArchiveEnabled: true, lastFtpSync: now - 12 * DAY,
                         lastPrune: now - 9 * HOUR, totalPruned: 0 },
             dataInfo: { source: 'hot', hotTierSnapshots: true, ftpConfigured: true, warmTierAvailable: true,
                         coldTierAvailable: true, readingsPerSensor: 90 } };
  }

  function contacts() {
    return {
      contacts: [
        { id: 'contact_1', name: 'Sample Operator', phone: '+15555550101', email: 'operator@example.com',
          alarmAssociations: [] },
        { id: 'contact_2', name: 'Sample Pumper', phone: '+15555550102', email: '',
          alarmAssociations: [NORTH + '_2'] },
        { id: 'contact_3', name: 'Sample Office', phone: '', email: 'office@example.com', alarmAssociations: [] },
      ],
      smsAlertRecipients: ['contact_1', 'contact_2'], emailAlertRecipients: ['contact_1'],
      dailyReportRecipients: ['contact_1', 'contact_3'], serverSmsRecipients: ['contact_1'],
      adminEmailRecipients: ['contact_1'],
      smsOptOut: ['+15555550199'], emailOptOut: [],
      dailySchedule: { hour: 6, minute: 0, tzOffsetMinutes: -360, dstMode: 2 },
      sites: ['North Lease', 'South Lease', 'Pump Station'],
      alarms: SENSORS.filter((s) => s.k !== 2 || s.c === NORTH).map((s) => (
        { id: s.c + '_' + s.k, site: s.s, label: s.n, type: s.k === 2 ? 'high' : 'high/low' })),
    };
  }

  function calibration() {
    const at = [44, 31, 18, 5].map((d) => now - d * DAY);
    const mA = [6.21, 8.44, 10.02, 11.30];
    const level = [38.5, 72.0, 96.25, 115.5];
    const temp = [58, 66, 71, 79];
    return {
      calibrations: [{ clientUid: NORTH, sensorIndex: 1, learnedSlope: 15.14, learnedOffset: -55.7, learnedTempCoef: 0,
                       hasLearnedCalibration: true, hasTempCompensation: false, entryCount: 4, tempEntryCount: 4,
                       rSquared: 0.9996, lastCalibrationEpoch: at[3], configuredSlope: 15.63,
                       configuredSpecificGravity: 0.83,
                       minSensorMa: mA[0], maxSensorMa: mA[3], minLevelInches: level[0], maxLevelInches: level[3] }],
      logs: at.map((t, i) => ({ clientUid: NORTH, sensorIndex: 1, timestamp: t, sensorReading: mA[i],
                                verifiedLevelInches: level[i], temperatureF: temp[i], notes: i ? '' : 'Stick gauge' })),
    };
  }

  const SERVER_LOG = [
    [300, 'info', 'Server setup complete'],
    [290, 'info', 'Sensor registry loaded: 5 records'],
    [288, 'info', 'Hot tier restored: 3 sensors'],
    [120, 'info', 'Daily email queued'],
    [40, 'warn', 'ALARM: North Lease Water Tank high at 120.4 in'],
    [39, 'info', 'SMS alert queued for 2 recipients'],
    [22, 'info', 'Telemetry from North Lease'],
    [8, 'info', 'Telemetry from Pump Station'],
  ];

  function serialLogs(query) {
    const client = query.get('client') || '';
    const source = query.get('source') || 'server';
    const rows = source === 'server'
      ? SERVER_LOG.map(([min, level, message]) => ({ timestamp: now - min * MINUTE, message, level, source: 'server',
                                                     client: 'server' }))
      : [[15, 'Telemetry sent: Crude Tank 112.4 in'], [14, 'Telemetry sent: Water Tank 121.8 in'],
         [2, 'Serial logs requested by the server']]
          .map(([min, message]) => ({ timestamp: now - min * MINUTE, message, level: 'info', source: 'client',
                                      client }));
    return { logs: rows, meta: { source, requestedClient: client, staleSeconds: 1800, max: 50, since: 0,
                                 total: rows.length, lastAckEpoch: now - 2 * MINUTE, lastAckStatus: 'sent',
                                 lastRequestEpoch: now - 3 * MINUTE, lastLogEpoch: now - 2 * MINUTE,
                                 awaitingLogs: false } };
  }

  function transmissionLog() {
    const entries = [
      [4 * MINUTE, 'Pump Station', STATION, 'config', 'outbox', 'Config update dispatched'],
      [40 * MINUTE, '', '', 'sms', 'outbox', '2 recipient(s): North Lease Water Tank #2 high alarm 120.4 in'],
      [40 * MINUTE, '', '', 'email', 'outbox', '1 recipient(s): North Lease Water Tank #2 high alarm 120.4 in'],
      [3 * HOUR, 'Tank Alarm Server', '', 'viewer_summary', 'outbox', 'Viewer summary published'],
      [4 * HOUR, '', '', 'email', 'outbox', 'Daily sensor summary email'],
      [26 * HOUR, '', SOUTH, 'telemetry_request', 'outbox', 'On-demand telemetry update requested'],
    ].map(([ago, site, client, type, status, detail]) => (
      { timestamp: now - ago, site, client, type, status, detail }));
    return { entries, count: entries.length };
  }

  // What the configuration page sent for the North Lease client, with every field, and the client has
  // confirmed it. A test of the page (tests/host/server_pages) loads it, saves it, and checks that it
  // is still the same.
  function clientConfig() {
    const loop = (id, name, contents, fluidType, number, channel, high, low) => ({
      id, monitorType: 'tank', name, contents, number, userNumber: number, sensor: 'current', primaryPin: 0,
      secondaryPin: -1, loopChannel: channel, rpmPin: -1, hysteresis: 2, daily: true, upload: true, reportThreshold: 0,
      stuckDetection: true, calibrationEnabled: true, currentLoopType: 'pressure', sensorMountHeight: 4,
      sensorRangeMin: 0, sensorRangeMax: 7.5, sensorRangeUnit: 'PSI', loopPowerEnabled: true, loopPowerMode: 'dac',
      loopPowerPwmChannel: 0, loopPowerWarmup: 3000, loopPowerSampleDelay: 300, sensorMinVoltage: 10, fluidType,
      highAlarm: high, lowAlarm: low, alarmsEnabled: true, alarmSms: true,
    });
    return {
      config: {
        productUid: 'com.example.dispatch:tankalarm', deviceUid: NORTH, site: 'North Lease',
        deviceLabel: 'North Lease Tanks', clientFleet: 'tankalarm-clients', serverFleet: 'tankalarm-server',
        sampleSeconds: 1800, reportHour: 9, reportMinute: 0, dailyEmail: '', dailyReportOffsetMinutes: 120,
        powerSupply: 'grid', solarPowered: false, mpptEnabled: false, solarCharger: { enabled: false },
        voltageMonitor: 'vin-divider', vinMonitor: { enabled: true, pin: 0, r1Kohm: 22, r2Kohm: 47 },
        batteryConfig: { enabled: true, batteryType: 1, batteryTypeName: 'agm', nominalVoltage: 12 },
        solarOnlyConfig: { enabled: false, startupDebounceVoltage: 10, startupDebounceSec: 30, startupWarmupSec: 60,
                           sensorGateVoltage: 11, sunsetVoltage: 10, sunsetConfirmSec: 120,
                           opportunisticReportHours: 20, batteryFailureFallback: false, batteryFailureThreshold: 10 },
        sensors: [loop('A', 'Crude Tank', 'Crude oil', 'crudeOil', 1, 0, 168, 12),
                  loop('B', 'Water Tank', 'Produced water', 'water', 2, 1, 120, 10)],
        clearButtonPin: -1, clearButtonActiveHigh: false,
      },
      dispatch: { pending: false, attempts: 0, answered: true, lastDispatchEpoch: now - 6 * DAY,
                  lastAckEpoch: now - 6 * DAY + 11 * MINUTE, lastAckStatus: 'applied', configVersion: '9C41E07B' },
    };
  }

  function dfuStatus() {
    return { currentVersion: '2.3.1', buildDate: 'Jun 01 2026', buildTime: '09:30:00', updateAvailable: false,
             availableVersion: '', availableLength: 0, dfuMode: 'idle', dfuInProgress: false, dfuError: '',
             canInstall: false, updatePolicy: 1, githubAssetAvailable: false, githubDirectReady: false,
             selectedTarget: 'server', selectedTargetLabel: 'TankAlarm Server', selectedTargetChecked: false,
             selectedTargetUpdateAvailable: false, selectedTargetAssetAvailable: false,
             selectedTargetAvailableVersion: '', selectedTargetAssetNaming: '', selectedTargetDirectReady: false,
             selectedTargetCanFallbackToNotehub: false,
             selectedTargetStatusText: 'This server runs v2.3.1. Press Check for Update to look for a newer version',
             selectedTargetInstallEnabled: false, selectedTargetError: '', voltage: 5.02, notecardVoltage: 5.02,
             inputVoltage: 0, voltageEpoch: now - 10 * MINUTE, serverTime: now };
  }

  function emailFormat() {
    return { emailSubject: 'Daily Sensor Summary - {date}', companyName: 'Example Company', includeDate: true,
             includeTime: false, includeServerName: true, groupBySite: true, showSiteSummary: true,
             showSiteCapacity: false, fieldSensorIndex: true, fieldSensorName: true, fieldContents: true,
             fieldLevelInches: true, fieldLevelPercent: false, fieldLevelChange: true, fieldDeliveryIndicator: true,
             fieldLastReading: false, fieldSensorMa: false, fieldAlarmStatus: true, fieldCapacity: false,
             includeFleetSummary: true, summaryTotalSensors: true, summaryActiveAlarms: true, summaryDeliveries: true,
             summaryStaleWarning: true, numberFormat: 'decimal', dateFormat: 'us', changeStyle: 'arrow',
             useColors: true, useDividers: true };
  }

  // The log of South Lease's solar charger: 30 days, two of them dark, with the words that the figures
  // are made of (chargerlog::Copy::writePage() of the Common library's TankAlarm_ChargerLog.h).
  function chargerLog(query) {
    if (query.get('client') !== SOUTH) return { open: false, whole: false, days: [] };
    const read = now - 9 * HOUR;
    const hours = 20345;
    const volts = (raw) => (raw * 96.667) / 32768;
    const word = (v) => Math.round((v * 32768) / 96.667);
    const days = [];
    for (let n = 0; n < 30; ++n) {
      const dark = n === 11 || n === 12;
      const h = hours - 6 - 24 * n;
      const w = [h & 0xffff, (h >> 16) & 0xff, 0, word(dark ? 11.94 : 12.52 + (n % 3) * 0.04), word(dark ? 12.61 : 14.38),
                 dark ? 31 : 176 + (n * 7) % 40, 171 + (n * 5) % 9, 0, 0, word(dark ? 16.2 : 20.4 + (n % 4) * 0.2),
                 dark ? 0 : 92 + (n * 11) % 50, 0, dark ? 0 : 140 + (n * 13) % 80, 0, 0, 0];
      const round = (v, by) => Math.round(v * by) / by;
      days.push({ h, end: read - (hours - h) * HOUR, bMin: round(volts(w[3]), 100), bMax: round(volts(w[4]), 100),
                  in: w[5] / 10, out: w[6] / 10, pMax: round(volts(w[9]), 10), ab: w[10], eq: w[11], fl: w[12],
                  place: (29 - n + 7) % 32,
                  raw: w.map((v) => v.toString(16).toUpperCase().padStart(4, '0')).join(' ') });
    }
    return { open: false, read, hours, whole: true, days };
  }

  const SERVER_READS = {
    '/api/session/check': () => ({ valid: true }),
    '/api/clients': clients,
    '/api/client': clientConfig,
    '/api/charger-log': chargerLog,
    '/api/sensors': () => ({ sensors: SENSORS.map(({ ct, ...s }) => ({ ...s, cn: ct, ...(s.ma ? { mt: s.u } : {}) })) }),
    '/api/history': history,
    '/api/history/archived': () => ({ archives: [], ftpEnabled: true, manifestStatus: 'ok' }),
    '/api/location': (query) => ({ clientUid: query.get('client'), hasLocation: false }),
    '/api/contacts': contacts,
    '/api/calibration': calibration,
    '/api/serial-logs': serialLogs,
    '/api/transmission-log': transmissionLog,
    '/api/notecard/status': () => ({ connected: true, productUid: 'com.example.dispatch:tankalarm',
                                     serverUid: 'dev:860000000000099', syncMode: 'continuous' }),
    '/api/dfu/status': dfuStatus,
    '/api/email-format': emailFormat,
    '/api/github/update': () => ({ available: false, latestVersion: '2.3.1', currentVersion: '2.3.1', releaseUrl: '',
                                   outdatedClientCount: 0, outdatedViewerCount: 0, dfuUpdateAvailable: false,
                                   dfuVersion: '' }),
  };

  const VIEWER_READS = {
    '/api/sensors': () => ({
      vn: 'Tank Alarm Viewer', vi: 'dev:860000000000088', sn: 'Tank Alarm Server', si: 'dev:860000000000099',
      ge: now - 3 * HOUR, lf: now - 3 * HOUR + 40, nf: now + 3 * HOUR, rs: 21600, bh: 6, sf: 'viewer_summary.qi',
      rc: SENSORS.length, ls: now - 30,
      sensors: SENSORS.map((s) => ({ ...s, v: CLIENTS.find((c) => c.c === s.c).v })),
    }),
    '/api/contacts': () => ({
      synced: now - 3 * HOUR,
      known: true,
      contacts: contacts().contacts.map(({ id, name, phone, email }) => ({ id, name, phone, email })),
    }),
    '/api/github/update': () => ({ available: false, latestVersion: '2.3.1', currentVersion: '2.3.1', releaseUrl: '' }),
  };

  // The answers to what a page sends, where the page reads more out of them than that it went well.
  // `sent` is what the page sent. Nothing is kept of it.
  const SERVER_WRITES = {
    '/api/login': () => ({ success: true, session: 'sample' }),
    '/api/pause': (sent) => ({ paused: !!sent.paused }),
    '/api/refresh': clients,
    '/api/contacts': () => ({ success: true, saved: true, message: 'Contacts saved successfully' }),
    '/api/sms/optout': () => ({ success: true }),
    '/api/email/optout': () => ({ success: true }),
    '/api/sms/test': () => ({ success: true, recipients: 2 }),
    '/api/email/test': () => ({ success: true, recipients: 1 }),
    '/api/ftp-backup': () => ({ ok: true, message: 'Sample page: nothing was sent' }),
    '/api/ftp-restore': () => ({ ok: true, message: 'Sample page: nothing was fetched' }),
    '/api/ftp-test': () => ({ ok: true, message: 'Sample page: nothing was sent', steps: [] }),
    '/api/ftp-discover-fingerprint': () => ({ ok: false, error: 'Sample page: there is no FTPS server' }),
    '/api/dfu/check': () => ({
      ...dfuStatus(), selectedTargetChecked: true,
      selectedTargetStatusText: 'No newer version in Notehub or on GitHub. This server runs v2.3.1',
    }),
    '/api/dfu/enable': () => ({ success: true, message: 'Sample page: nothing is installed' }),
  };

  const VIEWER_WRITES = {
    '/api/request-update': () => ({ success: true }),
    '/api/contacts': () => ({ success: true }),
  };

  return {
    server: { reads: SERVER_READS, writes: SERVER_WRITES },
    viewer: { reads: VIEWER_READS, writes: VIEWER_WRITES },
  };
}

module.exports = { NOW, NORTH, SOUTH, STATION, NEW_UNIT, answersAt };
