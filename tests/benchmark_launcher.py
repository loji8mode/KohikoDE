"""Run on a disposable Xvfb only. Arguments are WM path and repetition count."""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from Xlib import X, XK, display
from Xlib.ext import xtest
from PIL import Image

now = time.perf_counter
if os.environ.get('KOHIKO_TEST_XVFB') != '1':
    raise SystemExit('Run tests/test_launcher_frames.sh or tests/benchmark_launcher.sh on a disposable display')
d = display.Display()

def key(name):
    code = d.keysym_to_keycode(XK.string_to_keysym(name))
    for ev in X.KeyPress, X.KeyRelease:
        xtest.fake_input(d, ev, code)
    d.sync()

def ipc(cmd='launcher'):
    with socket.socket(socket.AF_UNIX) as s:
        s.settimeout(3)
        s.connect('/tmp/kohiko' + os.environ['DISPLAY'].replace(':','_').replace('.','_') + '.sock')
        s.sendall((cmd+'\n').encode())
        s.shutdown(socket.SHUT_WR)
        raw = s.recv(8192)
        return json.loads(raw) if cmd=='launcher' else raw

def wait(fn, limit=4):
    start = now()
    while now()-start < limit:
        result = fn()
        if result:
            return result
        time.sleep(.0003)
    raise RuntimeError(ipc())

def run(wm, root):
    def path(name):
        p=root/name
        p.mkdir(mode=0o700, parents=True, exist_ok=True)
        return p
    env = dict(os.environ, HOME=str(path('home')), XDG_DATA_DIRS=str(path('external')),
               XDG_DATA_HOME=str(path('data')), XDG_CONFIG_HOME=str(path('config')),
               XDG_CACHE_HOME=str(path('cache')), XDG_RUNTIME_DIR=str(path('run')),
               XDG_STATE_HOME=str(path('state')), XDG_CONFIG_DIRS=str(path('etc')))
    config=path('home/.config/kohiko')/'kohiko.conf'
    config.write_text('workspace.count=4\nauto_start_programs=\nbind=SUPER+D launcher_toggle\nlauncher.internet_search=false\n')
    enabled = os.environ.get('KOHIKO_BENCH_FILE_SEARCH', '1') != '0'
    with config.open('a') as f:
        print('launcher.file_search=' + str(enabled).lower(), file=f)
    icons=path('icons')
    apps=path('data/applications')
    # Mask only in the disposable higher-priority profile. PrepareDesktop
    # also appends the system Flatpak export prefix on hosts that have it.
    for entry in Path('/var/lib/flatpak/exports/share/applications').glob('*.desktop'):
        (apps/entry.name).write_text('[Desktop Entry]\nHidden=true\n')
    for i in range(48):
        Image.new('RGB',(96,96),(240,40,70)).save(icons/f'{i}.png')
    for i in range(500):
        (apps/f'test{i}.desktop').write_text(f'[Desktop Entry]\nType=Application\nName=Studio {i:03d}\nExec=/bin/true {i}\nIcon={icons}/{i%48}.png\nGenericName=Media tool\nComment=Sample program\nKeywords=photo;graphics;\n')
    for i in range(2000):
        (root/'home'/f'letter{i}.txt').touch()

    def rss():
        return int((proc/'status').read_text().split('VmRSS:')[1].split()[0])
    def cpu():
        return sum(map(int,(proc/'stat').read_text().split()[13:15]))/os.sysconf('SC_CLK_TCK')
    # Sample the focused, non-blank result area and the first red fixture icon separately.
    def frame():
        return win.get_image(0,45,90,90,X.ZPixmap,0xffffffff).data
    def visible():
        return b'\x46\x28\xf0' in frame()
    def opened():
        return win.get_attributes().map_state==X.IsViewable
    def close():
        key('Escape')
        wait(lambda: not opened())
    def measure():
        start=now()
        ipc('dispatch launcher_toggle')
        wait(opened)
        wait(lambda: len(set(frame()[::4]))>3 and d.get_input_focus().focus==win)
        usable=now()
        wait(visible)
        return [(usable-start)*1000,(now()-start)*1000]
    start=now()
    with (root/'log').open('w') as log, subprocess.Popen([wm],env=env,stdout=log,stderr=log) as p:
        try:
            proc=Path(f'/proc/{p.pid}')
            wait(lambda: '[INFO] ready' in (root/'log').read_text())
            ready=now()
            win=d.create_resource_object('window',ipc()['window'])
            cache=root/'cache/kohiko/app_index.cache'
            wait(cache.exists)
            time.sleep(.25)
            state = ipc()
            assert state.get('file_search', True) == enabled
            if not enabled:
                assert not state['index_active'] and not (root/'cache/kohiko/files-v1').exists()
            before=rss()
            first=measure()
            assert ipc()['matches']==500,ipc()
            close()
            warm=[]
            for _ in range(12):
                warm.append(measure())
                close()
            measure()
            active=now()
            c=cpu()
            typing=[]
            for _ in range(8):
                for name in 'studio':
                    start_key=now()
                    key(name)
                    wait(lambda:ipc()['query'].endswith(name))
                    typing.append((now()-start_key)*1000)
                for _ in range(6):
                    key('BackSpace')
                wait(lambda: not ipc()['query'])
            scroll=[]
            for i in range(60):
                start_key=now()
                key('Down')
                wait(lambda:ipc()['selected']==i+1)
                scroll.append((now()-start_key)*1000)
            wheel=[]
            win.warp_pointer(55, 86)
            d.sync()
            offset=ipc()['scroll']
            for step in range(1, 31):
                t=now()
                for ev in X.ButtonPress, X.ButtonRelease:
                    xtest.fake_input(d, ev, 5)
                d.sync()
                wait(lambda: ipc()['scroll'] == offset+step)
                wheel.append((now()-t)*1000)
            active_ms=1000*(cpu()-c)
            active_pct=active_ms/(now()-active)/10
            after=rss()
            c=cpu()
            idle_start=now()
            time.sleep(1.2)
            idle=100*(cpu()-c)/(now()-idle_start)
            refresh=[]
            for i in range(5):
                old=cache.stat().st_ino
                t=now()
                with (apps/'test123.desktop').open('a') as f:
                    print(f'X-Test={i}',file=f)
                wait(lambda:cache.stat().st_ino!=old)
                refresh.append((now()-t)*1000)
                time.sleep(.02)
            close()
            ipc('dispatch quit')
            assert p.wait(5)==0
            return dict(ready=(ready-start)*1000, first=first[0], icons=first[1],
                        warm=[a for a,b in warm], warm_icons=[b for a,b in warm], search=typing, down=scroll, wheel=wheel,
                        refresh=refresh, active_ms=active_ms, active_pct=active_pct, idle_pct=idle,
                        closed_KiB=before, open_KiB=after)
        except BaseException:
            print((root/'log').read_text()[-1000:],file=sys.stderr)
            raise
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(5)
if __name__ == "__main__":
    for _ in range(int(sys.argv[2])):
        with tempfile.TemporaryDirectory() as tmp:
            print(json.dumps(run(sys.argv[1],Path(tmp))),flush=True)
