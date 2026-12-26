# Wispdesk

A desktop that matches its wallpaper. Wispdesk paints original scenes at your screen's exact size, lights them by the time of day, sets the clock behind the mountains and towers, and colours the bar, dock and windows to match. One small native program that uses under 10 MB of memory. No installer, account, ads or telemetry.

![A short tour: the dock, window previews, control panel, scenes and gallery](docs/demo.webp)

## Download

Get the file for your PC from [Releases](../../releases/latest) and run it:

- `wispdesk-x86_64.exe` for almost every PC
- `wispdesk-aarch64.exe` for ARM PCs such as Snapdragon laptops (compiles, but not yet tested on a real device)

It needs 64-bit Windows 10 (1803 or later) or Windows 11, and no particular graphics card.

## Features

- **21 painted scenes** drawn by Wispdesk itself, with no image files. They repaint every 10 minutes as the light changes
- **A clock inside the picture**, in three styles. In scenes it goes behind whatever stands in front. On photos it finds a calm, readable spot
- **Matching colours** everywhere, taken from the picture, including your own
- **Floating bar** with the current app, search, CPU, memory, battery, controls and clock
- **Dock** that starts with the apps pinned to your taskbar, in the same order, with magnifying icons, running-app dots and auto-hide. Drag an icon to move it, drag it up to remove it, and add apps by right-clicking them in the launcher or dropping a file on the dock
- **Window previews**: rest the pointer on an app in the dock to see its open windows, then pick or close one
- **Several monitors**: each gets its own bar and clock, and the dock comes to whichever screen's bottom edge you touch
- **Connections at a glance**: the bar names the Wi-Fi network and Bluetooth device while they are connected, with live download and upload speed, and the control panel shows what is on or off
- **Control panel** with brightness and volume sliders, dark mode, lock, Wi-Fi and Bluetooth switches, and a shortcut to night light
- **App launcher** on the Windows key. Start typing to search
- **Its own volume display** for the volume keys
- **Activity monitor** and **window snapping keys**
- **139 photographs** from Wikimedia Commons in ten genres, plus your own pictures

![Some of the scenes](docs/scenes.jpg)

| Shortcut | Action |
| --- | --- |
| `Windows` or `Ctrl+Alt+Space` | Open the app launcher |
| `Ctrl+Alt+N` | Next picture |
| `Ctrl+Alt+Arrow` | Snap the window to that half of the screen |
| `Ctrl+Alt+Enter` | Fill the screen, or go back |
| `Ctrl+Alt+C` | Centre the window |

Wispdesk hides the Windows taskbar while it runs. The small arrow in the bar shows it briefly for its notification icons. It comes back when you quit, and a tiny helper process brings it back if Wispdesk ever crashes. Windows shortcuts such as `Win+E` still work. You can switch each of these off in settings.

Move the mouse across a scene in the gallery to see its whole day:

![The scene gallery](docs/settings.jpg)

## How much memory it uses

Measured on one laptop (i5-11320H, 1920x1080, Windows 11). Your numbers will differ.

| | Memory (Task Manager) | CPU |
| --- | ---: | ---: |
| Bar, dock and clock | 4 to 8 MB | 0.5% to 1.5% of one core |
| Helper that brings the taskbar back after a crash | about 2 MB | none |

Windows itself shows the wallpaper, so Wispdesk keeps no picture in memory. A scene is painted in a fraction of a second by a separate process that then exits, and the last 40 paintings are kept on disk so that they come back at once. The launcher, settings and activity monitor are separate processes, and closing them frees everything they used.

## The photographs

They come from the [Featured pictures](https://commons.wikimedia.org/wiki/Commons:Featured_pictures) collection on Wikimedia Commons, where volunteers vote for the best work. Each picture keeps its own open licence (Creative Commons or public domain). Wispdesk shows the author and licence when you choose one, and "Photographer's page" opens its page. The full list is in [catalogue.h](src/catalogue.h), and the small previews in `src/previews` are cropped copies under the same licences as the originals.

## Is it safe?

- All of the code is in this repository, and GitHub builds each release from it. Check that a download came from here with
  `gh attestation verify wispdesk-x86_64.exe --repo ItsDeadlyProgrammer/Wispdesk`, or compare it with `SHA256SUMS.txt`.
- It goes online only to download a picture from `upload.wikimedia.org` when you choose one or when pictures change automatically. The last 8 downloads are kept.
- To use the Windows and volume keys it installs a keyboard hook. The hook acts only on those keys, and never stores or sends anything you type. Turn off "Wispdesk keys" to remove it. The code is `App::keyboard` in [main.cpp](src/main.cpp).
- It never asks for administrator rights or injects code into other programs.
- It stores its files in `%APPDATA%\Wispdesk`, and adds one startup entry (a sign-in task) only if you turn on "Start with Windows".

The files are **not code-signed**, because certificates cost money. Windows SmartScreen may warn about an unknown publisher, and an antivirus can wrongly flag any new unsigned program. If yours does, don't switch it off: check the file as above, build it yourself, or report it in an issue.

## Join in

Everyone is welcome, and you don't have to write code.

- **Tried it?** Say how it went, or show your desktop, in [Discussions](../../discussions). Reports from Windows 10, older PCs and several monitors help most.
- **Want to build something?** Start with a [good first issue](../../issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22). A new scene takes one function and one line. [CONTRIBUTING.md](CONTRIBUTING.md) shows how.
- **Want your own version?** Fork it. The MIT licence lets you change it and share it, as long as you keep the licence notice.
- **Like it?** A star helps other people find it.

## Limits

- So far tested on one Windows 11 laptop with a single screen. Several monitors were only simulated. Windows 10 and older PCs should work but still need real-world testing, so please [report problems](../../issues).
- Other apps keep their own title bars and menus. Changing those would mean injecting code into them.
- The brightness slider works on built-in laptop screens, not external monitors.
- Version 1 had animated and video wallpapers. They were removed in version 2 to save memory, and remain in the [v1.0.0 release](../../releases/tag/v1.0.0).

Wispdesk is an independent project. It is not affiliated with Apple and contains none of its artwork.

## Build it yourself

```
pip install ziglang==0.17.1
python build.py
```

The program appears in `dist/`. Nothing else is needed.

## Uninstall

Turn off "Start with Windows", choose "Restore my old wallpaper" in settings, quit from the tray menu, then delete the program and `%APPDATA%\Wispdesk`.

## License

The code is [MIT](LICENSE). The photographs keep their own licences, as described above.
