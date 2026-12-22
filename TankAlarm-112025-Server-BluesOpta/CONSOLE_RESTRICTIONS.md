# Changing Hardware Settings From the Office

Earlier versions of this document said that the hardware settings (sensor type, input, clear button) are locked on the web pages and must be loaded from an SD card or over USB. That is no longer so. The configuration page changes every setting of a Client, and there is no SD card, serial command or other way to load a configuration.

A wrong hardware setting means a sensor that is not read until somebody corrects it. So before you change one from the office:

- **Sensor Type, Pin / Channel, Sensor Loop Power** must match the wiring at the site. Change them only together with somebody who is there, or when you know from photos or notes how it is wired. See the [Wiring Guide](../Tutorials/Tutorials-112025/WIRING_DIAGRAM.md).
- Press **Download JSON** first. If the change was wrong, **Import JSON** brings the old settings back.
- After saving, wait until the Client has taken the configuration (up to 10 minutes on grid power, about an hour on solar), press **Update** on its card, and look at the raw reading.
- A Client that no longer connects cannot be corrected from the office. None of the settings on the page can cause that except the **Product UID**: leave it as the Server fills it in.

All fields are explained in the [Client Installation Guide](../Tutorials/Tutorials-112025/CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard).
