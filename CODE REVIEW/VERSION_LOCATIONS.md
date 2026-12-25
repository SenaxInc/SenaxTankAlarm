# Version Number Locations

**Last Updated:** December 25, 2026 (checked at firmware 2.6.0)

Every place that has to change for a new release, and what the repository's workflows do with it.

---

## Change for every release

| File | What | Used by |
|------|------|---------|
| `TankAlarm-112025-Common/src/TankAlarm_Common.h` | `#define FIRMWARE_VERSION "2.6.0"` | **The version.** Every sketch, note, page and workflow takes it from here |
| `TankAlarm-112025-Common/src/TankAlarm_Common.h` | `#define FIRMWARE_BUILD_SEQ 308` | A running number that only goes up. The client keeps the number that it last ran with; at the first start with another number it sends its readings at once, so you see that the update has worked. (Whether an offered update is newer is decided by the version, not by this number.) |
| `TankAlarm-112025-Common/library.properties` | `version=2.6.0` | The Arduino IDE's library list. Keep it equal to `FIRMWARE_VERSION` |
| `release-notes/v2.6.0.md` | A new file for each release | The text of the GitHub release. Without this file the release gets a placeholder text |
| `README.md` | Title, release date and version at the top; a line in the changelog's table for a larger release | Readers |

The sketches have no version of their own: their header comments say "see FIRMWARE_VERSION". The tutorials name the firmware version that they were last checked against (last line of each file); change that line when you check a tutorial, not in bulk.

---

## What happens on a push to `master`

1. `auto-tag-on-version-bump.yml` sees that `TankAlarm_Common.h` has changed. If `v<FIRMWARE_VERSION>` is not a tag yet, it creates the tag and starts the release workflow on it.
2. `release-firmware-112025.yml` builds the firmware and publishes the GitHub release "TankAlarm Beta v<version>" with four files: `TankAlarm-Client-v<version>.bin`, `TankAlarm-Client-secure-v<version>.slot.bin` (the client's update image for Notehub), `TankAlarm-Server-v<version>.bin` and `TankAlarm-Viewer-v<version>.bin`.
3. `arduino-ci-112025.yml` builds the binaries again and commits the client's, the server's, the viewer's and the FTPS test's to `firmware/112025/`.

So **merging a pull request that changes `FIRMWARE_VERSION` publishes a release.** Pushing a tag by hand is not needed.

---

## Do not change

- The entries of earlier releases in `README.md`, `release-notes/` and `CODE REVIEW/V*_RELEASE_NOTES.md`.
- Version numbers in dated code reviews: they say which version was reviewed.
- Version numbers in examples of output (`v1.9.1` and the like) unless the output itself has changed.

---

## Procedure

1. Raise `FIRMWARE_VERSION` and `FIRMWARE_BUILD_SEQ` in `TankAlarm_Common.h`.
2. Set `version=` in `TankAlarm-112025-Common/library.properties` to the same version.
3. Write `release-notes/v<version>.md`.
4. Change the top of `README.md`, and add a line to its changelog table if the release is a larger one.
5. Open a pull request. When its checks are green, merge it: the release follows by itself.
6. Look at the release on GitHub: four files, the right text.
7. Client: upload the `.slot.bin` to Notehub and offer it to the client fleet. Server and viewer: flash their `.bin` over USB. See the [Firmware Update Guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md).
