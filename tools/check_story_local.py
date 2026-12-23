from pathlib import Path
import sys,os,subprocess,time,shutil,hashlib,json
import atexit
from PIL import Image,ImageChops,ImageStat

def _drop_binaries(folder):
    """Runs at exit: keep the run's logs and saves, not its 140 MB copy of the EXE."""
    for binary in [*folder.glob("*.exe"), *folder.glob("*.dll")]:
        try: binary.unlink()
        except OSError: pass


root=Path(__file__).resolve().parents[1]
src=root/'native/build/tools/ps2xRuntime'
kart='--kart' in sys.argv
exe=src/'BombermanLand3.exe'
run=root/'reports/runs'/time.strftime(('kart' if kart else 'story')+'_check_%Y%m%d_%H%M%S')
d=run/'bin'
d.mkdir(parents=True)
print(run,flush=True)
atexit.register(_drop_binaries, d)
shutil.copy2(exe,d/exe.name)
for f in src.glob('*.dll'): os.link(f,d/f.name)
shutil.copytree(Path(sys.argv[sys.argv.index('--saves')+1]) if '--saves' in sys.argv else src/'saves',d/'saves')
pad=run/'input.txt'
frame=run/'frame.png'
pad.write_text('ffff')
(run/'sha256.txt').write_text(hashlib.sha256(exe.read_bytes()).hexdigest())
def thumb(p):
    with Image.open(p) as im:return im.crop((0,0,im.width,round(im.width*.7))).convert('RGB').resize((64,48))
ref=root/'reports/runs/move3_20261212_055905'
refs=[thumb(ref/name) for name in ('01_title.png','02_top_menu.png','03_story_menu.png')]
env=dict(os.environ,BL3_BACKGROUND='1',BL3_TRACE='1',BL3_INPUT_FILE=str(pad),BL3_CAPTURE=str(frame))
with (run/'stdout.log').open('wb') as out,(run/'stderr.log').open('wb') as err:
    p=subprocess.Popen([d/exe.name,root/'work/original/SLPM_626.43',root/'BombermanLand3JPN.iso'],cwd=d,env=env,stdout=out,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        def check():
            if p.poll()!=None:raise RuntimeError(f'early exit {p.returncode}')
        def press(key,duration=.38):
            pad.write_text(key)
            time.sleep(duration)
            pad.write_text('ffff')
            time.sleep(.54)
        for i,key in enumerate(['fff7','ffbf'] if kart else ['fff7','dfff','dfff']):
            start=time.monotonic()
            while time.monotonic()-start<120:
                check()
                time.sleep(.35)
                try: im=thumb(frame)
                except OSError: continue
                dist=[sum(ImageStat.Stat(ImageChops.difference(im,r)).mean)/3 for r in refs]
                if dist[i]<21 and min(dist)==dist[i]:
                    time.sleep(1.6)
                    shutil.copyfile(frame,run/f'menu{i}.png')
                    print(i,dist,flush=True)
                    press(key, .12 if kart and i==1 else .38)
                    break
            else:raise RuntimeError(f'menu {i} timeout')
        keys = [('dfff',.38)]*130
        if kart:
            keys = [('ffff',1)] + [('dfff',.3)]*20 + [('ffff',3)] + [('dfff',1.5),('ffdf',.8),('ff7f',.8)]*12
        for i,(key,duration) in enumerate(keys):
            check()
            if i%4==0:
                try:
                    with Image.open(frame) as im: im.save(run/f'scene{i:02}.png')
                except OSError: pass
            if '--saves' in sys.argv or (run/'manual').exists():break
            press(key,duration)
        check()
        print('alive after inputs',flush=True)
        if '--room' in sys.argv:
            for key, duration in [('ffff',3), ('dfff',.25), ('ffff',10), ('ffbf',5.3), ('ffff',3), ('ffbf',5.4)]:
                check()
                press(key,duration)
        if '--play' in sys.argv:
            for step in range(7200):
                check()
                if (run/'stop').exists():break
                time.sleep(1)
    finally:
        early=p.poll() is not None
        if not early:p.terminate()
        p.wait()
        err.flush()
        failure=next((line[:160] for line in (run/'stderr.log').read_text(errors='replace').splitlines() if 'guest-branch:missing-target' in line),None)
        (run/'result.json').write_text(json.dumps(dict(early_exit=early,exit_code=p.returncode,missing_target=failure,terminated_by_test=not early),indent=2))
        if failure: raise RuntimeError(failure)
