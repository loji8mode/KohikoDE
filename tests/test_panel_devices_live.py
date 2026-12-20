"""Measure D-Bus event-to-pixel updates in the three independent X11 clients."""
from contextlib import ExitStack
from pathlib import Path
import os
import subprocess as sp
import sys
import tempfile
import time

import dbus
from PIL import Image
from Xlib import X, Xatom, display, error
from Xlib.ext import xtest

wm, network, bluetooth = sys.argv[1:]
shots = Path(os.environ['KOHIKO_PANEL_SHOTS']) if os.environ.get('KOHIKO_PANEL_SHOTS') else None


def run(profile):
    for var, directory in [('HOME','home'), ('XDG_CONFIG_HOME','config'), ('XDG_CONFIG_DIRS','empty'),
                           ('XDG_CACHE_HOME','cache'), ('XDG_STATE_HOME','state'), ('XDG_DATA_HOME','data'),
                           ('XDG_RUNTIME_DIR','run')]:
        p = profile / directory
        p.mkdir(mode=0o700)
        os.environ[var] = str(p)
    conf = profile / 'kohiko.conf'
    conf.write_text('auto_start_programs=\nlauncher.file_search=false\nkeyboard.layouts=\n')
    os.environ.update(KOHIKO_CONFIG_PATH=str(conf), KOHIKO_STATE_DIR=str(profile), KOHIKO_NO_AUTO_VOLUMES='1',
                      DBUS_SYSTEM_BUS_ADDRESS=os.environ['DBUS_SESSION_BUS_ADDRESS'])
    d = display.Display()
    root = d.screen().root
    xembed = d.intern_atom('_XEMBED_INFO')
    selection = d.intern_atom('_NET_SYSTEM_TRAY_S0')

    def wait(fn, label):
        limit = time.monotonic() + 6
        while time.monotonic() < limit:
            try:
                value = fn()
                if value:
                    return value
            except (error.BadWindow, error.BadMatch):
                # The popup can resize between GetGeometry and GetImage.
                pass
            time.sleep(.001)
        raise AssertionError(label)

    def grab(w):
        r = w.get_geometry()
        return Image.frombytes('RGB',(r.width,r.height),w.get_image(0,0,r.width,r.height,X.ZPixmap,0xffffff).data,'raw','BGRX')

    def save(w,name):
        if shots: grab(w).save(shots / (name+'.png'))

    def windows(w):
        for child in w.query_tree().children:
            yield child
            yield from windows(child)

    def chips():
        return [w for w in windows(root) if w.query_tree().parent.id != root.id and w.get_full_property(xembed,Xatom.CARDINAL)
                and w.get_attributes().map_state == X.IsViewable]

    def click(w, x, y, button):
        w.warp_pointer(x,y)
        d.sync()
        d.xtest_fake_input(X.ButtonPress,button)
        d.xtest_fake_input(X.ButtonRelease,button)
        d.sync()

    def popup(name):
        return next((w for w in root.query_tree().children if w.get_wm_name() == name + ' tray popup'
                     and w.get_attributes().map_state == X.IsViewable), None)

    with ExitStack() as scope:
        def start(*args, stdout=sp.DEVNULL):
            p = sp.Popen(args, stdout=stdout)
            def stop():
                if p.poll() is None:
                    p.terminate()
                    p.wait(timeout=6)
            scope.callback(stop)
            return p

        mock = start(sys.executable, Path(__file__).with_name('mock_panel_services.py'), stdout=sp.PIPE)
        assert mock.stdout.readline() == b'ready\n'
        fixture = dbus.Interface(dbus.SystemBus().get_object('org.kohiko.PanelFixture','/org/kohiko/PanelFixture'),
                                 'org.kohiko.PanelFixture')
        start(wm)
        wait(lambda:d.get_selection_owner(selection),'tray selection')
        for title, kind, binary in [('Connections','network',network), ('Bluetooth','bluetooth',bluetooth)]:
            known = {w.id for w in chips()}
            start(binary)
            chip = wait(lambda: next((w for w in chips() if w.id not in known),None), 'tray icon failed to dock')
            time.sleep(.3)
            wait(lambda: chip.get_geometry().x + 12 <= chip.query_tree().parent.get_geometry().width,
                 'tray container did not expose the newly docked icon')
            click(chip,8,8,3)
            try:
                panel = wait(lambda:popup(title),title)
            except AssertionError:
                print([(w.id, w.get_wm_name(), w.get_geometry().x, w.get_attributes().map_state)
                       for w in root.query_tree().children], flush=True)
                raise
            time.sleep(.15)
            save(panel,kind+'-popup')
            save(chip,kind+'-tray-connected')
            timings = []
            for _ in range(5):
                previous = grab(panel).tobytes()
                now = time.monotonic()
                fixture.Change(kind)
                wait(lambda: popup(title).id == panel.id and grab(panel).tobytes() != previous,
                     f'{kind} ignored a real D-Bus property update while open')
                timings.append(round(1000*(time.monotonic()-now),2))
            if kind == 'bluetooth' and shots:
                r = root.get_geometry()
                raw = root.get_image(0, 0, r.width, 26, X.ZPixmap, 0xffffff)
                Image.frombytes('RGB', (r.width, 26), raw.data, 'raw', 'BGRX').save(shots / 'devices-panel.png')
            print(f'{kind} D-Bus signal-to-visible-update ms {timings}', flush=True)
            save(panel,kind+'-popup-updated')
            save(chip,kind+'-tray-updated')
            if kind == 'network':
                network_chip = chip
                network_pixels = grab(chip).tobytes()
            if kind == 'bluetooth':
                previous = grab(panel).tobytes()
                fixture.Change('disconnect')
                wait(lambda:grab(panel).tobytes()!=previous,'Bluetooth disconnect')
                save(chip,'bluetooth-tray-disconnected')
                previous = grab(panel).tobytes()
                fixture.Change('off')
                wait(lambda:grab(panel).tobytes()!=previous,'Bluetooth adapter powered off')
                save(chip,'bluetooth-tray-off')
                previous = grab(panel).tobytes()
                mock.terminate()
                mock.wait(timeout=5)
                wait(lambda:grab(panel).tobytes()!=previous,'Bluetooth service disappearance')
                save(panel,'bluetooth-popup-unavailable')
                wait(lambda: grab(network_chip).tobytes() != network_pixels, 'NetworkManager disappearance')
                save(network_chip,'network-tray-off')
            click(root,300,450,1)
            wait(lambda:not popup(title),f'{kind} outside dismissal')
    print('PASS: Network and Bluetooth use live D-Bus events and retain the mapped popup')


with tempfile.TemporaryDirectory(prefix='kohiko-panel-devices-') as td:
    run(Path(td))
