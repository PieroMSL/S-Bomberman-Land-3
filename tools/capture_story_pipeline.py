"""Reproduce title -> story and capture the first armed VIF1/VU1/GIF interval."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

import atexit
from PIL import Image, ImageChops, ImageStat

def _drop_binaries(folder):
    """Runs at exit: keep the run's logs and saves, not its 140 MB copy of the EXE."""
    for binary in [*folder.glob("*.exe"), *folder.glob("*.dll")]:
        try: binary.unlink()
        except OSError: pass


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def thumbnail(path: Path) -> Image.Image:
    with Image.open(path) as image:
        return image.convert("RGB").resize((64, 48))


def git_value(cwd: Path, *args: str) -> str:
    return subprocess.check_output(
        ["git", *args], cwd=cwd, text=True, stderr=subprocess.DEVNULL
    ).strip()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--label", default="pipeline")
    parser.add_argument("--seconds", type=int, default=30)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[1]
    stamp = time.strftime("%Y%m%d_%H%M%S")
    run = root / "reports" / "runs" / f"{args.label}_{stamp}"
    binary_dir = run / "bin"
    capture_dir = run / "vu1"
    binary_dir.mkdir(parents=True)
    capture_dir.mkdir()

    source_dir = root / "native" / "build" / "tools" / "ps2xRuntime"
    source_exe = source_dir / "BombermanLand3.exe"
    exe = binary_dir / source_exe.name
    atexit.register(_drop_binaries, binary_dir)
    shutil.copy2(source_exe, exe)
    for dll in source_dir.glob("*.dll"):
        os.link(dll, binary_dir / dll.name)

    saves = root / "reports" / "runs" / "save_choice_20261105_142351" / "bin" / "saves"
    shutil.copytree(saves, binary_dir / "saves")

    elf = root / "work" / "original" / "SLPM_626.43"
    iso = root / "BombermanLand3JPN.iso"
    frame = run / "frame.png"
    pad = run / "input.txt"
    arm = run / "capture.arm"
    pad.write_text("ffff", encoding="ascii")

    env = os.environ | {
        "BL3_BACKGROUND": "1",
        "BL3_TRACE": "1",
        "BL3_GS_PERF": "1",
        "BL3_INPUT_FILE": str(pad),
        "BL3_CAPTURE": str(frame),
        "BL3_RAM_SNAPSHOT": str(run / "ram.bin"),
        "BL3_VU_CAPTURE_DIR": str(capture_dir),
        "BL3_VU_CAPTURE_ARM_FILE": str(arm),
        "BL3_VU_CAPTURE_MAX_DUMPS": "4",
        "BL3_GIF_PATH_TRACE": str(run / "gif_path.jsonl"),
        "BL3_GIF_CAPTURE_ARM_FILE": str(arm),
        "BL3_VIF1_TRACE": str(run / "vif1.jsonl"),
        "BL3_VIF1_CAPTURE_ARM_FILE": str(arm),
    }

    manifest = {
        "label": args.label,
        "capture_seconds": args.seconds,
        "root_commit": git_value(root, "rev-parse", "HEAD"),
        "runtime_commit": git_value(root / "native" / "vendor" / "PS2Recomp", "rev-parse", "HEAD"),
        "exe_sha256": sha256(exe),
        "elf_sha256": sha256(elf),
        "iso_sha256": sha256(iso),
        "environment": {key: env[key] for key in sorted(env) if key.startswith("BL3_")},
    }
    (run / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    stdout = (run / "stdout.log").open("wb")
    stderr = (run / "stderr.log").open("wb")
    process = subprocess.Popen(
        [exe, elf, iso],
        cwd=binary_dir,
        env=env,
        stdout=stdout,
        stderr=stderr,
        creationflags=subprocess.CREATE_NO_WINDOW,
    )

    reference = root / "reports" / "runs" / "scene_final_20261105_150134"
    stages = [
        ("01_title.png", "fff7"),
        ("02_top_menu.png", "dfff"),
        ("03_story_menu.png", "dfff"),
    ]
    references = [thumbnail(reference / name) for name, _ in stages]

    try:
        for index, (name, key) in enumerate(stages):
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    image = thumbnail(frame)
                    differences = [
                        sum(ImageStat.Stat(ImageChops.difference(image, expected)).mean) / 3
                        for expected in references
                    ]
                    if differences[index] < 18 and min(differences) == differences[index]:
                        time.sleep(4 if index == 0 else 12)
                        shutil.copy2(frame, run / name)
                        if index == len(stages) - 1:
                            arm.write_text("armed\n", encoding="ascii")
                        pad.write_text(key, encoding="ascii")
                        time.sleep(4)
                        pad.write_text("ffff", encoding="ascii")
                        break
                except (OSError, ValueError):
                    pass
                time.sleep(1)
            else:
                raise RuntimeError(f"stage not reached: {name}; exit={process.poll()}")

        time.sleep(args.seconds)
        if frame.exists():
            shutil.copy2(frame, run / "04_story_result.png")
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        stdout.close()
        stderr.close()

    result = {
        "run": str(run),
        "exit_code": process.returncode,
        "terminated_by_harness": True,
    }
    (run / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
