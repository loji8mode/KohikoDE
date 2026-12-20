"""Check typed startup launches, process placement, tray-only launch and restore."""
import json
import os
from pathlib import Path
import shlex
import sys
import tempfile

from Xlib import X
from test_interactive_settings import Driver, WM, ctl, fixture, process, wait

CLIENT = str(Path(sys.argv[4]).resolve())


def run(root):
    profile, _ = fixture(root)
    logs = root / 'launches'
    bindir = root / 'bin'

    def script(name, body):
        path = bindir / name
        path.write_text('#!/bin/sh\n' + body + '\n')
        path.chmod(0o755)
        return path

    application = script('startup-test-client', f'printf "application\\n" >> {shlex.quote(str(logs))}\n'
                         f'exec {shlex.quote(CLIENT)} --title "Managed Startup" --set-pid')
    script('hikoplayer-mini', f'printf "tray\\n" >> {shlex.quote(str(logs))}')
    script('hikoplayer', f'printf "wrong-normal-launch\\n" >> {shlex.quote(str(logs))}')
    script('startup-command', f'printf "custom:%s:%s\\n" "$START_TAG" "$1" >> {shlex.quote(str(logs))}')
    entry = '[Desktop Entry]\nType=Application\nName=Managed Startup\nExec=' + str(application) + '\n'
    (root / 'data/applications/org.Example.Startup.desktop').write_text(entry)
    (root / 'config/autostart').mkdir()
    (root / 'config/autostart/org.Example.Startup.desktop').write_text(entry)
    profile.write_text(profile.read_text() + f'''
auto_start_programs={application}
workspace2={application}
autostart.entry=1,2,minimized,app,org.Example.Startup.desktop
autostart.entry=1,0,tray,app,hikoplayer.desktop
autostart.entry=1,0,normal,command,START_TAG=kept startup-command "separate argument"
autostart.entry=0,0,normal,command,startup-command disabled
''')

    ui = Driver()

    def client():
        try:
            windows = json.loads(ctl('clients'))
            return next((window for window in windows if window['title'] == 'Managed Startup'), None)
        except Exception:
            return None

    with process(WM, root):
        def iconified():
            opening = client()
            return opening if opening and opening['minimized'] and opening['workspace'] == 2 else None
        item = wait('new desktop app is iconified on workspace 2', iconified, 10)
        window = ui.display.create_resource_object('window', item['id'])
        assert window.get_attributes().map_state == X.IsUnmapped
        wait('tray and custom command ran', lambda: logs.exists() and len(logs.read_text().splitlines()) >= 3)
        assert sorted(logs.read_text().splitlines()) == ['application', 'custom:kept:separate argument', 'tray']
        assert ctl('restorestartup') == 'Restored 1 startup windows.'
        assert not client()['minimized']
        assert ctl('dispatch', 'workspace', '2') == 'ok'
        wait('restored startup window mapped', lambda: window.get_attributes().map_state == X.IsViewable)
    with process(WM, root):
        wait('same session adoption', client)
        assert sorted(logs.read_text().splitlines()) == ['application', 'custom:kept:separate argument', 'tray']
    print('PASS: managed startup deduplication, command arguments, tray entry, disabled entry, workspace, minimize and restore')


with tempfile.TemporaryDirectory(prefix='kohiko-startup-managed-') as root:
    run(Path(root))
