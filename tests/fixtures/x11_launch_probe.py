"""Disposable X11 client used by the launch and lock regressions."""
import os
from pathlib import Path
import sys
import time

from Xlib import X, Xatom, display, protocol

name = sys.argv[1]
time.sleep(.04)
conn = display.Display()
root = conn.screen().root
window = root.create_window(0, 0, 640, 480, 0, X.CopyFromParent, X.InputOutput,
                            background_pixel=0xf1369a, event_mask=X.PropertyChangeMask)
window.set_wm_name(name)
window.set_wm_class(name, name)
window.change_property(conn.intern_atom('_NET_WM_PID'), Xatom.CARDINAL, 32, [os.getpid()])
if name == 'AutostartProbe':
    window.change_property(conn.intern_atom('_NET_WM_STATE'), Xatom.ATOM, 32,
                           [conn.intern_atom('_NET_WM_STATE_FULLSCREEN')])
window.map()
conn.flush()
while window.get_attributes().map_state != X.IsViewable:
    time.sleep(.004)

timestamp = X.CurrentTime
if name in ('LauncherProbe', 'MouseProbe'):
    # Use an X server timestamp as an application toolkit can at startup.
    marker = conn.intern_atom('_KOHIKO_TEST_ACTIVATION_TIME')
    window.change_property(marker, Xatom.CARDINAL, 32, [1])
    conn.flush()
    while True:
        event = conn.next_event()
        if event.type == X.PropertyNotify and event.atom == marker:
            timestamp = event.time
            break

root.send_event(protocol.event.ClientMessage(window=window,
    client_type=conn.intern_atom('_NET_ACTIVE_WINDOW'), data=(32, [1, timestamp, 0, 0, 0])),
    event_mask=X.SubstructureRedirectMask | X.SubstructureNotifyMask)
conn.sync()
Path(os.environ['XDG_RUNTIME_DIR'], name).write_text(f'{os.getpid()} {window.id}')
while True:
    conn.next_event()
