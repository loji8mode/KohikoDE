"""Check actual launcher pixels and focus, without a compositor or a live profile."""
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from PIL import Image
from Xlib import X
from Xlib.ext import xtest
from benchmark_launcher import d, key, ipc, wait

count = 0


def check(condition, label):
    global count
    assert condition, (label, ipc())
    print('PASS', label, flush=True)
    count += 1


def desktop(file, name, icon, extra=''):
    file.write_text(f'[Desktop Entry]\nType=Application\nName={name}\n'
                    f'Icon={icon}\nExec=/bin/true\n{extra}')


def exercise(root):
    data = root / 'data'
    apps = data / 'applications'
    theme = data / 'icons'
    exports = data / 'flatpak/exports/share'
    flat = exports / 'applications'
    config = root / '.config'
    for directory in [apps, config/'kohiko', config/'gtk-3.0', root/'runtime',
                      root/'empty', flat, exports/'icons/hicolor/24/apps']:
        directory.mkdir(mode=0o700, parents=True)
    # Newer GdkPixbuf versions discover XPM loaders through XDG_DATA_DIRS.
    # Expose loader definitions only, without importing host applications.
    for name in ['glycin-loaders', 'mime']:
        source = Path('/usr/share') / name
        if source.is_dir():
            (root/'empty'/name).symlink_to(source)
    for entry in Path('/var/lib/flatpak/exports/share/applications').glob('*.desktop'):
        (apps/entry.name).write_text('[Desktop Entry]\nHidden=true\n')
    (config/'kohiko/kohiko.conf').write_text('workspace.count=4\nauto_start_programs=\n'
                                            'launcher.internet_search=false\n')
    settings = config/'gtk-3.0/settings.ini'
    settings.write_text('[Settings]\ngtk-icon-theme-name=First\n')
    for name in ['First', 'Second', 'hicolor']:
        (theme/name/'24/apps').mkdir(parents=True)
        (theme/name/'index.theme').write_text('[Icon Theme]\nDirectories=24/apps\n[24/apps]\nSize=24\n')
    native = theme/'First/24/apps/studio.png'
    red = (240, 40, 70)
    blue = (20, 150, 255)
    green = (40, 225, 100)
    Image.new('RGB', (80, 40), red).save(native)
    Image.new('RGB', (64, 64), blue).save(theme/'Second/24/apps/studio.png')
    (exports/'icons/hicolor/24/apps/flat.svg').write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 20 20">'
        '<rect width="20" height="20" fill="#ff9900"/></svg>')
    for i in range(30):
        desktop(apps/f'native{i}.desktop', f'Canvas {i:02d}', 'studio')
    desktop(flat/'flat.desktop', 'Flatpak Viewer', 'flat')
    desktop(apps/'void.desktop', 'Missing Glyph', 'missing-glyph')
    desktop(apps/'wide.desktop', 'Wide ' + 'W'*120, native)
    env = dict(os.environ, KOHIKO_NO_AUTO_VOLUMES='1', HOME=str(root), XDG_CONFIG_HOME=str(config), XDG_DATA_HOME=str(data),
               XDG_DATA_DIRS=str(root/'empty'), XDG_CONFIG_DIRS=str(root/'empty'),
               XDG_STATE_HOME=str(root/'state'), XDG_CACHE_HOME=str(root/'cache'),
               XDG_RUNTIME_DIR=str(root/'runtime'), DBUS_SESSION_BUS_ADDRESS='unix:path='+str(root/'none'))
    with (root/'log').open('w') as log, subprocess.Popen(
            [sys.argv[1]], env=env, stdout=log, stderr=log) as wm:
        try:
            wait(lambda: '[INFO] ready' in (root/'log').read_text())
            win = d.create_resource_object('window', ipc()['window'])

            def open_view():
                ipc('dispatch launcher_toggle')
                wait(lambda: d.get_input_focus().focus == win)

            def snapshot():
                g = win.get_geometry()
                raw = win.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff)
                return Image.frombytes('RGB', (g.width, g.height), raw.data, 'raw', 'BGRX')

            def color():
                return snapshot().crop((16, 60, 54, 100)).getcolors(2000)

            def pixels(c):
                return dict((rgb, n) for n, rgb in color()).get(c, 0)

            def select(query):
                key('Escape')
                wait(lambda: not ipc()['open'])
                open_view()
                for char in query:
                    key(char)
                wait(lambda: ipc()['query'] == query)

            open_view()
            wait(lambda: ipc()['matches'] == 33)
            check(snapshot().size == (357, 300), 'compact monitor geometry')
            wait(lambda: pixels(red) > 120)
            check(d.get_input_focus().focus == win, 'open and focus populated result view')
            check(140 < pixels(red) < 400, 'wide source remains letterboxed')
            check(ipc()['decodes'] == 1, 'visible rows share a single decoded image')
            for _ in range(15):
                key('Escape')
                wait(lambda: not ipc()['open'])
                open_view()
            check(ipc()['decodes'] == 1 and pixels(red), 'warm reopen reuses decoded icons')
            Image.new('RGB', (80, 40), green).save(native)
            wait(lambda: pixels(green))
            check(not pixels(red), 'in-place icon replacement refreshes open view')
            settings.write_text('[Settings]\ngtk-icon-theme-name=Second\n')
            wait(lambda: pixels(blue))
            check(not pixels(green), 'theme change refreshes same name')
            key('Next')
            wait(lambda: ipc()['scroll'] > 0)
            check(ipc()['selected'] == ipc()['rows'], 'Page Down selects visible row')
            for width, height in [(330, 155), (620, 388), (390, 219)]:
                win.configure(width=width, height=height)
                d.sync()
                wait(lambda: ipc()['height'] == height)
                state = ipc()
                check(state['scroll'] <= state['selected'] < state['scroll'] + state['rows']
                      and snapshot().size == (width, height), 'resize keeps selection on screen')
            win.warp_pointer(40, 86)
            d.sync()
            for _ in range(12):
                for ev in X.ButtonPress, X.ButtonRelease:
                    xtest.fake_input(d, ev, 5)
            d.sync()
            wait(lambda: ipc()['scroll'] >= 12)
            state = ipc()
            check(state['selected'] >= state['scroll'], 'wheel never leaves selection above viewport')
            select('flatpak')
            wait(lambda: pixels((255, 153, 0)) > 150)
            check(ipc()['selected_label'] == 'Flatpak Viewer', 'Flatpak SVG painted from hicolor overlay')
            select('missing')
            wait(lambda: ipc()['selected_label'] == 'Missing Glyph')
            check(len(color()) >= 2, 'built-in fallback visible for missing icon')
            select('wide')
            wait(lambda: pixels(green))
            img = snapshot()
            check(len(img.crop((img.width-10, 60, img.width, 100)).getcolors(500)) == 1,
                  'long label stays inside viewport')
            xpm = root / 'legacy.xpm'
            xpm.write_text('/* XPM */\nstatic char * icon[] = {\n"2 2 1 1",\n"a c #e31b95",\n"aa",\n"aa"};\n')
            desktop(apps/'legacy.desktop', 'Legacy', xpm)
            wait(lambda: (root/'cache/kohiko/app_index.cache').exists())
            select('legacy')
            wait(lambda: ipc()['selected_label'] == 'Legacy')
            # Colour conversion in image loaders may round by one level.
            painted = wait(lambda: any(n > 100 and abs(r-227) <= 2 and abs(g-27) <= 2 and abs(b-149) <= 2
                                       for n, (r, g, b) in color()))
            check(painted, 'XPM icon painted')
            select('zzfresh')
            check(ipc()['matches'] == 0, 'initial empty query result')
            entry = apps/'installed.desktop'
            desktop(entry, 'Zzfresh', native)
            wait(lambda: ipc()['selected_label'] == 'Zzfresh')
            wait(lambda: pixels(green))
            check(pixels(green), 'live installation with absolute icon')
            desktop(entry, 'Zzfresh Edit', 'studio')
            wait(lambda: ipc()['selected_label'] == 'Zzfresh Edit' and pixels(blue))
            check(ipc()['matches'] == 1, 'edit replaces selected row and icon without reopen')
            desktop(entry, 'Zzfresh Edit', 'studio', 'Hidden=true\n')
            wait(lambda: ipc()['matches'] == 0)
            check(not pixels(blue), 'tombstone hides previously visible app')
            desktop(entry, 'Zzfresh Again', native)
            wait(lambda: ipc()['matches'] == 1)
            entry.unlink()
            wait(lambda: ipc()['matches'] == 0)
            check(not ipc()['selected_label'], 'live removal clears stale selection')
            key('Escape')
            wait(lambda: not ipc()['open'])
            (root/'canvas.svg').touch()
            select('canvas')
            wait(lambda: ipc()['files'] and not ipc()['file_pending'])
            check(ipc()['selected_label'].startswith('Canvas '), 'application ranking independent of appended file')
            (root/'zzpaper.pdf').touch()
            select('zzpaper')
            wait(lambda:ipc()['files']==1)
            check(ipc()['selected_label'].startswith('zzpaper.pdf'), 'watcher delivers created file')
            (root/'zzpaper.pdf').unlink()
            wait(lambda:ipc()['matches']==0)
            check(not ipc()['selected_label'],'watcher removes deleted file')
            prefs = config/'kohiko/kohiko.conf'
            base = prefs.read_text()
            select('canvas')
            wait(lambda: ipc()['files'] and not ipc()['file_pending'])
            check(ipc()['placeholder']=='Search apps, files and folders', 'enabled placeholder')
            prefs.write_text(base.replace('internet_search=false','internet_search=true')+'launcher.file_search=false\n')
            ipc('reloadsearch')
            wait(lambda: not ipc()['index_active'])
            state = ipc()
            check(not state['file_search'] and not state['file_pending'] and state['matches']==30
                  and not state['files'] and state['open'] and state['placeholder']=='Search apps'
                  and state['query']=='canvas', 'live disable removes file results and keeps current app query')
            db = root/'cache/kohiko/files-v1/index.sqlite'
            original = db.stat()
            assert all('files-v1/' not in os.readlink(fd) for fd in Path(f'/proc/{wm.pid}/fd').glob('*') if fd.exists())
            (root/'canvas.svg').rename(root/'zzoffline.pdf')
            select('zzoffline')
            ipc('reload')
            key('Return')
            time.sleep(.15)
            check(ipc()['open'] and ipc()['matches']==0 and not ipc()['file_pending'], 'no file, web or command fallback')
            desktop(entry, 'Zzoffline editor', native)
            wait(lambda: ipc()['selected_label']=='Zzoffline editor')
            check(ipc()['matches']==1 and db.stat().st_mtime_ns==original.st_mtime_ns,
                  'app discovery remains live with idle database')
            prefs.write_text(base+'launcher.file_search=true\n')
            ipc('reloadsearch')
            wait(lambda:ipc()['files']==1 and not ipc()['file_pending'])
            check(ipc()['matches']==2 and ipc()['open'] and db.stat().st_ino==original.st_ino,
                  'resuming reconciles rename in saved index without reopening launcher')
            prefs.write_text(base)
            key('Escape')
            wait(lambda:not ipc()['open'])
            with (config/'kohiko/kohiko.conf').open('a') as f:
                f.write('launcher.width=480\nlauncher.height=245\nlauncher.file_search=false\n')
            ipc('reload')
            wait(lambda:ipc()['height']==245)
            select('canvas')
            wait(lambda:ipc()['matches']==30)
            check(not ipc()['files'] and snapshot().size==(480,245),'explicit dimensions and disabled file search')
            key('Escape')
            wait(lambda:not ipc()['open'])
            ipc('dispatch notepad_toggle')
            wait(lambda: d.get_input_focus().focus not in (0,1,win,d.screen().root))
            for name in ['a','b','Return','c','d','Left','Delete','Escape']:
                key(name)
            note=config/'kohiko/notepad.txt'
            wait(note.exists)
            check(note.read_text()=='ab\nc','multiline note editing and persistence')
            ipc('dispatch quit')
            assert wm.wait(5) == 0
            print(count, 'launcher frame checks passed')
        except BaseException:
            print((root/'log').read_text()[-1500:], file=sys.stderr)
            raise
        finally:
            if wm.poll() is None:
                wm.terminate()
                wm.wait(5)


with tempfile.TemporaryDirectory() as tmp:
    exercise(Path(tmp))
