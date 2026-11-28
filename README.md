# DS4Health

DS4Health is a PlayStation 4 homebrew app designed and supported for testing DualShock 4 controllers. Other controllers, including DualSense, may work partially, but they are not officially supported and the app is not designed or tested for them.

Use the 1080p dashboard to watch DualShock 4 input in real time. The live 3D controller view moves its sticks and touch points, responds to button and trigger presses, and follows the controller's physical orientation when motion sensors are available.

## Controller tests

| Input | Action |
| --- | --- |
| **L1 + R1** | Cycle lightbar colors and pulse rumble for about 230 ms. |
| **Options + R1** | Select the next connected signed-in user slot. |

The dashboard lists active controls as you press them. The floating 3D model follows stick, trigger, button, and touchpad input.

The live controller view uses a DualShock 4 model by larf under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Attribution and source details are included in `assets/dualshock4/ATTRIBUTION.txt` and the installed package.

## Project documentation

- [Contributing, building, installing, versioning, and runtime logs](CONTRIBUTING.md)
- [Application architecture](ARCHITECTURE.md)

## License

DS4Health is released under the [MIT License](LICENSE). The bundled Lato font is distributed under the [SIL Open Font License 1.1](assets/OFL.txt).
