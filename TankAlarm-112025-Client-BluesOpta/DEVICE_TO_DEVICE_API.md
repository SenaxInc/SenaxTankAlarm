# How the Devices Reach Each Other

The Client, the Server and the Viewer reach each other **only through routes in Blues Notehub**. There is no direct way from one Notecard to another.

- To set the routes up: [Notehub Routes Setup Guide](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md)
- Every message with its fields: [Firmware Communication Guide](../Tutorials/Tutorials-112025/FIRMWARE_COMMUNICATION_GUIDE.md)

This page used to describe file names such as `fleet:tankalarm-server:telemetry.qi` and `device:dev:...:config.qi`, which were meant to carry a note to another device without a route. The Notecard refuses such names, and the firmware does not use them. If you followed the old page and deleted the routes, set them up again.
