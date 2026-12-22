"""Native startup and expose-to-pixel timing. Run inside a private Xvfb."""
import json, os, sys, time, subprocess, tempfile
from pathlib import Path
from Xlib import X, display, protocol
from PIL import Image

assert os.environ.get('KOHIKO_TEST_XVFB') == '1'
d = display.Display()
root = d.screen().root
bin_dir, destination = map(Path, sys.argv[1:3])
start = time.perf_counter
profile=tempfile.TemporaryDirectory()
home=Path(profile.name)
for key,part in [('HOME','home'),('XDG_CONFIG_HOME','config'),('XDG_DATA_HOME','data'),('XDG_CACHE_HOME','cache'),('XDG_RUNTIME_DIR','runtime'),('XDG_STATE_HOME','state')]:
    (home/part).mkdir(mode=0o700)
    os.environ[key]=str(home/part)
for key in ['KOHIKO_CONFIG_PATH','PIPEWIRE_RUNTIME_DIR','PIPEWIRE_REMOTE','PULSE_SERVER']:
    os.environ.pop(key,None)
os.environ['DBUS_SESSION_BUS_ADDRESS']=os.environ['DBUS_SYSTEM_BUS_ADDRESS']='unix:path='+str(home/'none')
conf = Path.home()/'.config/kohiko'
conf.mkdir(parents=True, exist_ok=True)
(conf/'kohiko.conf').write_text('auto_start_programs=\n')
for repeat in range(int(sys.argv[3])):
    for name in ['settings','network','audio','bluetooth']:
        before = start()
        with subprocess.Popen([str((bin_dir/('kohiko-'+name)).resolve())],stdout=subprocess.DEVNULL) as app:
            try:
                def sample():
                    return win.get_image(0,0,160,120,X.ZPixmap,0xffffffff).data
                while start()-before < 8:
                    windows = [w for w in root.query_tree().children if w.get_attributes().map_state == X.IsViewable
                               and (w.get_wm_class() or [''])[0].lower() == 'kohiko-'+name]
                    if windows:
                        win = windows[0]
                        if len(set(sample()[::4]))>3:
                            break
                    time.sleep(.001)
                else:
                    raise RuntimeError(name)
                latency = 1000*(start()-before)
                time.sleep(.18)
                g = win.get_geometry()
                if not repeat:
                    raw = win.get_image(0,0,g.width,g.height,X.ZPixmap,0xffffffff).data
                    Image.frombytes('RGB',(g.width,g.height),raw,'raw','BGRX').save(destination/(name+'.png'))
                proc = Path('/proc')/str(app.pid)
                rss = int((proc/'status').read_text().split('VmRSS:')[1].split()[0])
                ticks = lambda: sum(map(int,(proc/'stat').read_text().split()[13:15]))
                idle = ticks()
                time.sleep(.4)
                idle = ticks()-idle
                times = []
                for i in range(6):
                    t = start()
                    win.clear_area(0,0,160,120,exposures=1)
                    d.sync()
                    while len(set(sample()[::4]))<=3:
                        assert start()-t<3
                    times.append(1000*(start()-t))
                print(json.dumps(dict(name=name,start=latency,rss=rss,idle_ticks=idle,expose=times)), flush=True)
                win.send_event(protocol.event.ClientMessage(window=win,client_type=d.intern_atom('WM_PROTOCOLS'),
                    data=(32,[d.intern_atom('WM_DELETE_WINDOW'),X.CurrentTime,0,0,0])))
                d.sync()
                assert app.wait(5)==0
            finally:
                if app.poll() is None:
                    app.terminate()
