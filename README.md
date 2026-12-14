# shader-box

Raspberry Pi Zero generative shader box with MIDI control. One small C program draws GLES2 fragment shaders straight to HDMI (DRM/KMS, no desktop), follows MIDI clock, and maps a few CCs onto the shader controls.

## Hardware

- Raspberry Pi Zero (2015 model works; Zero 2 W gives more headroom)
- microSD card, 8 GB or larger
- Mini-HDMI to HDMI adapter
- 5 V 2 A micro-USB power supply
- Micro-USB data cable to your Mac (first setup only)
- Micro-USB OTG hub with an ethernet port or a USB wifi dongle, so you can SSH in while the MIDI controller is plugged in
- Class-compliant USB MIDI controller

## First setup (headless, from a Mac)

Official Imager hides **Enable USB Gadget Mode** for the Pi Zero, so open the manifest in this repo instead. It lists the same official Raspberry Pi OS Lite (32-bit) image with gadget mode switched on for the Zero.

1. Double-click `imager/shader-box.rpi-imager-manifest` to open it in Raspberry Pi Imager 2.x (or **App Options > Content Repository > Edit > Use custom file**, then **Apply & Restart**).
2. Pick **Raspberry Pi Zero** and **Raspberry Pi OS Lite (32-bit)**. In customisation, set hostname `shaderbox`, a username and password, enable SSH, and on the **Interfaces & Features** page turn on **Enable USB Gadget Mode**. Don't hand-edit `config.txt` or `cmdline.txt`.
3. Put the card in the Pi. Connect the Pi's **USB** port (the one nearest the HDMI port, not PWR) to the Mac with a data cable. First boot takes a few minutes on a Zero and reboots once to switch gadget mode on.
4. `ssh <user>@shaderbox.local`, or `ssh <user>@10.12.194.1` if `.local` doesn't resolve. If `system_profiler SPUSBDataType` on the Mac shows no new device at all, the cable is charge-only or it's in the PWR port.
5. Copy this repo across and run the setup script:
   ```sh
   scp -r shader-box <user>@shaderbox.local:
   ssh <user>@shaderbox.local
   cd shader-box && sudo sh setup.sh --host-usb && sudo reboot
   ```
   `--host-usb` switches the USB port to host mode for the MIDI hub. From then on, reach the Pi through the hub's network dongle. To go back to Mac-cable mode, run `sudo rpi-usb-gadget on` over the hub's network, then reboot.

`setup.sh` runs `apt-get`, so the Pi needs internet for that step. Either share your Mac's connection to the gadget interface (System Settings > General > Sharing > Internet Sharing), or run setup after the hub and network dongle are in.

## MIDI map

| Input | Does |
|---|---|
| CC 21 | Density (grid size, number of rows or tiles) |
| CC 22 | Speed (animation per beat, 0.02 to 2) |
| CC 23 | Chaos (randomness, spin, how many tiles flip per beat) |
| CC 24 | Param (per shader, see below) |
| CC 25 | Invert (value 64 or more) |
| CC 26 | New random seed |
| CC 27 | Shader select across the 0 to 127 range |
| Program Change / Note On | Shader select (value mod 3) |
| Clock | Drives animation in beats; free-runs at 120 BPM if no clock for 2 s |
| Start / Song Position 0 / Reset | Rewinds to the start of the pattern |
| Stop / Continue | Pause / resume |

Shader changes land on the next beat. Channels are ignored. Edit the `CC_*` defines at the top of `shaderbox.c` to remap, or run `sudo systemctl stop shaderbox && sudo /opt/shaderbox/shaderbox -v` to see the CC numbers your controller sends.

## Shaders

| Shader | Based on | Param |
|---|---|---|
| `turbulent` | TurbulentShapes (Joseph Fiola) | Base shape: rectangle, line, triangle, square, hexagon, circle, ring, thick ring |
| `datablocks` | Pattern_DataBlocks_03 (AxiomCrux), after Book of Shaders "ikeda-03" | RGB split width |
| `truchet` | Truchet Tile (pjkarlik, David Lublin) | Below half: solid triangles. Above half: line maze, thicker as it rises |

Every beat also sends a `uPulse` (1 falling to 0) that adds a small bump to ring size and RGB split.

Shaders live in `/opt/shaderbox/shaders/*.frag` and reload within about a second of being saved, so you can edit them over SSH while it runs. A compile error is printed to the log (`journalctl -u shaderbox -f`) and the old version keeps running. Available uniforms: `uRes`, `uTime`, `uBeat`, `uPulse`, `uDensity`, `uChaos`, `uParam`, `uSeed`, `uInvert`, plus the helpers `hash12()`, `finish()` and `finish3()`.

## Options

`shaderbox [-v] [-d shader_dir] [-s scale] [-m WxH]`

- `-s` renders at 1/scale of the display and scales up with hard pixels (default 2, so 640×360 on a 720p mode). Raise it if the frame rate drops.
- `-m` picks the HDMI mode (default 1280x720 if the display offers it).
- `-v` logs MIDI events and frame rate every 5 s.
