"""Build Wispdesk with the Zig C++ toolchain: pip install ziglang==0.17.1 && python build.py [x86_64|aarch64] [--test]"""

import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent
ZIG = [sys.executable, "-m", "ziglang"]
LIBRARIES = (
    "gdiplus winhttp ole32 oleaut32 uuid propsys shlwapi shell32 user32 gdi32 "
    "advapi32 comctl32 dwmapi uxtheme iphlpapi ws2_32 psapi version powrprof shcore wtsapi32 cfgmgr32"
).split()


def run(*command):
    subprocess.run([str(part) for part in command], check=True, cwd=ROOT)


def main():
    test = "--test" in sys.argv
    arch = next((a for a in sys.argv[1:] if a != "--test"), "x86_64")
    objects = ROOT / "build" / ("test" if test else arch)
    output = objects / "wispdesk-test.exe" if test else ROOT / "dist" / f"wispdesk-{arch}.exe"
    objects.mkdir(parents=True, exist_ok=True)
    output.parent.mkdir(exist_ok=True)
    target = ["-target", f"{arch}-windows-gnu"]
    flags = [*target, "-std=c++23", "-Os", "-Wall", "-Wextra", "-Wno-missing-field-initializers", "-ffunction-sections", "-fdata-sections"]
    flags += ["-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX"]
    if test:
        flags.append("-DWISPDESK_TEST")  # see CONTRIBUTING.md

    sources = sorted((ROOT / "src").glob("*.cpp"))
    compiled = [objects / f"{source.stem}.o" for source in sources]
    resources = objects / "app.res"
    # The painter and the dock's animation are all arithmetic, so they are built for speed instead of size.
    fast = {"scenes": ["-O3", "-ffast-math"], "dock": ["-O3"]}
    jobs = [[*ZIG, "c++", *flags, *fast.get(source.stem, []), "-c", source, "-o", obj] for source, obj in zip(sources, compiled)]
    jobs.append([*ZIG, "rc", "/:auto-includes", "none", "/i", ROOT / "src", "/fo", resources, "--", ROOT / "src" / "app.rc"])
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda job: run(*job), jobs))
    run(*ZIG, "c++", *target, "-municode", "-Wl,--subsystem,windows", "-Wl,--gc-sections", "-s", *compiled, resources, "-o", output, *(f"-l{name}" for name in LIBRARIES))
    print(f"{output.relative_to(ROOT)}: {output.stat().st_size / 1024:.0f} KB")


if __name__ == "__main__":
    main()
