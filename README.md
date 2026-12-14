# DS4Health

DS4Health is a PlayStation 4 homebrew app designed and supported for testing DualShock 4 controllers. Other controllers, including DualSense, may work partially, but they are not officially supported and the app is not designed or tested for them.

> [!NOTE]
> Looking for the DualSense / PlayStation 5 version? See [DS5Health](https://github.com/albertolicea00/DS5Health).

The 1080p interface has four tabs:

- **Live.** A 3D DualShock 4 that follows sticks, triggers, buttons, touch points and the controller's physical orientation, next to a terminal-style log of every input as it happens.
- **Device test.** Measures stick drift at rest, circularity and reach; trigger range; touchpad coverage; checks off every button as it is pressed; and runs the lightbar, rumble and speaker test.
- **Report.** Controller and console information, an overall verdict, and a table of every check. Opening the tab saves the report to `/data/DS4Health/report.txt` (the IP address is shown on screen but not saved).
- **About.** Version, project link with a QR code, and credits.

## Screenshots

The screenshots use sample data from a desktop preview, not a real controller.

<p align="center">
  <img src="screenshots/live-1.png" width="49%" alt="Live tab, controller tilted to the right">
  <img src="screenshots/live-2.png" width="49%" alt="Live tab, controller turned to the left">
</p>
<p align="center">
  <img src="screenshots/device-test.png" width="32%" alt="Device test tab">
  <img src="screenshots/report.png" width="32%" alt="Report tab">
  <img src="screenshots/about.png" width="32%" alt="About tab">
</p>

## Controls

| Input | Action |
| --- | --- |
| **Options + L1 / R1** | Previous or next tab. |
| **L1 + R1** | Hold to cycle the lightbar color, vibrate and play Minuet in G on the controller speaker. Vibration and music continue while both buttons are held and stop when either is released (a quick tap still gives one pulse and the first note); they also stop on their own after 30 seconds. |
| **L3 + R3** | Recenter the 3D controller. |
| **Options + Triangle** | Hidden shortcut (not shown on screen): select the next signed-in user's controller. The PS4 ties each controller to a user and asks which user a newly connected controller belongs to, so the app normally sees a single controller and this does nothing. It only matters when two signed-in users each have a controller connected. |
| **Options + Cross** | Restart the test. |
| **Options + Circle** | Close the app. Pressing the PS button also closes it after a second in the background, because the system would otherwise hang the console while ending it. |

Options works as a modifier, so pressing buttons on their own only counts toward the test. Share and PS cannot be read through the standard PS4 pad API and are shown as not available.

Console details are read where the system allows it and show N/A otherwise. The model row reports PS4 Pro only when the app runs in Pro mode. GoldHEN is detected by its `/data/GoldHEN` folder, and blocked updates by the common `/update/PS4UPDATE.PUP` folder method; DNS-based blocking cannot be detected.

The live controller view uses a DualShock 4 model by albertolicea00 under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), [made from larf's model](https://sketchfab.com/3d-models/ps4-controller-from-3d-controller-overlay-d8569dc4e3af46a4b137f2926423f195) (also CC BY 4.0). The model is prepared for the app (split into parts, about 70,000 triangles, textures converted to 2048 px BMP, lightbar also shown from the top); see the attribution file. Attribution and source details are included in `assets/dualshock4/ATTRIBUTION.txt` and the installed package.

## Test console

DS4Health is developed and tested against this console. Other models and firmware versions may work but have not been verified.

| Item | Value |
| --- | --- |
| Console | PlayStation 4 Slim, 1 TB |
| System software | 11.50 |
| Homebrew enabler | GoldHEN v2.4b18.6 |
| Southbridge | Belize2 A0 (0x40100) |
| Controller | DualShock 4 |

## Project documentation

- [Contributing, building, installing, versioning, and runtime logs](CONTRIBUTING.md)
- [Application architecture](ARCHITECTURE.md)

## License

DS4Health is released under the [MIT License](LICENSE). The bundled Share Tech Mono font is distributed under the [SIL Open Font License 1.1](assets/OFL.txt).
