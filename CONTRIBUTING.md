# Contributing to Wispdesk

Thank you for looking. Bug reports, test results from your PC, new scenes, fixes and ideas are all welcome, and a first pull request is a fine place to learn. If something here is unclear, that is a bug too: please say so.

## Ways to help without writing code

- **Run it and tell us what happened**, especially on Windows 10, an older PC, an ARM device or several monitors. None of those has had real testing yet.
- **Show your desktop** in [Discussions](https://github.com/ItsDeadlyProgrammer/Wispdesk/discussions).
- **Suggest a scene.** A sentence or a rough sketch is enough.

## Build it

You need Windows and Python 3. Nothing else has to be installed.

```
git clone https://github.com/ItsDeadlyProgrammer/Wispdesk
cd Wispdesk
python -m venv .tools
.tools\Scripts\python -m pip install ziglang==0.17.1
.tools\Scripts\python build.py
```

The program lands in `dist`. Quit a running copy first (`dist\wispdesk-x86_64.exe --exit`), because Windows won't overwrite a program that is running.

## Paint a scene

This is a good first contribution: one function and one line, both in [scenes.cpp](src/scenes.cpp).

1. Write a function such as `Painting harbour(const Studio& s)`. `facets` and `silk` are short examples that work out a colour for every pixel; `ronin` and `torii` also draw shapes.
2. Use `s.light.pick(night, dusk, day)` for colours, so that the scene follows the time of day.
3. Add a line to `kScenes`: its id, its name, where the clock sits (left, top, width and height as fractions of the screen) and the clock style (0 thin, 1 headline, 2 huge).
4. Build, run, and move the pointer across your scene in the gallery to see its whole day.

Scenes must be your own work. Please don't copy existing artwork, characters or logos.

## Where things are

| File | What it does |
| --- | --- |
| `main.cpp` | Starts everything, keys, monitors, sleep and sign-out |
| `scenes.cpp` | The painted scenes |
| `look.cpp` | Finds the colours and the clock's place in a picture |
| `menubar.cpp`, `dock.cpp`, `preview.cpp`, `clock.cpp` | What you see on the desktop |
| `apps.cpp`, `settings.cpp`, `tasks.cpp` | Launcher, gallery and activity monitor, each a process of its own |
| `network.cpp`, `radio.cpp`, `audio.cpp`, `system.cpp` | Talking to Windows |

## Try several monitors with only one

`python build.py --test` makes `build\test\wispdesk-test.exe`. Its dock sees only windows whose title starts with `Wispdesk test `, so experiments can't touch your real ones, and it shows your network as "Home". Set `WISPDESK_DATA` to an empty folder to give it settings of its own. Set `WISPDESK_SCREENS` to the path of a text file such as this, which splits a 1920x1080 screen into two monitors at 100% and 125% scaling:

```
0,0,960,1080,100;960,0,1920,1080,125
```

## Pull requests

- Small ones that do one thing are the easiest to review. For something big, open an issue first so that nobody's work is wasted.
- Say what you tested and on which Windows version. Add a screenshot if it changes how something looks.
- Memory matters here. Anything that runs all the time should be measured before and after.
- Not accepted: administrator rights, code injected into other programs, telemetry, or a browser engine.

By contributing you agree that your work is published under the [MIT licence](LICENSE).
