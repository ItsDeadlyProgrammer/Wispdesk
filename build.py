"""Build Wispdesk with the Zig C++ toolchain: pip install ziglang==0.17.1 && python build.py [x86_64|aarch64]"""

import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent
ZIG = [sys.executable, "-m", "ziglang"]
LIBRARIES = (
    "d3d11 dxgi d2d1 dwrite mfplat windowscodecs ole32 oleaut32 uuid propsys shlwapi shell32 user32 gdi32 "
    "advapi32 comctl32 dwmapi shcore iphlpapi ws2_32 wtsapi32 psapi"
).split()


def run(*command):
    subprocess.run([str(part) for part in command], check=True, cwd=ROOT)


def main():
    arch = sys.argv[1] if len(sys.argv) > 1 else "x86_64"
    objects = ROOT / "build" / arch
    output = ROOT / "dist" / f"wispdesk-{arch}.exe"
    objects.mkdir(parents=True, exist_ok=True)
    output.parent.mkdir(exist_ok=True)
    target = ["-target", f"{arch}-windows-gnu"]
    flags = [*target, "-std=c++23", "-Os", "-Wall", "-Wextra", "-Wno-missing-field-initializers", "-ffunction-sections", "-fdata-sections"]
    flags += ["-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX"]

    sources = sorted((ROOT / "src").glob("*.cpp"))
    compiled = [objects / f"{source.stem}.o" for source in sources]
    resources = objects / "app.res"
    jobs = [[*ZIG, "c++", *flags, "-c", source, "-o", obj] for source, obj in zip(sources, compiled)]
    jobs.append([*ZIG, "rc", "/:auto-includes", "none", "/i", ROOT / "src", "/fo", resources, "--", ROOT / "src" / "app.rc"])
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda job: run(*job), jobs))
    run(*ZIG, "c++", *target, "-municode", "-Wl,--subsystem,windows", "-Wl,--gc-sections", "-s", *compiled, resources, "-o", output, *(f"-l{name}" for name in LIBRARIES))
    print(f"{output.relative_to(ROOT)}: {output.stat().st_size / 1024:.0f} KB")


if __name__ == "__main__":
    main()
