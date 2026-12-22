# TankAlarm 112025 Server - Blues Opta

Central data aggregation server for TankAlarm system using Arduino Opta with Blues Wireless Notecard and Ethernet connectivity.

## Overview

The TankAlarm 112025 Server receives tank level data from multiple clients, displays real-time status on a web dashboard, sends SMS/email alerts, and enables remote client configuration. Key features include:

- **Web dashboard** - Real-time tank monitoring via Ethernet
- **Remote configuration** - Update clients from web interface
- **Alert distribution** - SMS and email notifications for alarms
- **Daily reports** - Scheduled email summaries
- **Fleet management** - Centralized control of multiple clients
- **Persistent storage** - LittleFS internal flash (no SD card needed)
- **Blues Notehub integration** - Cellular data aggregation

## Hardware

- **Arduino Opta Lite** - Industrial controller
- **Blues Wireless for Opta** - Cellular Notecard carrier
- **Ethernet connection** - RJ45 cable for network connectivity
- **12-24V DC power supply** - For continuous operation

## Quick Start

### 1. Hardware Setup
1. Install Blues Wireless for Opta carrier on Arduino Opta
2. Activate Notecard with Blues Wireless (see [blues.io](https://blues.io))
3. Connect Ethernet cable to local network
4. Connect 12-24V DC power supply

### 2. Software Setup
1. Install Arduino IDE 2.x or later
2. Install Arduino Mbed OS Opta Boards core via Boards Manager
3. Install required libraries:
   - **ArduinoJson** (version 7.x or later)
   - **Blues Wireless Notecard** (latest)
   - **Ethernet** (built-in)
   - LittleFS (built into Mbed core)
4. Open `TankAlarm-112025-Server-BluesOpta.ino` in Arduino IDE
5. Compile and upload to Arduino Opta
6. Access the web dashboard and set your Blues Notehub **Product UID** in **Server Settings**

**For detailed step-by-step instructions, see [INSTALLATION.md](INSTALLATION.md)**

**For Notecard I2C diagnostics/recovery, see [../Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md](../Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md)**

### 3. Blues Notehub Setup
1. Create account at [notehub.io](https://notehub.io)
2. Create a product for your tank alarm system
3. Create three fleets:
   - `tankalarm-server` - For the server device
   - `tankalarm-clients` - For all client devices
   - `tankalarm-viewer` - For viewer device(s)
4. Assign server Notecard to server fleet
5. Assign client Notecards to client fleet
6. Claim all Notecards into the product

**For detailed fleet setup, see [FLEET_SETUP.md](FLEET_SETUP.md)**

### 4. Access Web Dashboard
1. Power on the server and wait for Ethernet connection
2. Check serial monitor (115200 baud) for IP address
3. From a computer on the same network, navigate to: `http://<server-ip>/`
4. The dashboard displays real-time tank levels from all clients

## Web Dashboard Features

### Real-Time Monitoring
- **Tank Levels**: Current levels from all connected clients
- **Alarm Status**: Visual indicators for high/low alarms
- **Last Update**: Timestamp of most recent data from each client
- **System Status**: Server and client connectivity

### Client Configuration
Update client settings remotely via the dashboard:
- Site name and device label
- Server fleet name
- Sample interval and level change threshold
- Tank configurations (up to 8 per client)
- Individual tank alarms and calibration
- The solar panel's label, for a client that reads its SunSaver MPPT over RS-485
- The battery's capacity and model, beside its type and pack voltage

**Solar panel label.** For a client whose Voltage Monitor is *RS485 (SunSaver Modbus)*, the page shows a **Solar Panel** block for the figures on the panel's label sticker: the model, the rated power of one panel (Pmax, W), Vmp, Imp, Voc, Isc and the number of panels. They are saved with the client's settings as `solarPanel`, and only with the rated power: the page refuses the other figures without it, and figures out of range. The figures are typed into text fields that bring up a keypad for numbers, so that the page sees what was typed and can say what is wrong with it. A phone's keypad for numbers may offer only its region's decimal comma, so the page reads a figure of digits with one comma and one or two digits after it ("16,9", "4,14") with the comma as its point. It refuses any other comma in the rated power, Vmp, Imp, Voc or Isc (a thousands separator, as in "1,000", or one beside a point) with "Solar panel: the rated power has a comma that is not a decimal one. Write decimals as 70.5 or 70,5, and no thousands separator, as 1000." (naming the first figure that has one); a rated power of one to three digits, the first not 0, a point and three digits ("1.000", as many of the regions that write 16,9 write a thousand, which would be read as 1 W: a label gives the rated power to a tenth at the most), with "Solar panel: the rated power has a point that may be a thousands separator. Write a thousand as 1000, and decimals as 70.5 or 70,5."; a figure with text in it, such as "70 W", with what the figure must be ("Solar panel: the rated power must be a number of watts above 0 and at most 20000."); and a label that comes to under half a watt in all, which the server would read as no label and which is most likely a rated power typed in kW, with "Solar panel: 0.4 W is under half a watt, which the server reads as no label. Enter the rated power in watts, not kW." (for 0.4 W). While the block is hidden (another voltage monitor) its inputs are disabled: the browser and the page check none of them, they are not sent, and they keep what they hold, which a save sends once the block is shown again. The page disables them once the server has answered its first request, and not in its markup: a browser that brings the page back from its history (Back, or a tab that it restores) gives back what each input held, but nothing to an input that is disabled when it does so, and the figures typed would be lost. Chromium gives them back only once the page has loaded, and on every Back tried in Chromium 157 the server's answer came after that, from its cache too; other browsers were not tried. Until that answer the block stays hidden, as its markup has it, with what was given back in its inputs, and a save (Save, or Enter in a field) is stopped with "The page is still loading, so nothing was saved. Try again in a moment.": the form has no handler of its own until then, and the browser would load the page again, empty. From the client's next daily report on, the server judges the panel's days against the panels' rated power (the rated power of one panel times the number of panels), to say when the panel looks weak or too small for its site (below), and a lead-acid battery's size against it. Without a rated power it judges none of these. The other figures are kept for reference, and the client takes no notice of any of them. The block adds at most 275 bytes to the settings (103 for a typical label with every figure), which the server keeps, and sends to the client, only while they are under 4,096 bytes: a save that would go over is refused whole with "Config payload too large", and the stored settings stay as they were.

**What the panel's days say.** With the profile that each daily report carries (the last 24 hours by the half hour), the server reads the days it holds again at every day it takes, and says that the panel looks weak (its best half hour is under half the panels' rated power, and on 3 days near that best the battery took all it gave through the middle of the day), too small for its site (its best half hour is not under half the rated power, and on 5 of the last 7 days the battery took all it gave from morning to evening, so that it never filled), or shaded for part of the day (at the same half hour, on 4 days, it gave half or less of what it gave before and after; this needs no label). A day on which the power held flat after its best while the sun went down counts for neither weak nor too small: the battery was full at its best (in fog, or with a light load), and its charger, not the panel, set the power. Each shows on the site page as the client's badge (**Panel: looks weak**, **Panel: looks too small**, **Panel: looks shaded**) with the server's words in its details, as a line in the daily email, and as one email when it begins ("TankAlarm Solar Panel"), which is tried again until it is sent. Each stays said until the days no longer bear it out. Weak stays said while the best half hour of the days read is under 55% of the rated power, a little over the half that begins it, so that a day just over half does not end it only for it to be said again, with a second email, once that day has left the two weeks (on a day that lowers the rated power, half of the new figure ends it); too small is not said meanwhile. A full battery's best, and an overcast day's, can stay under that share, so weak said of a healthy panel at a light load (after two weeks of heavy overcast, say) can stay said for weeks or months, until a day read gives 55%. Weak is held through days with nothing to read (no profile, or snow on the panel), however many come, and while no day held is read, a day of the two weeks whose best poll gave half the rated power ends it, as does a lower rated power entered meanwhile (for a panel whose best is close to half its rated power, a poll at the bright edge of a cloud can end it so, and weak then begins again, with a second email, once days are read). The days held when a first or a higher rated power is entered do not count toward the 3 that begin it, as they may be of the panel that was there before (a panel added, say): a weak panel whose rated power is entered, or raised, is said to be weak once 3 such days have come since. Weak's words, the same on the badge, in the daily email, in its email and on the serial monitor, give the best half hour of the days read and its share of the rated power ("its best half hour in 3 days gave 18.1 W, under half its rated 70 W", and "about half" from half up to 55%), with its figure only where a day on which the battery took all the panel gave through the middle of the day gave it: on other days a full battery may have set it, and the words give its share alone. With no day read they say "its best half hour was about half its rated 70 W or less when last seen, and no day since has shown half of it". The badge's best of the last day beside them ("gave 36.0 W at best") is a poll's, which can be higher: a poll is not a half hour. Shaded stays said while 2 of the days read still show the dip at such a half hour and no day read gave it more than 70% of the most that the days gave before it, or after it, whichever is less: a day of thin haze, or one whose best the battery held down, does not end it. Then it is held through days that cannot show it (no report, overcast, snow on the panel, a day on which the battery filled), however many come: the server keeps, in its file too, the half hours where the days last gave half or less and, for each shadow, its shoulder, the most that the days read then gave before those half hours, or after them, whichever is less (a fourth shadow and any after it share the third's, the highest of theirs). A day on which the battery took all the panel gave through the middle of the day, and that gives one of those half hours three quarters of that shoulder or more, and of what it gave itself before and after (which must be half the shoulder or more), ends it, as on the first such day after a tree is felled; of two shadows at other times of day, it ends the one whose half hours it gives so, and the other still holds it. So what was taken away is said to shade the panel until such a day comes: that can take weeks where the battery fills before the shaded hours on days of sun, and a shadow near the start or end of the day that is taken away in autumn is said all winter and into spring (in simulated years, each of 4 taken away in October was said until between the end of March and early May). An email still owed while shade is held so gives no count of days, and says instead, with the shoulder in watts, that no such day with that much or more before and after that time has given that time three quarters of what it gave before and after it. Too small stays said through days that show nothing of the battery, however many come: no report (a client in `CRITICAL_HIBERNATE`, which it enters with its battery under 11.5 V and leaves at 12.2 V by default, sends none), overcast, fog until the afternoon, snow on the panel. It ends once more than 2 of the last 7 days show the battery filling (at its best the panel gave 60% or more of the most that the days read gave at that time of day, then under 60% of it while the sun was still well up, and the sun did not bring it back) and no more than 2 still show it taking all, or once the days read are all under half the rated power at their best (two weeks of heavy overcast, a glow through snow, or an overcast first day back after the client was away for longer than two weeks: below), which is a weak panel's best; while no day is read, its email leaves out the panel's best half hour. Of two days with a profile that ended less than 20 hours apart, only the newer one is read: a profile is of the 24 hours before its report, so a report sent sooner after the one before (the hour of the report moved earlier, or a client in its solar-only mode that sends one 20 hours after the one before and another at its hour) carries some of that one's sun again, which would otherwise count twice. Two read that ended 20 to 24 hours apart still share up to 4 hours (after a report that went out late, say), and shade counts a half hour of those once. A day keeps its profile only where the server takes the report's own time (its `t`, to which the client turned the profile's half hours): a report more than 10 minutes ahead of when it reached Notehub, from a client whose clock runs fast, ends its day at that time instead, with its other figures and without its profile: its half hours are of the fast clock, and from the time the report reached Notehub the newest of them would stand for the same hours of the day before. Only the days of the two weeks up to the newest are read, and only their polls count: the server keeps a client's last 14 reports, and after the client was away for longer (a flat battery, say), days from before would hide a panel that failed meanwhile, fill in the dip of a shadow that came, or count as days that show one. What was said is then held, or ended, by the days since alone, by the rules above: an overcast first day back ends too small, which is said again, with its email, once 5 of the last 7 days show it. The days since also begin what they show, as a new client's first days do: three dim days back say weak of a healthy panel, with its email, as they would of one that failed while the client was away, and weak ends on the first day back at 55% of the rated power or more.

**Estimates where no figure is entered.** Where a client's settings give no rated power or no Voc for its panel, the details of its panel badge end with what the panel's days have measured in their place, and with what each figure rests on: "Estimated from 23 clear days: about 52 W went into the battery for half an hour at its best (about 3.9 A). This is not the panel's rated power: enter the rated power printed on the panel." and "Estimated from 52 days the battery filled: the panel's open-circuit voltage is about 21 V." The power is the best half hour, to the watt, of the clear days on which the battery took all the panel gave from morning to evening: sunny days (covered by 20 hours of polls or more, with a best half hour of 90% or more of the best of the days read), as the margin below counts them, but without its test against the rated power, which an estimate must not rest on. It is what reached the battery, below the panel's rated power by what the charger and the wires lose, and by the heat and the sun's angle; its current is that power over 13.2 V for each 12 V of the battery, given only for a battery of 12 or 24 V. The Voc is the panel's highest voltage, to the volt, on the days the battery filled, when the charger held the panel back: days that show the battery filling, or sunny days whose power fell from their best and did not come back while the sun was up, as the rules above and below read them, and whose polls read the panel's voltage (3.0 V or more). A client whose charger does not give that voltage gets no Voc: its details keep saying that the open-circuit voltage is not estimated yet. Each figure is given once it rests on 3 such days, counted over two halves of the calendar year (January to June and July to December, by UTC): the half of the newest day and the half before it. It is the higher of the two halves' figures, so that a sunny half's figures outlast a dull half after it. The power is given from a tenth of a watt, as the best half hour of a clear day is measured: under half a watt at best on the days counted, the details say about 0 W, as for a panel that has failed, or one whose days counted were all dim (a clear day is clear beside the client's other days that the server reads, those of the two weeks up to the newest, so days under snow can be such days, and so can a client's first days, or its first days back after it was away for longer than two weeks, which are read alone). So the details give the reasons below only while too few days are counted (or for an estimate whose days come with a power of 0 or a Voc under 3.0 V, which only a damaged file of estimates can hold). The server takes each day into the estimates once, as the day arrives; a day that ended less than 20 hours after the one before it raises the figures but is not counted. Until a figure rests on 3 days the details give the reason: "Its power is not estimated yet: that takes 3 clear days on which the battery takes all the panel gives.", or, once the battery has filled on 3 days or more whose polls read the panel's voltage (the days that the Voc counts) and on at least twice as many of those as the clear ones counted, "Its power is not estimated: the battery fills before the panel's best hours."; and "Its open-circuit voltage is not estimated yet: that takes 3 days on which the battery fills." An estimate judges nothing and fills in nothing: the server judges no panel and no battery by one (it never says from one that a panel looks weak, too small or shaded, or that a battery is too big for it), no email, text or line of the daily email gives one, and it never fills a figure of the settings: the rules above and below go by the figures entered. A figure entered hides its estimate at once, from the save of the settings: the rated power hides the power and its current, the Voc hides the Voc, and with both entered the details say nothing of estimates. The estimate is kept meanwhile, and is shown again once the figure is taken out. A number of panels entered in place of another clears it, as its days were of other panels, and the estimate starts again a day after the end of the save's half hour, the half hour that the save falls in by a clock ten minutes ahead of the server's, as a day's report covers the 48 whole half hours before the one it goes out in by the client's clock, which can be up to ten minutes ahead of the server's while the server still takes the report's time from it (or after the newest day the server holds of the client, where that is later): no day that holds hours before the save goes in, neither the day under way at the save, whose best half hour can be the old panels', nor the day after it where its report goes out in the save's half hour a day later (it still holds that half hour), nor one that ended before the save, also where its report arrives after the save (a client that was off while its panels were changed sends the reports it held once it is back). A client whose clock is more than ten minutes ahead gives the estimate nothing, as its days are kept without their profiles (above), unless its report waited on its Notecard long enough for the server to take its time: the first day that goes in can then hold as much time before the save as the clock is ahead by more than ten minutes (a limit). A day can be longer than those 24 hours (one held over to the next report where a report could not carry it, or one whose report went out late), and its highest panel voltage is of all of it: the first day that goes in after the save gives no Voc, and does not count toward it, where the day before it ended before the end of the save's half hour. The day after the day under way, where it ends less than 20 hours after the estimate starts again (where the end of the save's half hour came less than 20 hours before the day under way ended), raises the figures but is not counted. So after more panels than before, the power comes back at the soonest after the fourth or the fifth day that ends after the save. While the server's clock is not set, the estimate starts again after the newest day the server holds of the client, and the day under way at the save goes in and is counted, so that the power can come back after the third day that ends after the save. After fewer panels it takes about two weeks more where they give under 90% of what the old ones gave at their best (three panels to two, say): their clear days are judged against the days read (of the last 14 days the server holds of the client, those of the two weeks up to the newest), and do not count as clear while the old panels' brighter days are among them. Where the client was away for longer than two weeks after the change, the old panels' days are no longer read, and its days back count at once. The Voc can wait as long: where the new panels give under 60% of what the old ones gave at the same time of day (two panels to one, but not three to two), a day on which their battery fills does not show it beside the old panels' days either, and the details say meanwhile that the open-circuit voltage is not estimated yet. A client of which the server holds no day yet has its days go in as they arrive, as with a first number. A first number entered, or one taken out, clears nothing. At a start and after a restore the server reads a client's settings into its estimate again before it takes in any more of the client's days, where the estimate holds a number of panels, so that another number (which a restore can bring) clears it before the new panels' days go in. While those settings cannot be read for lack of memory, the client's days wait (the server takes them for its panel as usual) and go in once it has read them (it tries again 5 minutes later), or, where a save of the settings reads them first, with the client's next day; a save that enters another number of panels passes them over, as the old panels' days. In three cases the old panels' days that came after the file of estimates was last written still go into the cleared estimate, as nothing kept the time of the change: a restart while no write of the file has worked since the save that changed the number, and such a save made while the server has not read that file yet, after a start or after a restore that brings the file (until the restored file is read; a file that does not read whole is tried again 5 minutes later).

**The file of estimates.** The server keeps the estimates in a file of their own, `/panel_estimates.ndjson`, apart from the panel's days: a head with the time of its save, `{"v":1,"t":1765040000}`, then a line for each client whose estimate holds a day, or was cleared by another number of panels where the server held a day of the client, such as `{"c":"dev:123456789012345","e":[1765000000,1,0,12],"p":[521,0,23,0,52,0,209,0]}` (100 bytes at most with a Notecard's id; the Common README gives the fields). The server writes the file at most once a day by the time in its head, whatever restarts come between, and only when an estimate has changed, as a day taken in changes one: once that time is 24 hours old, or at once when the head has no time or one ahead of the clock (the clock was set back), and never while the server's clock is not set. A write that fails is tried again 5 minutes later. Whatever the time in its head, the server also writes the file at once when a client that has an estimate is removed, when a save of a client's settings enters another number of panels and so clears an estimate where the server holds a day of the client (in the estimate or among its panel's days), before a firmware update when an estimate has changed, at every FTP backup and after a restore that brings the file; and within 5 minutes when it finds another number of panels as it reads a client's settings at a start or after a restore into an estimate that has a line in the file, and so clears it. Each write is counted in `flash.writes` of `/api/system-status`. The file's first save, and the first after it was moved aside (below), is made by a temporary file and a rename; every other write rewrites the file in one step, as the server does with the other files that it saves on its own schedule (the panel's days among them), which keeps the old contents whole through a power loss just as the other way does. On the Opta's file system a write in one step erases one of the two flash blocks that hold the directory of `/fs` once, where a save by a temporary file and a rename erases them 5 times between them, whatever the file's size (as measured with the LittleFS that the Opta mounts): 1 erase a day while clients report, 1 for each write at a removal, a change of the number of panels, a firmware update or a backup, and 2 at a restore that brings the file (the restore's own write of it, then the merge's), which Restore on boot makes at every start. At a start the server reads the file once it has read the panel's days; a file that does not read whole is tried again 5 minutes later, 6 times in all, and then given up. While the clients' saved settings are there and cannot be read (the server tries them again every minute), the file is not read at all: it waits for them, looked at again every 5 minutes without a try counted, as the line of a client that has settings and is not in the table of panels could not be told from a removed client's (below). The days that arrive meanwhile wait among the panel's days, and go into the estimates once the file is read. A file that is given up is not written over: the first write after that moves it aside, to `panel_estimates.ndjson.unread` (an older one there is replaced), and starts a new file. A file of which no line is a client's estimate while some line is passed over (one of another version, say, or one whose lines carry ids that no client can have) is not tried again: the first write moves it aside to `panel_estimates.ndjson.bad` in the same way. When such a move fails, nothing is written to the file until the server restarts.

**The estimates in the FTP backup.** Every FTP backup carries the file, as `panel_estimates.ndjson`: the server writes it just before the backup, also when nothing has changed (with no estimate, the head alone), once it has read the file at its start. A restore merges the file into what the server holds, client by client, and keeps the days of both records: each half-year takes the higher power and Voc and the larger count of each kind of day, and the newest day is the later of the two. Where both records were made with a number of panels entered and the two numbers differ, the newer record is kept whole. The line of a client that the server holds no settings of, as a removed client, is left out, and that of a client that has settings but is not in the server's table of panels is taken while the table has room. The server then reads each client's settings into its estimate again, before it takes in any more of the client's days where the estimate holds a number of panels: settings that enter another number than the estimate's (the restore may bring other settings) clear it, its newest day kept. Where the restored settings do not read (their reload failed), the server waits for them: until they read it takes no more of a client's days into an estimate that holds a number of panels, shows no estimate on the site page, and does not read a restored file of estimates. The file is then written at once, with the clears that the read of the settings made. A restore from a backup made before the server kept estimates counts the file among those that failed (its answer says "... files restored, 1 failed" where no other file failed, and names `panel_estimates.ndjson` in `failedFiles`), as it counts any file that a backup lacks, and the server keeps the estimates it holds and reads the settings into them again in the same way, writing a clear within 5 minutes. Under FTPS the backup waits 65 s before each file after the first, to let the Opta's network sockets drain, so the file makes every FTPS backup about 65 s longer. The restore takes each file through the buffer that the backup uploads it from, of 24,576 bytes (`FTP_MAX_FILE_BYTES`), so the file comes back whatever the clients' ids are: for 20 clients at the widest figures it has 2,023 bytes with a Notecard's ids ("dev:" and 15 digits, 19 characters), and 2,583 with ids of 47 characters, the longest the server holds. (The restore's own buffer used to take a file of 2,046 bytes under FTPS and 2,047 under plain FTP, less than the file has with ids of more than 20 characters.)

**Battery capacity and model.** Beside the battery's type and pack voltage, the page has two fields for the battery: **Battery Capacity (Ah)**, the capacity of the whole bank in amp hours from its label (for lead-acid, the 20-hour rate: two 75 Ah batteries side by side make 150 Ah, and two in series for 24 V make 75 Ah), and **Battery Model**, up to 40 characters, kept for reference. They are saved with the client's settings in `batteryConfig`, as `capacityAh` (whole amp hours from 1 to 5000: the page rounds what is typed) and `model`, and the model only with a capacity: the page refuses a model without one, and a capacity out of range. The capacity is a text field with a keypad for numbers, as the panel's figures are, and the page reads a decimal comma in it as in theirs ("75,5" is saved as 76 Ah): it refuses any other comma with "Battery: the capacity has a comma that is not a decimal one. Write decimals as 75.5 or 75,5, and no thousands separator, as 1000.", a thousand written with a point as in the rated power ("1.000", which would be saved as 1 Ah) with "Battery: the capacity has a point that may be a thousands separator. Write a thousand as 1000, and decimals as 75.5 or 75,5.", and text, such as "75 Ah", with "Battery: the capacity must be a number of amp hours from 1 to 5000." For no battery and for LiPo the two are hidden and their inputs disabled: neither is checked or sent, and they keep what they hold. The client takes no notice of either. From the client's next daily report on, the server judges the battery with its capacity, type and voltage, and without a capacity it judges neither the battery's size nor its days of backup. While the figures are typed, for a lead-acid battery (AGM, SLA, gel or flooded) of 12 or 24 V on a client with the *RS485 (SunSaver Modbus)* monitor, the page works out the current that the panels' rated power gives the battery at a clear noon (about three quarters of it, 77%, at 14.5 V for a 12 V battery) and shows a note under the Solar Panel block: "Note: this battery is on the big side for the panel" from C/13 to C/20 (C/11 to C/20 for a flooded battery), and "Warning: this battery is too big for the panel" at C/21 or slower, each with its figures and the panel that a better rate takes. The note never stops a save.

The server says three things of the battery, read again with every day it takes:

- **Too big for its panel**: with the panel's label entered, the panels' rated power charges a lead-acid battery at C/21 or slower at a clear noon (77% of it, at 14.5 V for each 12 V of battery), under the C/20 that it needs to fill, so the battery never quite fills, and sulfates. This goes by the settings alone.
- **The panel barely keeps up** with the site's use: on its best sunny day of the last two weeks on which the battery took all the panel gave from morning to evening, the panel put back under 2.5 days of the site's use (2.1 for lithium, which gives back more of its charge). The day's energy counts each half hour with sun whole, at the power that the client's polls read in it, so a link that misses part of the day does not make the panel look smaller, as it does not make the use larger (that is per 24 hours covered). It takes 2 such days or more, which make up at least half of the sunny days, to begin: where the battery fills on most sunny days the site has a surplus, and nothing is said. Once it is said, its harvest is read with 1 such day or more, which make up at least a quarter of the sunny days, and days that show nothing of the harvest (no report, overcast, snow on the panel) hold it, through a change to or from a lithium battery as well, as nothing can judge it then: otherwise they would end it only for the next such day to say it again, with a second email. It ends at the figure in the table below, or once the battery fills on 2 sunny days or more (the panel's power fell from its best and did not come back while the sun was up) and the days on which it took all make up under a quarter of the sunny days. A panel that is said to be too small for its site (the battery never fills), or weak, gets that instead, which says more.
- **Few days of backup**: the battery's usable charge (half its capacity, 80% for lithium) lasts under 3 days of the site's use.

| Battery type | Too big / on the big side (the note) | Barely keeps up: begins / ends | Usable | Few days of backup: begins / ends |
|---|---|---|---|---|
| AGM, SLA, gel | C/21 or slower / C/13 to C/20 | under 2.5 days / at 2.8 or more | 50% | under 3.0 days / at 3.3 or more |
| Flooded | C/21 or slower / C/11 to C/20 | under 2.5 / at 2.8 | 50% | under 3.0 / at 3.3 |
| LiFePO4, Li-ion | not judged: lithium fills at any rate | under 2.1 / at 2.4 | 80% | under 3.0 / at 3.3 |
| Custom | not judged: its chemistry is not known | as lead-acid | 50% | under 3.0 / at 3.3 |
| None, LiPo, or a pack other than 12 or 24 V | not judged | not judged | | not judged |

Each of the three shows on the site page as the client's badge (**Battery: too big for the panel**, **Panel: barely keeps up**, **Battery: only 2.8 days of backup**) with the server's words in its details; as a line in the daily email; and as one email when it begins ("TankAlarm Battery" for the battery, "TankAlarm Solar Panel" for the panel), which is tried again until it is sent, as the panel's emails are. These emails and the panel's, while still owed, wait when a person has changed a figure of the settings that their verdict reads (the rated power, or the battery's capacity, type or voltage) since the client's last daily report: the next one judges the days again with the new figures, and the email then goes out with them, or not at all where they no longer bear it out. The emails of a panel that drops out or is shaded read none of these figures, and never wait. An email of the panel or the battery that does not fit the server's buffer for email alerts (2,304 bytes with the recipients' addresses, whose length nothing limits) even without its message id is dropped, which the serial monitor and the Transmission Log ("Alert payload too large") show, and counts as told: it is not tried again, while the badge and the daily email still say what it would have told. The note of a battery on the big side shows only in the badge's details, under **Panel OK** too, and on the config page. The badge's details also give the site's use, or, where a capacity is entered for a battery that the server judges, say that it is not measured (but not beside a panel that barely keeps up, which a week that shows nothing of the use holds without one: below), and how many days of it the battery's usable charge lasts once the backup judges that use (with 3 measured days of the last week to begin, and 1 while its warning is said), so that under 3 days of backup never show without its warning.

The site's use is what the charger's LOAD output gave on a typical day of the last week (the median of the days measured, once there are 3 of them; 1 keeps a warning said), with the SunSaver's own draw of 35 mA added (its datasheet's figure: 10 Wh a day at 12 V, 20 Wh at 24 V), which neither of its current readings sees. So the use is measured only where the TankAlarm takes its power from the LOAD output. Wired to the battery's posts, its draw does not pass that output, the use reads as nothing (a typical draw under 40 mA, reckoned at the pack's nominal 12 or 24 V, counts as none), and neither the panel's keeping up nor the days of backup is judged. On the LOAD output the TankAlarm is behind the charger's low voltage disconnect, which cuts its days short while the battery is flat. So once the margin or the backup is said, and no day of the last week that the server judges (20 hours of polls) has the use, days that polls covered for 6 hours or more hold it with any use over the 40 mA that they give, and end it where none of them has the figure, or theirs is under the 40 mA: otherwise it could end while the battery is flat, and begin again, with a second email, once it is back. They begin neither. A week in which polls covered no day for 6 hours shows nothing of the use, as a few hours could give any figure (as where the daily report comes a few hours after the disconnect lets the TankAlarm back on, and the disconnect cuts it off again before its next copy of the day to flash): it begins neither, and holds one said without a use, while what else ends it still does (too small or weak, or the days showing the panel keeping up, for the margin; the capacity taken out, for the backup; a change of the settings, below). While days cut short hold one alone, its figure is not given, as a figure from those days could say the opposite: the words say that the panel barely keeps up with the site's use, or that the battery holds few days of it, its email gives the rest without the figure (or, while a week that shows nothing of the use holds it, the site and those words alone), and the badge of such a backup reads **Battery: little backup**, without the use or the days. A change of the settings that could make it less true, a bigger battery say, has it judged on those days' use that day, and ends it where they show none. The client's README says what to check on the bench before the use is trusted. The capacity adds 16 bytes to the settings for 75 Ah, and the model 11 more than its length in UTF-8 (32 for "Optima YELLOWTOP D31T"). A save that would take the settings to 4,096 bytes or more is refused whole with "Config payload too large: the server keeps at most 4,095 bytes of a client's settings. Leave out what is not needed: the battery's model, the solar panel's model and its figures other than the rated power, or optional sensor settings." The page shows each of its messages for 300 ms a word, and never under 3 s, so that one as long as this can be read.

### Server Configuration
Configure server behavior:
- Server name
- Client fleet name (for routing)
- SMS phone numbers (primary, secondary, tertiary)
- Email recipients for daily reports
- Daily report schedule (time of day)

### API Endpoints

The server exposes a simple REST API:

- `GET /` - Web dashboard (HTML)
- `GET /client-console` - Client configuration console (HTML)
- `GET /serial-monitor` - Server + client serial log viewer (HTML)
- `GET /calibration` - Calibration dashboard (HTML)
- `GET /api/tanks` - Tank records (JSON)
- `GET /api/clients` - Client metadata + cached configs (JSON)
- `GET /api/calibration` - Calibration status (JSON)
- `GET /api/serial-logs?...` - Fetch serial logs (JSON)
- `GET /api/serial-export?...` - Download serial logs (CSV)
- `POST /api/pin` - Set/verify/change admin PIN
- `POST /api/config` - Update server settings and/or push client configuration (PIN required)
- `POST /api/refresh` - Trigger manual refresh of a client (PIN required)
- `POST /api/relay` - Send relay command to a client (PIN required)
- `POST /api/relay/clear` - Clear a relay alarm on a client tank (PIN required if PIN configured)
- `POST /api/pause` - Pause/resume Notecard processing (PIN required if PIN configured)
- `POST /api/ftp-backup` - Backup configs to FTP (PIN required)
- `POST /api/ftp-restore` - Restore configs from FTP (PIN required)

Example: Push config to client
```bash
curl -X POST http://server-ip/api/config \
  -H "Content-Type: application/json" \
  -d '{
    "client": "dev:xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
    "config": {
      "sampleSeconds": 1800,
      "tanks": [
        {
          "id": "A",
          "name": "North Tank",
          "highAlarm": 110.0,
          "lowAlarm": 18.0
        }
      ]
    }
  }'
```

## Configuration

### Server Configuration

Stored in `/server_config.json` on LittleFS. Default values:

```json
{
  "serverName": "Tank Alarm Server",
  "clientFleet": "tankalarm-clients",
  "smsPrimary": "+15555555555",
  "smsSecondary": "+15555555555",
  "smsTertiary": "",
  "emailPrimary": "alerts@example.com",
  "emailSecondary": "",
  "dailyReportHour": 7,
  "dailyReportMinute": 0
}
```

### Client Configuration Cache

The server caches configuration for each client in `/client_configs/<device-uid>.json`. This allows the dashboard to display current client settings.

## Operation

### Data Flow

1. **Clients → Server**:
   - Clients send telemetry, alarms, and daily reports
   - Data routed via Blues Notehub using fleet targeting
   - Server receives notes in `.qi` inbox files

2. **Server Processing**:
   - Polls Notecard for incoming notes every 5 seconds
   - Processes telemetry to update dashboard
   - Handles alarms and triggers SMS/email
   - Aggregates daily reports

3. **Server → Clients**:
   - Configuration updates pushed from web interface
   - Routed via Blues Notehub using device-specific targeting
   - Clients receive and apply configuration immediately

### Alert Processing

When an alarm is received:
1. Server detects alarm in incoming `alarm.qi` note
2. Composes SMS message with tank details
3. Queues SMS for delivery via Blues Notehub
4. Updates dashboard to show alarm status
5. Logs alarm in system memory

**The weather in a solar panel alarm.** A panel under snow and a panel that failed look the same from the client: no sun. So the alarm of a panel without sun (`panel_dark`) names snow only where the National Weather Service forecast some for the site in the time without sun, with how much and for when ("4 in of snow was forecast there for Dec 19: check for snow first."). Where none was forecast, the text says that, with the clouds that were ("Forecast there: mostly cloudy, no snow."). Where the server has no forecast for that time, it says nothing of the weather. The alarm goes out in each case, and waits for nothing.

- **What the server asks for.** For each client whose solar panel it hears of, it asks `api.weather.gov` over HTTPS for the site's forecast, every 6 hours: a free service of the United States, without a key or an account, and for places there only. The first request comes 3 minutes after a start, and there is one a minute at the most. After a request without an answer there is none for an hour, after the next for two, and so on up to a day; the other clients' turns then come first, so that one site's trouble does not keep the others' forecasts away. The server needs a way out to the internet for it (DNS and port 443). Without one the alarms go without the weather, and nothing else changes.
- **Where the site is** the client's Notecard tells: its GPS position, or the cell tower's where GPS is off. The server asks the client for it where it has none, and again when it is 30 days old, with a note once a day until the answer comes.
- **What goes out** is the site's latitude and longitude to two decimals of a degree (about a kilometre), and after that the name of the forecast's grid cell. Nothing else of the site, the client or the server does.
- **A request holds up the server**, its web pages and its reading of notes, for as long as it lasts: a few seconds as a rule, about 45 at the most. It waits until no browser has asked for anything for 10 seconds, but for no more than 10 minutes. Each leaves a line in the serial log (source `weather`, for example "GET /gridpoints/TSA/47,98: HTTP 200 in 2400 ms"), and a forecast that was taken a second one with the client's record as it then is.
- **What counts as snow**: a tenth of an inch or more, forecast for the time since the last steady sun. (Snow of the alarm's own quarter of a day comes too late to be why there was no sun the day before.) Snow with a day of air at 39 °F (4 °C) or more after it is taken to have melted. Where only a trace was forecast, or the forecasts do not cover all of the time, the text speaks neither of snow nor of none. The alarm's hours leave out the time in which the client did not read the panel (it was off, say). Its daily reports have how much of each day it did read, and from them the server works out how long ago the last steady sun can have been. It says that there was no snow only of all the time since then, and not in a client's first days, when there are too few reports for that. This is what was forecast, not what fell: the text says where to look first, not what is there.
- **The service's certificate is not checked**, as the server has no list of the authorities to check it by. Somebody on the way could answer in the service's place, and an alarm's text would then name snow that was not forecast, or say that none was. Whether an alarm goes out does not depend on it.
- What was forecast is kept for a week with the client's metadata, so it is there again after a restart.

The code is in `TankAlarm_PanelWeather.h`, `NwsHttp.h` and the sketch (`servicePanelWeather()`), and is host-tested in `tests/host/panel_weather` and `tests/host/nws_http`. A build with `PANEL_WEATHER_ENABLED` set to 0 asks for no weather, and its alarms speak of none.

### Daily Reports

The server generates daily reports:
1. Aggregates data from all clients at scheduled time
2. Formats email with current levels and changes
3. Queues email for delivery via Blues Notehub
4. Includes alarm history and status summary

### FTP Backup and Restore

With FTP or FTPS enabled, the server backs its files up to the FTP server (on demand, or after a change of the settings), restores them from there, and stores a month's history and a removed client's records there (see `HISTORICAL_DATA_ARCHITECTURE.md`).

- **A file is uploaded under a temporary name**, `<name>.part`, and takes its name once the FTP server tells that it holds all of it (`SIZE`, then `RNFR`/`RNTO`). An upload that is cut on its way leaves the file of the backup before under the name, with at most a `.part` file beside it, which nothing reads and the next backup writes over or removes. On a server that does not rename onto a file that is there (pyftpdlib on Windows, ProFTPD with `AllowOverwrite off`), the old file is renamed to `<name>.prev` while the new one takes the name, and removed after that: no file is deleted before its new copy has the name. If the connection is lost between those two renames, the name is empty until the next backup, and the old file is under `<name>.prev`. A copy that is left under `<name>.prev` is removed by a later upload only when it is in the way of that upload's old file, and only after the FTP server has told that the name holds a file (`SIZE`): with the name empty it is the one copy of the old file. A server that renames nothing gets the file straight onto its name, as every upload used to go, and so does one that tells no size where such a copy is in the way.
- **A restore replaces a local file only with a file that came whole**: as long as the FTP server tells it is, not empty, without a 0 byte in it (no file of a backup has one), and for a `.json` file one whole JSON text with nothing after it. A client's configuration is looked at in the same way, over all of what came, and a list of clients with a 0 byte in it rebuilds no cache. Any other is counted as failed and named in the restore's answer, and the local file stays as it is. A file of up to 24,576 bytes (`FTP_MAX_FILE_BYTES`) is backed up and restored.
- **The folders are made level by level**, so the first backup works on an FTP server that has none of the path.
- **A client's configuration that the FTP server did not take is counted and named** in the backup's answer, as the server's own files are.
- **While a backup, a restore or an archive runs, the web pages do not answer**: the listener is closed, which leaves its socket to the transfer (the Opta has four). The watchdog is then also kicked from a timer, 8 times at most, 5 s apart, after the sketch itself last ran: a connect to an FTP host that is off is held in the network stack for up to 31 s, longer than the watchdog's 30 s, and no longer restarts the server. A call that never returns still ends in a restart, 65 to 70 s after the sketch last ran.

These parts are host-tested in `tests/host/ftp_transfer`.

## Communication

### Notes Received from Clients

1. **Telemetry** (`telemetry.qi`)
   - Tank levels and sensor data
   - Timestamp and client identifier
   - Used to update dashboard

2. **Alarms** (`alarm.qi`)
   - Immediate notification of threshold breach
   - Tank ID, name, level, threshold
   - Triggers SMS/email alerts

3. **Daily Reports** (`daily.qi`)
   - Once per day summary
   - All tanks and status
   - Used for email reporting

### Notes Sent to Clients

1. **Configuration** (via `command.qo`)
   - Pushed from web interface
   - Sent to `command.qo` with `_target` (device UID) and `_type: "config"` in body
   - ServerToClientRelay route delivers as `config.qi` on the target client
   - Contains updated settings for client

2. **SMS Requests** (`sms.qo`)
   - Outbound SMS via Blues Notehub integration
   - Can be routed to Twilio or other SMS provider

3. **Email Requests** (`email.qo`)
   - Outbound email via Blues Notehub integration
   - Can be routed to SendGrid or other email provider
   - Each note carries a message `id` (left out only if the note would not fit with it); the
     Apps Script bridge on `/email-setup` uses it and the Notehub event ID to skip route
     retries of an email it has already sent. Each alert email about a solar panel or its
     battery keeps one id over all of its tries, also after a restart, so a try whose answer
     was lost is not sent twice. The id names the server by its Notecard's device UID: while
     the server has none (its Notecard gave none at the start), it asks the Notecard again at
     each try, and the alert waits for the UID

## Troubleshooting

### Cannot Access Dashboard

**Check Network Connection:**
- Verify Ethernet cable is connected
- Check link lights on Ethernet port
- Ensure server obtained IP via DHCP
- Check serial monitor for IP address

**Check Firewall:**
- Allow port 80 through firewall
- Verify computer is on same network/subnet
- Try accessing from different device

**Check Server Status:**
- Serial monitor should show "Server listening on port 80"
- Try pinging the IP address
- Verify power supply is adequate

### Dashboard Shows No Data

**Verify Client Communication:**
- Check that clients have checked in (sample interval)
- Verify fleet configuration in Blues Notehub
- Check Blues Notehub Events for note traffic
- Confirm clients are configured with correct server fleet

**Check Server Processing:**
- Serial monitor shows "Polling for client data..."
- Verify Notecard is connected and syncing
- Check that server is in correct fleet

### Cannot Update Client Config

**Verify Client UID:**
- Copy UID directly from Blues Notehub device page
- Format: `dev:xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx`
- Check for typos or truncation

**Check Notehub Configuration:**
- Verify client is assigned to correct fleet
- Check that client is online and syncing
- Review Events for config note delivery

**Check Network:**
- Ensure server can communicate with Notecard
- Verify I2C connection to Notecard
- Check serial monitor for error messages

### SMS/Email Not Sending

**Configure Downstream Routes:**
- SMS and email require additional Blues Notehub routes
- Route `sms.qo` to Twilio or SMS provider
- Route `email.qo` to SendGrid or email provider
- See Blues Notehub documentation for route setup

**Verify Phone Numbers/Emails:**
- Check format in server configuration
- Phone: +1XXXXXXXXXX format
- Email: valid email addresses
- Test with known good numbers/addresses

## Development

### Serial Console Output
Monitor at 115200 baud for diagnostic information:
- Server startup and IP assignment
- Notecard connection status
- Incoming note processing
- Configuration updates
- Alarm processing
- Error messages

### Memory Usage
- Flash: ~70-85% (server is larger than client)
- RAM: ~50-70% during operation
- LittleFS: <5KB for all configuration files

### Network Configuration

**Default: DHCP**
The server obtains an IP address automatically.

**Static IP (if needed):**
Modify the code before `Ethernet.begin()`:
```cpp
IPAddress ip(192, 168, 1, 100);
IPAddress dns(192, 168, 1, 1);
IPAddress gateway(192, 168, 1, 1);
IPAddress subnet(255, 255, 255, 0);
Ethernet.begin(mac, ip, dns, gateway, subnet);
```

## Security Considerations

**Intranet Use Only:**
- Read-only pages and `GET` endpoints have no authentication
- Control endpoints are protected by a 4-digit admin PIN once configured
- Designed for trusted local networks only
- Do not expose port 80 to internet
- Use firewall rules to restrict access

**For Internet Access:**
- Implement authentication (not included) and avoid exposing the Opta directly
- Use HTTPS with valid certificates
- Consider VPN for remote access
- Add rate limiting and input validation

## Documentation

- **[INSTALLATION.md](INSTALLATION.md)** - Complete setup guide with Arduino IDE and library installation
- **[FLEET_SETUP.md](FLEET_SETUP.md)** - Simplified fleet-based configuration
- **[WEBSITE_PREVIEW.md](WEBSITE_PREVIEW.md)** - Dashboard features and screenshots

## Additional Resources

- [Arduino Opta Documentation](https://docs.arduino.cc/hardware/opta)
- [Blues Wireless Developer Portal](https://dev.blues.io)
- [ArduinoJson Documentation](https://arduinojson.org/)
- [Arduino Ethernet Library](https://www.arduino.cc/reference/en/libraries/ethernet/)
- [TankAlarm 112025 Client](../TankAlarm-112025-Client-BluesOpta/)

## Support

For issues or questions:
1. Check [INSTALLATION.md](INSTALLATION.md) troubleshooting section
2. Review serial console output at 115200 baud
3. Verify network connectivity (ping test)
4. Check Blues Notehub note traffic
5. Consult Blues Wireless documentation
6. Check GitHub issues in this repository

## License

See [LICENSE](../LICENSE) file in repository root.
