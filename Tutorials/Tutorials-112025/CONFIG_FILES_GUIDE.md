# Config Files Guide

**`ClientConfig.h`, `ServerConfig.h`, `ViewerConfig.h`: how a device learns to which Notehub project it belongs**

For firmware v2.3.1 (December 2026).

You need these files only if you **build the firmware yourself**. The files on the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases) are built for Senax's own Notehub project. With a project of your own you build all devices yourself, at least the Clients and the Viewer.

---

## Why They Matter

Every device needs the **Product UID** of your Notehub project, for example `com.your-company.your-name:tankalarm`. It must be the same on all devices, letter for letter. You find it in Notehub on the page of your project.

| Device | File | Name in it | Can it be set in another way? |
|--------|------|-----------|-------------------------------|
| **Client** | `ClientConfig.h` | `DEFAULT_PRODUCT_UID` | **No.** Without a Product UID the Client cannot reach Notehub, so nothing can be sent to it from the dashboard either |
| **Server** | `ServerConfig.h` | `DEFAULT_SERVER_PRODUCT_UID` | Yes: **Server Settings → Blues Notehub → Product UID** |
| **Viewer** | `ViewerConfig.h` | `DEFAULT_VIEWER_PRODUCT_UID` | **No** |

---

## Create the File

Do this once for each kind of device you build. The example is for the Client.

1. In the sketch folder (`TankAlarm-112025-Client-BluesOpta/`) copy the template:

   | System | Command |
   |--------|---------|
   | Windows | `copy ClientConfig.h.example ClientConfig.h` |
   | macOS, Linux | `cp ClientConfig.h.example ClientConfig.h` |

2. Open `ClientConfig.h` in a text editor and enter your Product UID:

   ```cpp
   #define DEFAULT_PRODUCT_UID "com.your-company.your-name:tankalarm"
   ```

3. Build and load the sketch. The [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself) has the steps. **The file only counts when you build**: after a change, build and load again.
4. Check the Serial Monitor. At the start the device prints `Product UID: com.your-company.your-name:tankalarm`.

The compiler takes the file up by itself when it is there (`__has_include`). If it is missing, the sketch still builds, with an empty Product UID. The Client then says at its start: `WARNING: No Product UID configured!`

`.gitignore` lists all three names, so your files do not get into the repository.

### Which Value Counts

- A **Client** takes the Product UID from its stored configuration, if it has one, and from the build otherwise. Each configuration from the dashboard carries the Server's Product UID.
- The **Server** takes the value from the build only at its very first start. After that the one in **Server Settings** counts.
- The **Viewer** always takes the one from the build.

To move devices to another Notehub project, change the field **Product UID** on each Client's configuration page while the old project still works, and the Server and the Viewer last.

---

## What Else Can Go Into Them

**`ViewerConfig.h`** holds everything there is to set for a Viewer:

| Name | Default | Meaning |
|------|---------|---------|
| `VIEWER_NAME` | `"Tank Alarm Viewer"` | Name on the printed page |
| `VIEWER_USE_STATIC_IP` | `false` | `false`: ask the router for an address, and use the fixed one if there is no answer. `true`: always the fixed one |
| `VIEWER_STATIC_IP_1` to `_4` | 192, 168, 1, 15 | Fixed address. Set all four |
| `VIEWER_GATEWAY_1` to `_4` | 192, 168, 1, 1 | Router |
| `VIEWER_SUBNET_1` to `_4` | 255, 255, 255, 0 | Network mask |
| `VIEWER_DNS_1` to `_4` | 1, 1, 1, 1 | Name server |
| `PRINT_ENABLED` | `false` | Print a page with all levels once a day |
| `PRINTER_IP_1` to `_4` | 0, 0, 0, 0 | The printer's address |
| `PRINTER_PORT` | 9100 | The printer's port for raw text |
| `PRINT_DAILY_HOUR` | 8 | Hour of the print, in **UTC**: 14 is 8 AM in Chicago in winter |

The network settings can also come from the Server: **Server Settings → Viewer Device**. The Viewer stores them, and they then replace the ones from the build.

**`ClientConfig.h` and `ServerConfig.h`** can also change some fixed values, such as the number of readings for an alarm: [values for your own build](ADVANCED_CONFIGURATION_GUIDE.md#values-for-your-own-build).

One flag does **not** work here: `TANKALARM_DFU_MCUBOOT`, which a Client needs for updates over the air. It must be given to the compiler as a build flag ([how](FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself)).

---

## Builds on GitHub

The workflows of this repository write the three files themselves, with the Product UID from a repository secret. In your own copy (fork) of the repository:

1. **Settings → Secrets and variables → Actions → New repository secret**
2. Name `BLUES_PRODUCT_UID`, value your Product UID, **Add secret**

Without the secret the workflows still run, but the files they build have no Product UID. That is enough for a Server, and useless for Clients and Viewers.

The Product UID can be read out of a finished `.bin` file. It is no password, but whoever has it can sign a Notecard up to your project. Look at your project's device list in Notehub from time to time, and disable what is not yours.

---

## Troubleshooting

| Problem | What to check |
|---------|---------------|
| `WARNING: No Product UID configured!` | The file is missing, or it lies in the wrong folder. It must be next to the `.ino` file. Windows hides endings: is it really `ClientConfig.h` and not `ClientConfig.h.txt`? |
| The sketch does not compile since the file is there | Quotation marks around the value? A `#` before `define`? No `;` at the end? |
| A device does not show up in Notehub | Compare the line `Product UID:` in the Serial Monitor with Notehub, letter for letter |
| Client and Server are in Notehub, but the dashboard stays empty | The routes are missing or stopped: [Notehub Routes Setup](NOTEHUB_ROUTES_SETUP.md) |
| Your file got into Git | `git rm --cached TankAlarm-112025-Client-BluesOpta/ClientConfig.h`, then commit |

---

## See Also

- [Quick Start Guide](QUICK_START_GUIDE.md)
- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md)
- [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md)
