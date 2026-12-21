"""Existing tray windows must survive and re-dock after a WM restart."""
from contextlib import closing
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from Xlib import X, display, protocol

assert os.environ.get('KOHIKO_TEST_TRAY_RESTART') == '1'
WM, NATIVE = sys.argv[1:3]


def wait(condition, description):
    until = time.monotonic() + 7
    while time.monotonic() < until:
        if result := condition():
            return result
        time.sleep(.02)
    raise AssertionError(description)


with tempfile.TemporaryDirectory(prefix='kohiko-tray-restart-') as tmp, closing(display.Display()) as d:
    folder = Path(tmp)
    env = os.environ.copy()
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME',
                'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        path = folder / key
        path.mkdir(mode=0o700)
        env[key] = str(path)
    config = folder / 'kohiko.conf'
    config.write_text('auto_start_programs=\nlauncher.file_search=false\nkeyboard.layouts=\n')
    env.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=tmp, KOHIKO_NO_AUTO_VOLUMES='1',
               DBUS_SESSION_BUS_ADDRESS=f'unix:path={tmp}/none', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={tmp}/none')
    root = d.screen().root
    selection, opcode = map(d.intern_atom, ('_NET_SYSTEM_TRAY_S0', '_NET_SYSTEM_TRAY_OPCODE'))

    def start(program):
        return subprocess.Popen([program], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def shut(process):
        if process and process.poll() is None:
            process.terminate()
            process.wait(7)

    def dock(owner, window):
        owner.send_event(protocol.event.ClientMessage(window=owner, client_type=opcode,
                         data=(32, [0, 0, window.id, 0, 0])))
        d.sync()
        wait(lambda: window.query_tree().parent == owner, 'external icon did not re-dock')

    wm, native = None, None
    try:
        wm = start(WM)
        owner = wait(lambda: d.get_selection_owner(selection), 'no tray selection')
        bar = owner.query_tree().parent
        external = root.create_window(0, 0, 20, 20, 0, X.CopyFromParent, X.InputOutput)
        dock(owner, external)
        native = start(NATIVE)

        def native_icon(primary_bar):
            for tray in primary_bar.query_tree().children:
                for item in tray.query_tree().children:
                    if item != external:
                        return item

        icon = wait(lambda: native_icon(bar), 'native tray icon did not dock')
        for _ in range(2):
            shut(wm)
            assert external.query_tree().parent == root, 'shutdown destroyed the external XID'
            assert icon.query_tree().parent == root, 'shutdown destroyed the native XID'
            assert external.get_attributes().map_state == X.IsUnmapped, 'external icon flashed on the root'
            assert icon.get_attributes().map_state == X.IsUnmapped, 'native icon flashed on the root'
            wm = start(WM)
            owner = wait(lambda: d.get_selection_owner(selection), 'tray selection did not return')
            dock(owner, external)
            bar = owner.query_tree().parent
            wait(lambda: native_icon(bar) == icon, 'native icon did not re-dock with its original XID')
        print('PASS: native and third-party XEmbed XIDs survive two WM restarts')
    finally:
        shut(native)
        shut(wm)
