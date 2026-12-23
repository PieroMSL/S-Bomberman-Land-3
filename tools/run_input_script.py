# usage: script_run.py <label> <script> <seconds_after_done>; env passed through (BL3_PGS_SSAA etc.)
from pathlib import Path
import sys,os,subprocess,time,shutil,hashlib,re
root=Path(__file__).resolve().parents[1]
src=root/'native/build/tools/ps2xRuntime'
label,script,after=sys.argv[1],Path(sys.argv[2]),float(sys.argv[3])
run=root/'reports/runs'/time.strftime(f'script_{label}_%Y%m%d_%H%M%S'); d=run/'bin'; d.mkdir(parents=True)
print(run,flush=True)
exe=src/'BombermanLand3.exe'; shutil.copy2(exe,d/exe.name)
for f in src.glob('*.dll'): os.link(f,d/f.name)
shutil.copytree(src/'saves',d/'saves')
shutil.copy2(script,run/'route.script')
(run/'sha256.txt').write_text(hashlib.sha256(exe.read_bytes()).hexdigest())
frame=run/'frame.png'
env=dict(os.environ,BL3_BACKGROUND='1',BL3_INPUT_SCRIPT=str(run/'route.script'),BL3_CAPTURE=str(frame))
err=(run/'stderr.log').open('wb')
p=subprocess.Popen([d/exe.name,root/'work/original/SLPM_626.43',root/'BombermanLand3JPN.iso'],cwd=d,env=env,stdout=(run/'stdout.log').open('wb'),stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
seen=0; t0=time.time(); done_at=None
try:
    while p.poll() is None and time.time()-t0<600:
        time.sleep(0.5)
        txt=(run/'stderr.log').read_bytes().decode('latin1')
        steps=re.findall(r'\[pad-script\] step=(\d+)',txt)
        for s in steps[seen:]:
            try: shutil.copyfile(frame,run/f'step{int(s):02}.png')
            except OSError: pass
        seen=len(steps)
        if done_at is None and '[pad-script] done' in txt: done_at=time.time()
        if done_at and time.time()-done_at>after: break
finally:
    try: shutil.copyfile(frame,run/'final.png')
    except OSError: pass
    p.kill(); p.wait()
    # The hash is in sha256.txt: do not leave a 140 MB copy of the EXE per run.
    for f in [d/exe.name,*d.glob('*.dll')]:
        try: f.unlink()
        except OSError: pass
print('rc',p.returncode,'steps',seen,flush=True)
