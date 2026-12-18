"""Real X clients and an independent XTEST observer on the harness's private server."""
import json
import subprocess
import sys
import time
from pathlib import Path

from Xlib import X, XK, Xatom, display, protocol
from Xlib.ext import xtest

ctl, config = sys.argv[1:]
d = display.Display()
root = d.screen().root
atom = d.intern_atom
state = atom('_NET_WM_STATE')
vert, horz, full, above, modal, hidden = [
    atom('_NET_WM_STATE_' + name) for name in
    ('MAXIMIZED_VERT', 'MAXIMIZED_HORZ', 'FULLSCREEN', 'ABOVE', 'MODAL', 'HIDDEN')]
checks = 0


def ipc(*args):
    return subprocess.check_output([ctl, *args], text=True).strip()


def dispatch(*args):
    ipc('dispatch', *args)


def client(w):
    return next((c for c in json.loads(ipc('clients')) if c['id'] == w.id), {})


def expect(label, predicate):
    global checks
    deadline = time.monotonic() + 2
    while not predicate():
        if time.monotonic() > deadline:
            raise AssertionError(f'{label}: stack {stack()}, focus {d.get_input_focus().focus}, '
                                 f'active {prop(root, atom("_NET_ACTIVE_WINDOW"))}, {ipc("clients")}')
        time.sleep(0.01)
    checks += 1
    print('PASS', label, flush=True)


def prop(w, key):
    p = w.get_full_property(key, X.AnyPropertyType)
    return list(p.value) if p else []


def stack():
    return [w.id for w in root.query_tree().children]


def ordered(*windows):
    ids = stack()
    return all(w.id in ids for w in windows) and all(
        ids.index(a.id) < ids.index(b.id) for a, b in zip(windows, windows[1:]))


def geom(w):
    g = w.get_geometry()
    return g.x, g.y, g.width, g.height, g.border_width


def focused(w):
    return (d.get_input_focus().focus == w and prop(root, atom('_NET_ACTIVE_WINDOW')) == [w.id]
            and client(w).get('focused') and json.loads(ipc('activewindow'))['id'] == w.id)


def message(w, name, *data):
    event = protocol.event.ClientMessage(window=w, client_type=atom(name),
                                         data=(32, list(data) + [0] * (5 - len(data))))
    root.send_event(event, event_mask=X.SubstructureRedirectMask | X.SubstructureNotifyMask)
    d.sync()


def change(w, action, *flags):
    message(w, '_NET_WM_STATE', action, *flags)


def create(name, width=400, height=300, parent=None, hints=(), color=0xFF0000):
    w = root.create_window(0, 0, width, height, 0, X.CopyFromParent, background_pixel=color,
                           event_mask=X.ButtonPressMask | X.KeyPressMask)
    w.set_wm_class(name, name)
    w.set_wm_name(name)
    if parent:
        w.set_wm_transient_for(parent)
    if hints:
        w.change_property(state, Xatom.ATOM, 32, hints)
    w.map()
    d.sync()
    expect('map ' + name, lambda: w.get_attributes().map_state == X.IsViewable and client(w))
    return w


def click(x, y):
    xtest.fake_input(d, X.MotionNotify, x=x, y=y)
    xtest.fake_input(d, X.ButtonPress, 1)
    xtest.fake_input(d, X.ButtonRelease, 1)
    d.sync()


def round_trip():
    dispatch('workspace', '2')
    dispatch('workspace', '1')


def stacking():
    large = create('Float', 900, 700, color=0x0000FF)
    small = create('Float', 240, 180)
    expect('small above large initially', lambda: ordered(large, small))
    click(600, 480)
    expect('focus exposed large', lambda: focused(large))
    round_trip()
    expect('small remains above large after workspace return', lambda: ordered(large, small))


def maximize():
    left, right = create('Left'), create('Right')
    change(left, 1, vert, horz)
    expect('maximization fills work area and activates left',
           lambda: focused(left) and ordered(right, left) and geom(left) == (0, 26, 1920, 1054, 0))


failures = []
for case in (stacking, maximize):
    try:
        case()
    except AssertionError as error:
        failures.append(str(error))
    finally:
        for c in json.loads(ipc('clients')):
            d.create_resource_object('window', c['id']).destroy()
        d.sync()
        expect('clean up clients', lambda: not json.loads(ipc('clients')))
if failures:
    raise AssertionError('\n'.join(failures))
print(checks, 'checks passed')
