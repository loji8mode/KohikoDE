"""Verify the WM keeps serving X11 and commands during a split IPC request."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

from Xlib import Xatom, display

assert os.environ.get('KOHIKO_TEST_IPC_XVFB') == '1'
wm = Path(sys.argv[1]).resolve()
timing = '--timing' in sys.argv[2:]
path = '/tmp/kohiko' + os.environ['DISPLAY'].replace(':', '_').replace('.', '_') + '.sock'


def connect():
    sock = socket.socket(socket.AF_UNIX)
    sock.settimeout(3)
    sock.connect(path)
    return sock


def reply(sock):
    chunks = []
    while chunk := sock.recv(4096):
        chunks.append(chunk)
    return b''.join(chunks).decode().strip()


def command(request):
    with connect() as sock:
        sock.sendall((request + '\n').encode())
        sock.shutdown(socket.SHUT_WR)
        return reply(sock)


with tempfile.TemporaryDirectory(prefix='kohiko-ipc-') as tmp:
    folder = Path(tmp)
    env = os.environ.copy()
    for key in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CONFIG_DIRS', 'XDG_CACHE_HOME',
                'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        directory = folder / key
        directory.mkdir(mode=0o700)
        env[key] = str(directory)
    config = folder / 'kohiko.conf'
    config.write_text('auto_start_programs=\nlauncher.file_search=false\nkeyboard.layouts=\n')
    env.update(KOHIKO_CONFIG_PATH=str(config), KOHIKO_STATE_DIR=tmp, KOHIKO_NO_AUTO_VOLUMES='1',
               DBUS_SESSION_BUS_ADDRESS=f'unix:path={tmp}/none', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={tmp}/none')
    proc = subprocess.Popen([wm], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        deadline = time.monotonic() + 6
        while not os.path.exists(path) and time.monotonic() < deadline:
            time.sleep(.01)
        assert command('mode').lower() == 'rules'
        d = display.Display()
        active = d.intern_atom('_NET_CURRENT_DESKTOP')
        durations = []
        for trial in range(7 if timing else 2):
            with connect() as pending:
                time.sleep(.035)
                started = time.monotonic()
                workspace = trial % 2 + 2
                assert command(f'dispatch workspace {workspace}') == 'ok'
                while d.screen().root.get_full_property(active, Xatom.CARDINAL).value[0] != workspace - 1:
                    assert time.monotonic() - started < 3
                    time.sleep(.002)
                durations.append(round(1000 * (time.monotonic() - started), 3))
                if not timing:
                    pending.sendall(b'm')
                    assert command('mode').lower() == 'rules'
                    pending.sendall(b'ode\n')
                    assert reply(pending).lower() == 'rules'
        print(json.dumps({'workspace_x11_ms_with_pending_ipc': durations}), flush=True)
        assert timing or max(durations) < 500, 'IPC wait stalled workspace changes'
        if not timing:
            with connect() as legacy:
                legacy.sendall(b'mode')
                legacy.shutdown(socket.SHUT_WR)
                assert reply(legacy).lower() == 'rules'
            assert command('mode').lower() == 'rules'
            print('PASS: IPC split line, EOF delimiter, parallel requests and actual workspace publication')
    finally:
        proc.terminate()
        proc.wait(8)
