"""
Automated validation of the startup, memory card, and save route.
Reacts to stderr events in real time to drive PAD inputs.
"""
import os
import sys
import time
import subprocess
import argparse
import shutil
import atexit
from pathlib import Path

def _drop_binaries(folder):
    """Runs at exit: keep the run's logs and saves, not its 140 MB copy of the EXE."""
    for binary in [*folder.glob("*.exe"), *folder.glob("*.dll")]:
        try: binary.unlink()
        except OSError: pass


def main():
    parser = argparse.ArgumentParser(description='Exercise an explicit save choice on an isolated memory card; inspect captured screens before certifying UI behavior.')
    parser.add_argument('--choice', required=True, choices=('yes', 'no'))
    args = parser.parse_args()
    project_root = Path(__file__).resolve().parent.parent
    exe = project_root / "native" / "build" / "tools" / "ps2xRuntime" / "BombermanLand3.exe"
    elf = project_root / "work" / "original" / "SLPM_626.43"
    iso = project_root / "BombermanLand3JPN.iso"
    
    if not exe.exists() or not elf.exists() or not iso.exists():
        print("[TEST] Missing prerequisites")
        sys.exit(1)

    run_dir = project_root / "reports" / "runs" / f"save_validation_{time.strftime('%Y%m%d_%H%M%S')}"
    run_dir.mkdir(parents=True, exist_ok=True)
    # The game locates its memory card beside the EXE. Never exercise this on user saves.
    isolated_bin = run_dir / 'bin'
    isolated_bin.mkdir()
    for dependency in exe.parent.glob('*.dll'):
        os.link(dependency, isolated_bin / dependency.name)
    atexit.register(_drop_binaries, isolated_bin)
    shutil.copy2(exe, isolated_bin / exe.name)
    exe = isolated_bin / exe.name
    
    input_file = run_dir / "input.txt"
    input_file.write_text("ffff\n")
    
    stdout_file = run_dir / "stdout.log"
    stderr_file = run_dir / "stderr.log"
    capture_file = run_dir / "frame.png"
    
    env = os.environ.copy()
    env["BL3_BACKGROUND"] = "1"
    env["BL3_TRACE"] = "1"
    env["BL3_PAD_AUDIT"] = "1"
    env["BL3_RPC_AUDIT"] = "1"
    env["BL3_CAPTURE"] = str(capture_file)
    env["BL3_INPUT_FILE"] = str(input_file)
    
    cmd = [str(exe), str(elf), str(iso)]
    print(f"[TEST] Starting {exe.name}...")
    print(f"[TEST] Run directory: {run_dir}")
    
    with open(stdout_file, "w") as out_f, open(stderr_file, "w") as err_f:
        proc = subprocess.Popen(
            cmd,
            cwd=str(project_root),
            env=env,
            stdout=out_f,
            stderr=err_f
        )
        
        start_time = time.time()
        max_duration = 240.0
        
        def set_button(val):
            input_file.write_text(f"{val}\n")
        
        def pulse_circle(hold_s=0.3):
            set_button("dfff")
            time.sleep(hold_s)
            set_button("ffff")
            time.sleep(0.2)

        last_stderr_size = 0
        stderr_path = str(stderr_file)
        
        seen_getdir = False
        seen_mc_open = False
        seen_mc_write = False
        seen_mc_close = False
        seen_missing_target = False
        dialog_pulse_count = 0
        last_pulse_time = 0.0
        
        try:
            while time.time() - start_time < max_duration:
                if proc.poll() is not None:
                    print(f"[TEST] Process exited with code {proc.returncode}")
                    break
                
                time.sleep(0.25)
                now = time.time()
                elapsed = now - start_time
                
                try:
                    current_size = os.path.getsize(stderr_path)
                except OSError:
                    continue
                
                if current_size > last_stderr_size:
                    with open(stderr_path, "r", encoding="utf-8", errors="replace") as f:
                        f.seek(last_stderr_size)
                        new_content = f.read()
                        last_stderr_size = current_size
                    
                    for line in new_content.splitlines():
                        if "[guest-branch:missing-target]" in line:
                            print(f"[ALERT] {line}")
                            seen_missing_target = True
                        if "[mc-transition]" in line:
                            print(f"[MC] {line}")
                            if "service=GetDir" in line:
                                seen_getdir = True
                        if '[MC] GetDir' in line:
                            seen_getdir = True
                        if "bislpm" in line.lower():
                            print(f"[MC-EVENT] {line}")
                        if "open port=" in line.lower() or "mcopen" in line.lower():
                            print(f"[MC-OPEN] {line}")
                            seen_mc_open = True
                        if "write port=" in line.lower() or "mcwrite" in line.lower():
                            print(f"[MC-WRITE] {line}")
                            seen_mc_write = True
                        if "close port=" in line.lower() or "mcclose" in line.lower():
                            print(f"[MC-CLOSE] {line}")
                            seen_mc_close = True
                
                # If GetDir was seen, the game has finished boot/MPEG and is at the memory card dialog!
                if seen_getdir and dialog_pulse_count == 0:
                    print(f"[{elapsed:.1f}s] Card query observed; exercising explicit choice {args.choice}. Inspect frame.png to verify the screen.")
                    time.sleep(5)
                    if args.choice == 'no':
                        set_button('ffbf')
                        time.sleep(0.5)
                        set_button('ffff')
                        time.sleep(1)
                    pulse_circle(0.35)
                    dialog_pulse_count = 1
                    last_pulse_time = time.time()
                if args.choice == 'no' and dialog_pulse_count == 1 and now-last_pulse_time >= 6:
                    # Original follow-up asks whether to start without creating data, default No.
                    set_button('ffef')
                    time.sleep(0.5)
                    set_button('ffff')
                    time.sleep(1)
                    pulse_circle()
                    dialog_pulse_count = 2
                    last_pulse_time = time.time()
                
                # Also if after 15 pulses, wait another 5 seconds to capture final state
                if dialog_pulse_count >= (2 if args.choice == 'no' else 1) and (now - last_pulse_time) >= 30.0:
                    print(f"[{elapsed:.1f}s] Test sequence complete. Wrapping up...")
                    break
                
        finally:
            if proc.poll() is None:
                print("[TEST] Terminating process after test run...")
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()

    saves_dir = isolated_bin / 'saves'
    seen_missing_target |= '[guest-branch:missing-target]' in stderr_file.read_text(encoding='utf-8', errors='replace')
    save_files = [path for path in saves_dir.rglob('*') if path.is_file()]
    print("\n--- RESULTS ---")
    print(f"Run dir: {run_dir}")
    print(f"Missing target observed: {seen_missing_target}")
    if saves_dir.exists():
        print(f"Files in {saves_dir}:")
        for sf in save_files:
            rel = sf.relative_to(saves_dir)
            print(f"  FILE: {rel} ({sf.stat().st_size} bytes)")
    else:
        print(f"Saves dir does not exist: {saves_dir}")
        
    print(f"Capture image exists: {capture_file.exists()} ({capture_file.stat().st_size if capture_file.exists() else 0} bytes)")
    save_data = saves_dir / 'BISLPM-62643' / 'BISLPM-62643'
    files_match = not save_files if args.choice == 'no' else save_data.is_file() and save_data.stat().st_size > 0
    if seen_missing_target or dialog_pulse_count != (2 if args.choice == 'no' else 1) or not files_match:
        print('Unexpected result for the requested choice; inspect the isolated run.')
        sys.exit(1)
    print('Input sequence completed. Save/load and visual correctness are not automatically certified.')

if __name__ == "__main__":
    main()
