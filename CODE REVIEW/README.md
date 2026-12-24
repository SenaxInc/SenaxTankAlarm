# Reviews, Plans and Notes

This folder is the project's notebook. **Only three of its documents are kept up to date:**

| Document | What it is |
|---|---|
| [TODO.md](TODO.md) | The list of open work, with what is done and in which pull request |
| [VERSION_LOCATIONS.md](VERSION_LOCATIONS.md) | Every place that carries the version number, for a release |
| [ARDUINO_COMPILATION_GUIDE.md](ARDUINO_COMPILATION_GUIDE.md) | How to compile the sketches |

**All others describe the code of the day on which they were written.** They explain why something was built as it was. Their line numbers, limits, messages and instructions may no longer be true, and nobody corrects them. The date is in the file name or at the top.

---

## Looking for Instructions?

These older documents read like guides. Use the current ones instead:

| Old document here | Read this |
|---|---|
| `MCUBOOT_PROVISIONING_AND_TESTING_GUIDE.md`, `MCUBOOT_BOOTLOADER_OPTIONS.md` | [Prepare a Client for updates over the air](../Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md), [Firmware Update Guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md) |
| `ADVANCED_FEATURES_QUICK_REFERENCE.md`, `UI_ENHANCEMENT_VISUAL_GUIDE.md`, `SECURITY_AND_ADVANCED_FEATURES.md` | [Client Installation Guide, section 4](../Tutorials/Tutorials-112025/CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard), [Dashboard Guide](../Tutorials/Tutorials-112025/DASHBOARD_GUIDE.md) |
| `SERVER_CLIENT_COMMUNICATION_OPTIONS_*.md`, `COMMUNICATION_ARCHITECTURE_VERDICT_*.md` | [Firmware Communication Guide](../Tutorials/Tutorials-112025/FIRMWARE_COMMUNICATION_GUIDE.md), [Notehub Routes](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md) |
| `FTPS_*.md`, `NIGHTLY_BACKUP_PLAN_*.md`, `PER_FILE_RETRY_PLAN_*.md` | [Backup and Recovery Guide](../Tutorials/Tutorials-112025/BACKUP_RECOVERY_GUIDE.md), [Server README](../TankAlarm-112025-Server-BluesOpta/README.md) |
| `MBED_OS_IMPLEMENTATION.md`, `POSIX_API_COMPLIANCE.md` | [Common library README](../TankAlarm-112025-Common/README.md) |
| `POWER_STATE_TEST_COVERAGE.md`, `FEASIBILITY_STUDY_OPTA_SUNSAVER_MODBUS.md` | [Client README](../TankAlarm-112025-Client-BluesOpta/README.md) |
| `FUTURE_*.md`, `IMPLEMENTATION_PLAN_*.md`, `NEXT_PRIORITIES_*.md` | [TODO.md](TODO.md) |
| `V1.*_RELEASE_NOTES.md` | For the releases since v2.0: [release-notes](../release-notes/) |
| `CODE_REVIEW_SUMMARY.md`, `DEPLOYMENT_CHECKLIST_092025.md`, `IMPROVEMENTS_APPLIED_092025.md` | Nothing: they are about the retired MKR NB 1500 project |

---

## Adding a Document

Put the date into the file name, as `_MMDDYYYY`. If it asks for work, add that work to [TODO.md](TODO.md), because nobody will look for it here.
