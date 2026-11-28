# DS4Health

DS4Health is a PlayStation 4 homebrew app designed and supported for testing DualShock 4 controllers. Other controllers, including DualSense, may work partially, but they are not officially supported and the app is not designed or tested for them.

Use the 1080p dashboard to check stick drift, buttons, triggers, touchpad, motion sensors, lightbar, and rumble. The live 3D controller view moves its sticks and touch points and responds to button and trigger presses.

## Controller tests

| Input | Action |
| --- | --- |
| **Options + Triangle** | Capture resting stick positions over 600 ms. Leave both sticks untouched. |
| **Options + Square** | Clear stick sweep history. |
| **L1 + R1** | Cycle lightbar colors and pulse rumble for about 230 ms. |
| **Options + R1** | Select the next connected signed-in user slot. |

After capturing the resting center, rotate each stick slowly along its outer rim. Place up to two fingers on the touchpad and tilt the controller to check touch and motion. The authenticity badges are diagnostic heuristics; reported controller IDs can be copied.

On PS4, some controller details (battery, connection type, VID/PID, Share and PS buttons) are restricted by the operating system. They appear as `N/A (OS Restricted)`.

The live controller view uses a DualShock 4 model by larf under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Attribution and source details are included in `assets/dualshock4/ATTRIBUTION.txt` and the installed package.

## Project documentation

- [Contributing, building, installing, versioning, and runtime logs](CONTRIBUTING.md)
- [Application architecture](ARCHITECTURE.md)

## License

DS4Health is released under the [MIT License](LICENSE). The bundled Lato font is distributed under the [SIL Open Font License 1.1](assets/OFL.txt).
