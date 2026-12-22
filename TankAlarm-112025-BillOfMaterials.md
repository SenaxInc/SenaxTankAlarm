# TankAlarm 112025 - Bill of Materials

**Checked against firmware:** 2.3.1  
**Platform:** Arduino Opta + Blues Wireless  
**Last Updated:** December 21, 2026 (parts; the prices are those of January 2026)

---

## Core Components

### Client System (Remote Tank Monitoring)

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1 | Arduino Opta Lite | AFX00003 | [Arduino USA Store](https://store-usa.arduino.cc/products/opta-lite) | Industrial controller (STM32H747XI) - $151. **For a site with a SunSaver MPPT take the Opta RS485 (AFX00001) or Opta WiFi (AFX00002) instead: the Lite has no RS-485 port**
1 | Blues Wireless for Opta | N/A | [Blues Store](https://shop.blues.com/collections/accessories/products/wireless-for-opta) | Cellular expansion with its Notecard (LTE Cat 1), two antennas and 10 years / 500 MB of data - $170
1 | Arduino Opta Ext A0602 (Optional) | AFX00007 | [Arduino USA Store](https://store-usa.arduino.cc/products/opta-ext-a0602) | 4-20mA analog expansion - $229
1 | 24V DC Power Supply | N/A | Various | DIN rail mount recommended - $30-50
1 | Solar Charge Controller that the client can read (Optional) | SunSaver MPPT (SS-MPPT-15L) | Morningstar dealers | Reports the battery, the panel and the load over Modbus. Needs the MRC-1 below
1 | RS-485 Adapter for it | MRC-1 | Morningstar dealers | MeterBus to EIA-485, between the SunSaver MPPT and the Opta's RS-485 terminals - ~$40
1 | Simple Solar Charge Controller (Optional) | SunKeeper-6 | [Solar Electric](https://www.solar-electric.com/mosupamoco6a.html) | Charges the battery but has no data link: the client cannot report the charger or the panel - ~$60
1 | Battery (Optional) | Optima D31T | [Walmart](https://www.walmart.com/ip/OPTIMA-YellowTop-Dual-Purpose-Battery-Group-d31t/579876980) | For backup/solar power - ~$250

### Server System (Office/Headquarters)

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1 | Arduino Opta Lite | AFX00003 | [Arduino USA Store](https://store-usa.arduino.cc/products/opta-lite) | Industrial controller - $151
1 | Blues Wireless for Opta | N/A | [Blues Store](https://shop.blues.com/collections/accessories/products/wireless-for-opta) | Cellular expansion with its Notecard (LTE Cat 1), two antennas and 10 years / 500 MB of data - $170
1 | Ethernet Cable | Cat5e/Cat6 | Various | RJ45 to local network - $5-10
1 | 24V DC Power Supply | N/A | Various | DIN rail mount recommended - $30-50

### Viewer System (Optional - Remote Display)

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1 | Arduino Opta Lite | AFX00003 | [Arduino USA Store](https://store-usa.arduino.cc/products/opta-lite) | Industrial controller - $151
1 | Blues Wireless for Opta | N/A | [Blues Store](https://shop.blues.com/collections/accessories/products/wireless-for-opta) | Cellular expansion with its Notecard (LTE Cat 1), two antennas and 10 years / 500 MB of data - $170
1 | Ethernet Cable | Cat5e/Cat6 | Various | RJ45 to local network - $5-10
1 | 24V DC Power Supply | N/A | Various | DIN rail mount recommended - $30-50

---

## Sensors & Accessories

### Tank Level Sensors

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1+ | Pressure Transmitter 4-20mA (0-5 PSI) | 626-06-CB-P1-E5-S1 | [Dwyer](http://www.dwyer-inst.com/configurator/index.cfm?Group_ID=98) | Bottom-mounted pressure sensor
1+ | Float Switch (N.C.) | 3BY75 | [Grainger](https://www.grainger.com/product/DAYTON-Float-Switch-3BY75) | High/low level detection. **Not read by firmware up to 2.4.0**, see [Known Limitations](README.md#-known-limitations)
N/A | Analog Voltage Sensor (0-10V) | Various | N/A | General purpose analog sensors

### M12 Connectors (for field wiring)

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
2+ | M12 Connector | 21033112400 | [Mouser](https://www.mouser.com/ProductDetail/617-21033112400) | Panel mount connector
2+ | M12 Plug Male | 21032211405 | [Mouser](https://www.mouser.com/ProductDetail/617-21032211405) | Field cable connector
2+ | M12 Plug Female | 21032212405 | [Mouser](https://www.mouser.com/ProductDetail/617-21032212405) | Field cable connector

### Field Wiring

The Opta has four relays of its own (10A, 250VAC, normally open), so no relay module is needed. Firmware up to 2.4.0 does not switch them yet, see [Known Limitations](README.md#-known-limitations).

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1 | Terminal Block | GTB-406 | [Home Depot](https://www.homedepot.com/p/Gardner-Bender-22-10-AWG-6-Circuit-Terminal-Block-1-Pack-GTB-406/202522482) | For field wiring

### Wiring & Cables

Qty | Component | Part Number | Link | Notes
--- | --------- | ----------- | ---- | -----
1 | Jumper Wire Kit (M-M) | MIKROE-513 | [Mouser](https://www.mouser.com/ProductDetail/932-MIKROE-513) | Prototyping connections
1 | Jumper Wire Kit (M-F) | MIKROE-512 | [Mouser](https://www.mouser.com/ProductDetail/932-MIKROE-512) | Prototyping connections

---

## Enclosures & Mounting

### Recommended Enclosures

Qty | Component | Link | Notes
--- | --------- | ---- | -----
1 | DIN Rail Mount Enclosure | Various | NEMA 4X rated for outdoor use
1 | DIN Rail (35mm) | Various | For mounting Opta controllers
1 | Cable Glands | Various | IP67 rated for outdoor installations

---

## Optional Components

### Solar Power System (Remote Sites)

Qty | Component | Link | Notes
--- | --------- | ---- | -----
1 | Solar Panel (50-100W) | Various | 12V nominal output
1 | Solar Charge Controller | Morningstar dealers | SunSaver MPPT with an MRC-1 adapter, if the client is to watch the battery and the panel; otherwise a SunKeeper-6 or equivalent
1 | Deep Cycle Battery | [Walmart](https://www.walmart.com/ip/OPTIMA-YellowTop-Dual-Purpose-Battery-Group-d31t/579876980) | Optima D31T or equivalent
1 | DC-DC Buck Converter (24V to 12V, 3A+) | Various (e.g. Victron Orion 24/12, DROK) | **REQUIRED for 24V battery banks.** By Arduino's datasheets the Opta may be supplied with 10.2-27.6V and the A0602 with 9.6-28.8V; a 24V bank reaches 28.2-30.6V while charging (absorption/equalization plus cold-weather temperature compensation), which exceeds these ratings. Power the Opta and A0602 from the buck's regulated 12V output. Not needed for 12V banks.
1 | Solar Panel Mounting Hardware | Various | Ground or pole mount

### External Antenna System (Optional — Recommended for Metal Enclosures)

The Blues Wireless for Opta includes **two SMA connectors** with **two LTE cellular antennas**. These are:

| Connector | Purpose | Required? |
|-----------|---------|----------|
| **MAIN** | Primary LTE cellular antenna (transmit + receive) | Yes — required for cellular operation |
| **DIV** | Diversity receive antenna (improves LTE Cat-1 downlink) | Optional — recommended for best signal |

> **Important:** Neither antenna is for Bluetooth or WiFi. Both are LTE cellular antennas. The Opta WiFi model has its own onboard Bluetooth radio that is separate from the Blues expansion module. GPS is integrated into the Notecard module itself and is not exposed via an external SMA connector on the Wireless for Opta.

The included stub antennas work well in open environments, but for installations inside **metal NEMA enclosures** or in **areas with weak cellular signal**, mounting external antennas on a pole significantly improves reliability. The Wireless for Opta uses a **wideband LTE Cat-1 Notecard** (Quectel EG91-NAX for North America) covering:

- **LTE Bands:** B2, B4, B5, B12, B13, B25, B26
- **WCDMA Bands:** B2, B4, B5
- **Frequency Range:** 698 MHz – 2700 MHz

External antennas should cover the full **698–2700 MHz** range for North American LTE.

#### Recommended Pole-Mount Omnidirectional LTE Antennas

Qty | Component | Frequency | Gain | Connector | Link | Notes
--- | --------- | --------- | ---- | --------- | ---- | -----
1-2 | Taoglas Barracuda OMB.698.B13N2 | 698–2700 MHz | 3–5 dBi | N-Female | [Taoglas](https://www.taoglas.com/product/barracuda-omni-698mhz-2-7ghz/) | Fiberglass radome, outdoor rated, pole mount ~$40-60
1-2 | Laird Connectivity MA950 | 698–2700 MHz | 2–3 dBi | N-Female | [Laird](https://www.lairdconnect.com/antennas/multiband-antennas) | Compact multiband omni, pole mount ~$25-45
1-2 | Panorama LPMM / LGMM Series | 698–2700 MHz | 2–5 dBi | N-Female | [Panorama](https://www.panorama-antennas.com/) | Wideband omni, IP67, pole mount ~$30-60
1-2 | Wilson Electronics 304421 | 700–2700 MHz | 3–5 dBi | N-Female | [Wilson](https://www.weboost.com/antennas) | Outdoor omni, pole mount ~$20-40
1-2 | PCTEL MLPV Series | 698–3100 MHz | 2–3 dBi | N-Female | [PCTEL](https://www.pctel.com/antenna-products/) | Permanent outdoor mount ~$35-55

> **Note:** You need **two** external antennas if you want full MAIN + DIV diversity. At minimum, one external antenna on the MAIN connector is required; the DIV antenna can be omitted (with reduced receive performance) or left as the included stub inside the enclosure.

#### SMA-to-N Adapter Chain

The Wireless for Opta has **SMA female** connectors. Most outdoor pole-mount antennas use **N-type** connectors. The recommended adapter chain from the Wireless for Opta SMA port to an external N-type antenna is:

```
[Wireless for Opta SMA-F] → SMA-M Pigtail Cable → SMA-F Bulkhead (enclosure wall)
    → SMA-M to N-M Adapter → N-M to N-M Coax Cable (LMR-400) → [Antenna N-F]
```

Qty | Component | Link | Notes
--- | --------- | ---- | -----
2 | SMA Male to SMA Female Bulkhead Adapter | [Mouser](https://www.mouser.com/) / [Digi-Key](https://www.digikey.com/) | Panel-mount pass-through for enclosure wall, IP67 rated ~$5-8 each
2 | SMA Male to SMA Male Pigtail Cable (6-12") | [Mouser](https://www.mouser.com/) / [Digi-Key](https://www.digikey.com/) | RG316 or LMR-195, connects Opta SMA to bulkhead ~$5-10 each
2 | SMA Female to N Male Adapter | [Mouser](https://www.mouser.com/) / [Digi-Key](https://www.digikey.com/) | Direct adapter, outdoor side of bulkhead ~$5-8 each
2 | N Male to N Male Coax Cable (LMR-400) | [Mouser](https://www.mouser.com/) / [Digi-Key](https://www.digikey.com/) | Low-loss cable, length as needed for pole run (3-25 ft) ~$15-40 each

> **Cable Selection:** Use **LMR-400** (or equivalent like Times Microwave LMR-400, CommScope CNT-400) for runs over 3 feet. LMR-400 has ~1.5 dB loss per 10 feet at 2 GHz vs. ~5 dB/10ft for RG-58. For short runs under 3 feet, LMR-195 or RG-316 is acceptable. Minimize total cable length to preserve signal quality.

> **Weatherproofing:** Apply self-amalgamating tape or weatherproof boots on all outdoor N-type connections to prevent moisture ingress.

---

## Blues Wireless Service

Item | Link | Notes
---- | ---- | -----
Blues Notehub Account | [notehub.io](https://notehub.io) | See [Blues' pricing](https://blues.io/pricing/) for what the free plan covers
Cellular Data | Comes with the Notecard | 500 MB in all, for up to 10 years

---

## Cost Estimates (USA Pricing, January 2026)

### Basic Client System
- Arduino Opta Lite: $151 (the RS485 and WiFi models cost more)
- Blues Wireless for Opta, with its Notecard: $170
- Power Supply: $30-50
- **Subtotal: ~$351-371**

### Basic Server System
- Arduino Opta Lite: $151
- Blues Wireless for Opta, with its Notecard: $170
- Power Supply: $30-50
- Ethernet Cable: $5-10
- **Subtotal: ~$356-381**

### Sensors (per tank)
- Pressure Transmitter (4-20mA): $150-250
- Float Switch: $50-100
- M12 Connectors/Cables: $50
- **Subtotal: ~$250-400 per tank**

### Analog Expansion (optional per client)
- Arduino Opta Ext A0602: $229

### Optional Solar System (per remote site)
- Solar Panel: $80-150
- Charge Controller: $60 (SunKeeper-6; a SunSaver MPPT with its MRC-1 costs more)
- Battery: $250
- DC-DC Buck Converter 24V→12V (24V banks only): $20-70
- Mounting Hardware: $50
- **Subtotal: ~$440-510** (add buck for 24V systems)

### Optional External Antenna System (per system in metal enclosure)
- Outdoor LTE Omni Antenna (x2): $40-120
- SMA Bulkhead Adapters (x2): $10-16
- SMA Pigtail Cables (x2): $10-20
- SMA-to-N Adapters (x2): $10-16
- N-Male Coax Cable LMR-400 (x2): $30-80
- Weatherproofing tape/boots: $5-10
- **Subtotal: ~$105-262** (for 2-antenna system)
- **Subtotal: ~$55-135** (for 1-antenna MAIN-only system)

**Note:** Prices shown are from USA vendors and do not include shipping or sales tax. International pricing may vary. Check vendor websites for current pricing and availability.

---

## Compatibility Notes

### Arduino Opta Models
- **Opta Lite** (AFX00003) - No RS-485, no WiFi/BLE. Fine for the server, the viewer and clients without a SunSaver MPPT
- **Opta RS485** (AFX00001) - RS-485, no WiFi/BLE. For clients that read a SunSaver MPPT
- **Opta WiFi** (AFX00002) - RS-485 and WiFi/BLE. As the RS485 model; the firmware does not use WiFi or BLE

### Blues Wireless for Opta Models
- **LTE Cat 1 North America** (992-00155-C)
- **LTE Cat 1 EMEA** (992-00156-C)

The Notecard is part of the expansion: none is bought separately.

### Blues Wireless for Opta Antenna Details
- The Wireless for Opta includes **2 SMA connectors** and **2 LTE stub antennas** (MAIN + DIV)
- **MAIN** antenna: Required for cellular operation (transmit + receive)
- **DIV** antenna: Optional diversity receive antenna — improves LTE Cat-1 downlink signal
- **Neither antenna is Bluetooth or WiFi** — both are LTE cellular only
- **GPS** is integrated into the Notecard module (u.FL on the M.2 card); not exposed as external SMA on the Wireless for Opta
- The Notecard inside is a **wideband LTE Cat-1** module (NOTE-WBNA / Quectel EG91-NAX for North America)
- For installations in metal enclosures or weak-signal areas, replace included stub antennas with external pole-mount antennas via SMA→N adapter chain (see Optional Components section)

### Sensor Compatibility
The system supports multiple sensor types:
- **4-20mA Current Loop** - Requires Arduino Opta Ext A0602
- **0-10V Analog** - Direct connection to the Opta's inputs I1-I8
- **Digital On/Off** - Direct connection to the Opta's inputs I1-I8 (not read by firmware up to 2.4.0, see [Known Limitations](README.md#-known-limitations))
- **Pulse (Hall RPM)** - Direct connection to the Opta's inputs I1-I8 (not read by firmware up to 2.4.0)

---

## Where to Buy

### Official Distributors (USA)
- **Arduino USA Store:** [store-usa.arduino.cc](https://store-usa.arduino.cc) - Arduino Opta products
- **Blues Wireless Shop:** [shop.blues.com](https://shop.blues.com) - Notecards and accessories
- **Mouser Electronics:** [mouser.com](https://mouser.com) - Electronic components, connectors
- **Digi-Key:** [digikey.com](https://digikey.com) - Electronic components
- **Newark:** [newark.com](https://newark.com) - Industrial electronics

### Industrial Suppliers (USA)
- **Grainger:** [grainger.com](https://grainger.com) - Sensors, switches, enclosures, power supplies
- **Automation Direct:** [automationdirect.com](https://automationdirect.com) - Industrial automation components
- **McMaster-Carr:** [mcmaster.com](https://mcmaster.com) - Mounting hardware, enclosures

---

**For detailed installation and wiring instructions, see:**
- Client: [TankAlarm-112025-Client-BluesOpta/README.md](TankAlarm-112025-Client-BluesOpta/README.md)
- Server: [TankAlarm-112025-Server-BluesOpta/README.md](TankAlarm-112025-Server-BluesOpta/README.md)
