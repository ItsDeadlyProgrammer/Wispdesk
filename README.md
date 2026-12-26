# Wispdesk

Live wallpapers for Windows in one small native program. No installer, browser engine, account, ads or telemetry.

![Wispdesk running the Aurora wallpaper with the clock and system stats](docs/desktop.jpg)

## Download

Get the file for your PC from [Releases](../../releases/latest) and run it:

- `wispdesk-x86_64.exe` for almost every PC
- `wispdesk-aarch64.exe` for ARM PCs such as Snapdragon laptops (compiles, but not yet tested on a real device)

It needs Windows 10 (1803 or later) or Windows 11. Right-click the tray icon for the menu.

## Features

- **24 built-in animated wallpapers**, drawn by the GPU from a few KB of code each, so they are sharp at any resolution
- **Your own files**: video (MP4, MOV, MKV, WebM, AVI, WMV), GIF, and pictures (JPG, PNG, WebP, HEIC, AVIF and more). Some formats need Microsoft's free codec extensions
- **Custom shaders**: write a wallpaper as a short `.hlsl` file, like [this example](examples/ripples.hlsl)
- **Every monitor**, with the same or a different wallpaper on each
- **Desktop clock and system stats**: CPU, memory, network, battery and free disk space
- **Taskbar stats** next to the notification area
- **Mini task manager** to sort and end processes
- Shuffle, speed, volume, frame rate, quality and fit settings
- **Pauses itself** when windows hide the desktop, when the PC is locked and when the screen is off. It can also slow down or pause on battery

Shortcuts: `Ctrl+Alt+Right` for the next wallpaper, `Ctrl+Alt+P` to pause.

![All built-in wallpapers](docs/wallpapers.jpg)

![The settings window](docs/settings.jpg)

## How much memory it uses

Measured on one laptop (i5-11320H, Intel Iris Xe, 1920x1080, Windows 11) at 30 FPS. Memory is the private working set, CPU is the share of a single core, and your numbers will differ.

| Wallpaper | Memory | CPU |
| --- | ---: | ---: |
| Built-in animation | 25 MB | 7% |
| Built-in animation, clock and stats | 33 MB | 8% |
| 1080p video, clock and stats | 110 MB | 17% |
| Any built-in animation while hidden by windows | 25 MB | 0% |

Video costs more because Windows and the graphics driver load their decoders. The decoder is released after the desktop has been hidden for 20 seconds. Settings and the task manager run as separate processes, so closing them frees everything they used.

## Is it safe?

- All of the code is in this repository, and GitHub builds each release from it. Check that a download came from here with
  `gh attestation verify wispdesk-x86_64.exe --repo ItsDeadlyProgrammer/Wispdesk`, or compare it with `SHA256SUMS.txt`.
- It never connects to the internet, asks for administrator rights or injects code into other programs.
- It stores its settings in `%APPDATA%\Wispdesk`, and adds one startup entry only if you turn on "Start with Windows".

The files are **not code-signed**, because certificates cost money. Windows SmartScreen may warn about an unknown publisher, and an antivirus can wrongly flag any new unsigned program. If yours does, don't switch it off: check the file as above, build it yourself, or report it in an issue.

## Limits

- So far tested on one Windows 11 laptop with a single screen. Windows 10, several monitors and the taskbar stats are built in but still need real-world testing, so please [report problems](../../issues).
- Windows only. Linux and macOS would need their own desktop code.
- No web page wallpapers, because a browser engine would use far more memory than everything else here combined.
- No restyling of the taskbar or Start menu, because that means injecting code into Explorer.
- Custom shaders run on your GPU, so only add ones you trust: a badly written one can freeze the display driver.

## Build it yourself

```
pip install ziglang==0.17.1
python build.py
```

The program appears in `dist/`. Nothing else is needed.

## Uninstall

Turn off "Start with Windows", choose Exit from the tray menu, then delete the program and `%APPDATA%\Wispdesk`.

## License

[MIT](LICENSE)
