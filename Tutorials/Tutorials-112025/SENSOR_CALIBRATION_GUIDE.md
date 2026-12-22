# Sensor Calibration Guide

**Making the shown level agree with the level you measured**

For firmware v2.3.1 (December 2026).

---

## Contents

1. [Do you need it?](#1-do-you-need-it)
2. [What the calibration does](#2-what-the-calibration-does)
3. [Get the settings right first](#3-get-the-settings-right-first)
4. [Take a calibration reading](#4-take-a-calibration-reading)
5. [Read the result](#5-read-the-result)
6. [Correct a mistake](#6-correct-a-mistake)
7. [Check it, and check it again](#7-check-it-and-check-it-again)
8. [Troubleshooting](#8-troubleshooting)
9. [Worksheet](#9-worksheet)

---

## 1. Do You Need It?

| Sensor | Calibration |
|--------|-------------|
| 4-20mA pressure sensor or ultrasonic sensor on a tank | Yes, on the **Calibration** page, as described here |
| 4-20mA gas pressure sensor | Works, but in firmware up to v2.3.1 the Client goes on using the uncalibrated pressure for its **alarms**: set the range right instead (section 3) |
| 0-10V sensor | No. Set the voltage range and the sensor range in the Client's configuration. In v2.3.1 these sensors read about 8% low, see [Known Limitations](../../README.md#-known-limitations) |
| Float switch | Nothing to calibrate. Measure the height at which it switches and write it into its name |

A tank sensor works without calibration: the level then comes from the sensor's range, its mount height and the fluid. Calibrate when a tape measure shows that this is off by more than you can accept.

---

## 2. What the Calibration Does

You tell the Server the true level, and it notes the milliamps that the sensor reported for it. From two or more such pairs it draws **one straight line** through the points (least squares):

```
level = slope × mA + offset
```

This line then replaces the calculation from range, mount height and fluid. The Server sends it to the Client with the Client's configuration, so that alarms use the same level as the dashboard.

Some things follow from that:

- The line corrects a wrong offset (mount height) and a wrong scale (fluid, range). It does **not** bend: more points make it more certain, but cannot follow a sensor that is not linear.
- It is about the **level**, in inches (or in the sensor's own unit). TankAlarm does not calculate gallons or barrels, so the shape of the tank does not matter here.
- A pair is worth as much as the measurement. A tape read to half an inch gives a line good to half an inch.

---

## 3. Get the Settings Right First

A calibration hides wrong settings instead of curing them. Open the Client's configuration (**Client Console → Configure**) and check, for each 4-20mA sensor:

| Field | What must be in it |
|-------|--------------------|
| **4-20mA Sensor Type** | **Pressure Sensor (Bottom-Mounted)** or **Ultrasonic Sensor (Top-Mounted)** |
| **Sensor Range** | The range on the sensor's label for 4 to 20mA, with its unit, for example 0-5 PSI |
| **Sensor Mount Height** | Pressure: the height of the sensor above the bottom of the tank. Ultrasonic: the distance from the sensor to the bottom. In inches |
| **Fluid Type** | The liquid. 5 PSI is 138 inches of water, but 163 inches of diesel |

> ⚠️ **Ultrasonic sensors, firmware up to v2.3.1:** the Server takes the range as inches, whatever unit you choose, so with a range in meters or feet the dashboard shows the tank nearly full all the time. Enter the range **in inches** (10m = 394in).

> ⚠️ **Level probes marked in meters, feet, inches or centimeters of water, firmware up to v2.3.1:** the Client and the Server take the numbers as PSI, so a 0-10m probe reads 30% too low and a 0-15ft probe more than twice too high. Enter the range **in PSI**: 10m of water = 14.22 PSI, 10ft of water = 4.34 PSI.

The fields are explained in the [Client Installation Guide, section 4](CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard).

---

## 4. Take a Calibration Reading

### Safety first

⚠️ Measuring a tank means ladders, open hatches and vapors.

- Never enter a tank or another confined space without the training, the permit and a second person.
- Hydrogen sulfide and hydrocarbon vapors kill without warning: use a gas monitor and stand upwind of the hatch.
- Ground yourself and use a non-sparking tape on tanks with flammable contents.
- Use fall protection, and do not lean over the edge.
- Follow the rules of the site.

### Step by step

The level must not change between the sensor's reading and your measurement. Pick a time when nobody fills or empties the tank, and let it settle for 10 minutes.

1. **Measure the level** with a gauge line or a tape, twice. Take the average if the two agree within half an inch. Otherwise measure again.
2. **Get a fresh reading.** On the dashboard press **Update** on the sensor's card, and wait until the card shows a new time: about 10 minutes for a Client on grid power, up to 2 hours for one on solar.
3. **Then open the Calibration page** (**Client Console → Open Calibration**) and choose the sensor under **Select Sensor**. The line below it shows the current that your level will be paired with, and how old it is. The Server pairs your level with the last milliamps that it has when you submit. (Up to v2.3.1 the page does not show the current, and pairs the one it had when it was opened: reload it before step 4.)
4. Enter the **Verified Level** in feet and inches. For a sensor that is not a tank there is one box, in the sensor's unit. 0 is a valid level.
5. **Notes**: who measured, and how. Up to 99 characters.
6. Press **Submit Calibration Reading**.

The **Reading Timestamp** is only a label for the entry. It does not make the Server look up an older sensor value.

Repeat this at another level. **Two readings are the minimum, and they should be at least 4mA apart**, better a quarter and three quarters of the tank. A third one in between shows whether the first two were good.

---

## 5. Read the Result

The table **Calibration Status** has a line per sensor:

| Column | Meaning |
|--------|---------|
| Status | **Learning**: one reading, no line yet. **Calibrated**: the line is in use |
| Data Points | Readings in use. Hover for the range in mA |
| R² Fit | How well the points lie on one line. With two points always 100%, so it says something from the third point on |
| Learned Slope | Inches per mA (or the sensor's unit per mA) |
| Drift from Original | How far the learned slope is from the one that the sensor's range and fluid give. **Drift Analysis**, at the end of the page, says it in full, with the specific gravity that the learned line fits |
| Last Calibration | When the line was last calculated |

A ⚠️ beside the sensor's name means that the line is weak. Hover over it: **Only 2 data points**, **Low R² fit (<95%)** or **Narrow sensor range (<4mA)**.

**Check the slope.** For a pressure sensor it should be close to

```
slope = range in PSI × 27.7 ÷ specific gravity ÷ 16
```

For 0-5 PSI that is 8.65 inches per mA in water, 10.2 in diesel, 7.2 in brine. If yours is off by more than 10%, a measurement, the range or the fluid is wrong. (Up to v2.3.1 **Drift from Original** always shows `--`: work it out by hand.)

Temperature compensation never starts, because the Server cannot fetch the weather it needs.

### When it takes effect

The dashboard uses the new line at once, from the next reading on. The Client gets it with its configuration: within 10 minutes on grid power, up to 2 hours on solar. Until then its alarms still use the old level.

Readings that are already in the history stay as they were calculated.

---

## 6. Correct a Mistake

A single reading cannot be deleted. **Reset** in the table deletes **all** readings of that sensor, and you start again. The Client gets its configuration once more, without the old line. If the message is red, the old line is still in use: press **Reset** again after a minute. Do the same when the Transmission Log says that the Client refused this configuration or never got it.

> ℹ️ In firmware up to v2.3.1 the Client is not told of a reset: it goes on using the old line for its alarms. After a **Reset**, open the Client's configuration and press **Save Configuration to Device**. That takes the old line out of the Client.

A reading taken outside 3.6 to 21mA (up to v2.3.1: outside 4 to 20mA) is listed, marked **(out of range)**, and not used.

---

## 7. Check It, and Check It Again

After the last reading, compare at a level that you did **not** use for the calibration. The difference should be no more than you can accept for that tank. Half an inch to an inch is realistic for a submersible pressure sensor and a tape.

| When | What |
|------|------|
| After a week, and after a month | Compare once with a tape |
| Every year | Compare at a low and at a high level |
| After changing the sensor, its position or the liquid | **Reset**, correct the settings, calibrate again |
| After an alarm that turned out to be false | Compare at once |

If the difference has the same size at every level, the offset moved: the sensor was shifted, or its zero point drifts. If it grows with the level, the scale is wrong: another liquid, or the wrong range.

### What is kept, and where

The Server keeps the readings and the lines on its own flash, for up to 20 sensors, and uses the first 100 readings of each. When all 20 places are taken, the page says so. **Reset** a sensor that you no longer need, such as one of a removed Client, and its place is free. (Up to v2.3.1 the page says "saved" for the readings of a 21st sensor, never uses them, and frees no place.) Both files are part of the [FTP backup](BACKUP_RECOVERY_GUIDE.md). The page has no export. Keep the worksheet below for your records.

---

## 8. Troubleshooting

| Problem | What to check |
|---------|---------------|
| The level is wrong by a fixed amount | Mount height (section 3), or calibrate |
| The level jumps around | Loose terminals, a pump beside the cable, liquid splashing on the sensor, too little loop voltage. Look at the mA on the card, not at the inches |
| Good at the measured points, bad in between | The sensor is not linear, or one reading was taken while the level moved. Reset and measure again with the tank at rest |
| **(out of range)** in the log | The Server had no valid mA for the sensor. Look at its card: a fault such as an open loop is shown there |
| R² under 95% | One reading does not fit. Compare the entries in the log with your notes |
| Calibrated, but the Client alarms at another level | It has not fetched its new configuration yet. In firmware up to v2.3.1 also: it is a gas sensor (section 1), or the sensor was reset (section 6) |
| "Unknown client/sensor" | The sensor has not reported yet, or the Client was removed |
| "The stored calibrations or client configurations could not be read just now" | The Server could not read its flash. Try again in a minute. Nothing was changed |
| "Calibration entry saved, but ..." in red | The reading is in the log. Do not enter it again. The message says what is missing, and what brings it in |

---

## 9. Worksheet

```
Site / tank: ____________________   Sensor: ____________________
Range: ________ to ________ (unit: _____)   Mount height: ______ in
Liquid: _________________   Client: dev:____________________

 #   Date, time     Measured level     mA on the card     By
 1   ____________   ____ ft ____ in    ______________     __________
 2   ____________   ____ ft ____ in    ______________     __________
 3   ____________   ____ ft ____ in    ______________     __________

Check at a level not used above:
     ____________   measured ______ in    shown ______ in    difference ____
```

---

## See Also

- [Dashboard Guide: Calibration](DASHBOARD_GUIDE.md#calibration)
- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md)
- [Wiring Diagram: 4-20mA sensors](WIRING_DIAGRAM.md#3-4-20ma-sensors-on-the-a0602)
- [Backup and Recovery](BACKUP_RECOVERY_GUIDE.md)
