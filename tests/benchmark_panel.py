from pathlib import Path
import json, os, subprocess as sp, sys, tempfile, time
from collections import Counter
from PIL import Image, ImageDraw
from Xlib import X, display, error

binary, label, out = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
assert os.environ.get('KOHIKO_TEST_XVFB') == '1'
d = display.Display()
root = d.screen().root
width, height = d.screen().width_in_pixels, d.screen().height_in_pixels
stamp = time.perf_counter

def wait(fn, limit=10):
    start = stamp()
    while stamp()-start < limit:
        try:
            x = fn()
            if x:
                return x
        except error.BadWindow:
            pass
        time.sleep(.0008)
    raise RuntimeError('X11 probe timed out')

def pix(w, x, y, width, height):
    return w.get_image(x,y,width,height,X.ZPixmap,0xffffff).data

def bar():
    for w in root.query_tree().children:
        g = w.get_geometry()
        if g.width == width and g.height == 26 and w.get_attributes().map_state == X.IsViewable:
            return w

with tempfile.TemporaryDirectory(prefix='kohiko-bench-panel-') as td:
    profile=Path(td)
    for key, where in [('HOME','home'),('XDG_CONFIG_HOME','config'),('XDG_STATE_HOME','state'),('XDG_DATA_HOME','data'),
                       ('XDG_CACHE_HOME','cache'),('XDG_RUNTIME_DIR','runtime'),('XDG_CONFIG_DIRS','empty')]:
        path=profile/where
        path.mkdir(mode=0o700)
        os.environ[key]=str(path)
    config=profile/'config/kohiko.conf'
    os.environ.update(KOHIKO_CONFIG_PATH=str(config),KOHIKO_STATE_DIR=td,KOHIKO_NO_AUTO_VOLUMES='1',
                      DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={td}/none',DBUS_SESSION_BUS_ADDRESS=f'unix:path={td}/none')
    wallpaper=profile/'lock.png'
    img=Image.new('RGB',(width,height),(22,28,38))
    clock_y = height // 2 - (200 if label == 'before' else 80)
    ImageDraw.Draw(img).rectangle((width//2-140,clock_y-40,width//2+140,clock_y+66),fill=(232,230,225))
    img.save(wallpaper)
    clk_tck=os.sysconf('SC_CLK_TCK')
    for enabled in (True,False):
        for trial in range(5):
            config.write_text(f'auto_start_programs=\nkeyboard.layouts=\nlauncher.file_search=false\n'
                f'bar.show_cpu={str(enabled).lower()}\nbar.show_cpu_temperature={str(enabled).lower()}\n'
                f'lockscreen.background_image={wallpaper}\nlockscreen.clock_format=12:34\nlockscreen.date_format=Date sample\n')
            start=stamp()
            proc=sp.Popen([binary/'kohiko'],stdout=sp.DEVNULL,stderr=sp.DEVNULL)
            path=Path(f'/proc/{proc.pid}')
            def ticks():
                fields=(path/'stat').read_text().split(') ',1)[1].split()
                return int(fields[11])+int(fields[12])
            def ipc(*args):
                return sp.run([binary/'kohikoctl',*args],capture_output=True,text=True,timeout=5).stdout.strip()
            try:
                window=wait(bar)
                wait(lambda:len(set(pix(window,0,0,115,26)))>15)
                startup=(stamp()-start)*1000
                wait(lambda:ipc('mode'))
                if trial==0 and enabled:
                    file=out/('before' if label=='before' else 'after')/'panel-full.png'
                    Image.frombytes('RGB',(width,26),pix(window,0,0,width,26),'raw','BGRX').save(file)
                active=[]
                for i in range(1,31):
                    before=pix(window,6,0,65,26)
                    t=stamp()
                    assert ipc('dispatch','workspace',str(1+i%2))=='ok'
                    wait(lambda: pix(window,6,0,65,26)!=before)
                    active.append(round((stamp()-t)*1000,3))
                started=stamp()
                old=ticks()
                time.sleep(3.2)
                idle_pct=100*(ticks()-old)/clk_tck/(stamp()-started)
                rss=int((path/'status').read_text().split('VmRSS:')[1].split()[0])
                lock=None
                if trial < 3 and enabled:
                    t=stamp()
                    assert ipc('dispatch','lock')=='ok'
                    area=(width//2-95,clock_y-23,190,64)
                    # The painted frame contains actual Xft coverage over the flat fixture.
                    wait(lambda: len(Counter(pix(root,*area)[::4]))>12)
                    lock=(stamp()-t)*1000
                print(json.dumps(dict(label=label,enabled=enabled,start_ms=startup, workspace_ms=active,
                                      idle_pct=idle_pct,rss_kib=rss,lock_ms=lock)),flush=True)
            finally:
                proc.terminate()
                proc.wait(5)
