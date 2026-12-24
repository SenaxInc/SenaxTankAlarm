# Moving from an Older Version

**Keep the Notehub routes.** This page used to say that they could be deleted once fleets were set up. That is wrong: without the routes no reading, alarm or configuration arrives.

| You have | Do this |
|----------|---------|
| Firmware older than v1.1.1 (February 2026), the first with the present routes | Set the routes up as in the [Notehub Routes Setup Guide](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md), then update every device |
| A Client that was never loaded over USB with the update loader (MCUboot) | [Client MCUboot Provisioning Guide](../Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md), once, over USB |
| Any other older version | [Firmware Update Guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md) |

Update the Server before the Clients. The settings stay as they are. What changed in each version is in the [release notes](../release-notes).

The systems of 2025 and before, with Hologram SIM cards, run on other hardware (their sketches are in `RecycleBin/`). There is no update from them to this one.
