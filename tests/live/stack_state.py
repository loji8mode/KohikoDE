"""Real X clients and an independent XTEST observer on the harness's private server."""
import json
import subprocess
import sys
import time
from pathlib import Path

from Xlib import X, XK, Xatom, display, protocol
from Xlib.ext import xtest

ctl, config = sys.argv[1:3]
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


def create(name, width=400, height=300, parent=None, hints=(), color=0xFF0000,
           role=None, limit=None, mapped=True):
    w = root.create_window(0, 0, width, height, 0, X.CopyFromParent, background_pixel=color,
                           event_mask=X.ButtonPressMask | X.KeyPressMask)
    w.set_wm_class(name, name)
    w.set_wm_name(name)
    if role:
        w.change_property(atom('WM_WINDOW_ROLE'), Xatom.STRING, 8, role.encode())
    if limit:
        w.set_wm_normal_hints(flags=1 << 5, max_width=limit[0], max_height=limit[1])
    if parent:
        w.set_wm_transient_for(parent)
    if hints:
        w.change_property(state, Xatom.ATOM, 32, hints)
    w.map()
    d.sync()
    expect('map ' + name, lambda: (not mapped or w.get_attributes().map_state == X.IsViewable) and client(w))
    return w


def click(x, y):
    xtest.fake_input(d, X.MotionNotify, x=x, y=y)
    xtest.fake_input(d, X.ButtonPress, 1)
    xtest.fake_input(d, X.ButtonRelease, 1)
    d.sync()


def round_trip():
    dispatch('workspace', '2')
    dispatch('workspace', '1')


def key(name, down):
    xtest.fake_input(d, X.KeyPress if down else X.KeyRelease,
                     d.keysym_to_keycode(XK.string_to_keysym(name)))


def shortcut(*names):
    for name in names:
        key(name, True)
    for name in reversed(names):
        key(name, False)
    d.sync()


def drag(start, end, button=1, during=None):
    xtest.fake_input(d, X.MotionNotify, x=start[0], y=start[1])
    key('Super_L', True)
    xtest.fake_input(d, X.ButtonPress, button)
    xtest.fake_input(d, X.MotionNotify, x=end[0], y=end[1])
    d.sync()
    if during:
        during()
    xtest.fake_input(d, X.ButtonRelease, button)
    key('Super_L', False)
    d.sync()


def destroy(w):
    w.destroy()
    d.sync()
    expect('unmanaged after destroy', lambda: not client(w))


def mode(name):
    path = Path(config)
    lines = path.read_text().splitlines()
    path.write_text(''.join(('general.window_management_mode=' + name
                             if line.startswith('general.window_management_mode=') else line)
                            + '\n' for line in lines))
    ipc('reload')
    expect('mode ' + name, lambda: ipc('mode') == name)


def stacking():
    large = create('Float', 900, 700, color=0x0000FF)
    small = create('Float', 240, 180)
    expect('small above large initially', lambda: ordered(large, small))
    click(600, 480)
    expect('focus exposed large', lambda: focused(large))
    round_trip()
    expect('small remains above large after workspace return', lambda: ordered(large, small))
    expect('pixel at overlap belongs to red client',
           lambda: int.from_bytes(root.get_image(960, 540, 1, 1, X.ZPixmap, 0xffffff).data,
                                  sys.byteorder) & 0xffffff == 0xff0000)
    mid = create('Float', 620, 460)
    for i in range(6):
        mode(('Adaptive', 'Rules')[i % 2])
        round_trip()
        expect('triple overlap retains size order', lambda: ordered(large, mid, small))
    change(large, 1, above)
    expect('explicit above overrides size', lambda: ordered(mid, small, large))
    change(large, 0, above)
    expect('above removed', lambda: ordered(large, mid, small))
    click(600, 480)
    expect('large active behind small', lambda: focused(large))
    before = geom(large)
    drag((960, 540), (1080, 610))
    expect('drag targets visible small client',
           lambda: focused(small) and geom(small)[:2] == (960, 533) and geom(large) == before)
    small.configure(width=800, height=600)
    d.sync()
    expect('resize reverses overlap priority', lambda: ordered(large, small, mid))
    small.configure(x=0, y=30, width=620, height=460)
    d.sync()
    expect('equal area uses last activation', lambda: ordered(mid, small))
    small.configure(x=670, y=320)
    d.sync()
    expect('equal sizes overlap', lambda: geom(small)[:2] == (670, 320) and ordered(mid, small))
    message(mid, '_NET_ACTIVE_WINDOW', 2)
    expect('explicit equal-sized activation raises immediately', lambda: focused(mid) and ordered(small, mid))
    round_trip()
    expect('equal order survives workspace return', lambda: ordered(small, mid))
    destroy(mid)
    expect('close top client', lambda: ordered(large, small) and focused(small))
    dispatch('togglefloating')
    expect('float to tile', lambda: not client(small)['floating'] and ordered(small, large))
    dispatch('togglefloating')
    expect('tile to float', lambda: ordered(large, small) and client(small)['floating'])


work_area = (0, 26, 1920, 1054, 0)
screen = (0, 0, 1920, 1080, 0)


def maximize():
    left, right = create('Left'), create('Right')
    original = geom(left), geom(right)
    change(left, 1, vert, horz)
    expect('maximization fills work area and activates left',
           lambda: focused(left) and ordered(right, left) and geom(left) == work_area)
    expect('both maximize flags', lambda: set(prop(left, state)) == {vert, horz})
    dispatch('focus', 'next')
    dispatch('focus', 'right')
    message(right, '_NET_ACTIVE_WINDOW', 2)
    right.set_input_focus(X.RevertToPointerRoot, X.CurrentTime)
    d.sync()
    expect('blocked activation and direct X focus theft', lambda: focused(left))
    while d.pending_events():
        d.next_event()
    # The passive button grab freezes pointer delivery until the WM replays
    # the press. A sync on this connection is not a barrier on the WM.
    def received(kind):
        while d.pending_events():
            event = d.next_event()
            if event.type == kind:
                assert event.window == left, event
                return True
        return False
    click(1550, 600)
    expect('actual click delivered to maximized owner', lambda: received(X.ButtonPress))
    shortcut('a')
    expect('actual key delivered to maximized owner', lambda: received(X.KeyPress))
    for _ in range(3):
        round_trip()
        expect('workspace preserves activation and maximization',
               lambda: focused(left) and ordered(right, left) and geom(left) == work_area)
    dispatch('fullscreen')
    expect('fullscreen nested over max', lambda: geom(left) == screen and
           set(prop(left, state)) == {vert, horz, full})
    change(left, 0, full)
    expect('leaving fullscreen restores max', lambda: geom(left) == work_area and focused(left))
    shortcut('Super_L', 'm')
    expect('key restores exact BSP slots', lambda: (geom(left), geom(right)) == original)
    shortcut('Super_L', 'm')
    expect('key re-maximizes', lambda: geom(left) == work_area)
    def check_carried():
        expect('drag picks maximized tile across underlying split',
               lambda: focused(left) and geom(left)[1] == original[0][1] + 50 and geom(right) == original[1])
    drag((1460, 500), (1400, 550), during=check_carried)
    expect('drop swaps intended client', lambda: geom(left) == original[1] and focused(left))
    dispatch('maximize')
    expect('maximize after swap', lambda: geom(left) == work_area)
    shortcut('Super_L', 'Shift_L', '2')
    expect('keyboard transfer follows active XID', lambda: client(left)['workspace'] == 2 and
           client(right)['workspace'] == 1 and focused(right) and left.get_attributes().map_state == X.IsUnmapped)
    dispatch('workspace', '2')
    expect('transferred window retains max', lambda: geom(left) == work_area and focused(left))
    dispatch('movetoworkspace', '1')
    dispatch('workspace', '1')
    expect('return to populated workspace', lambda: focused(left) and ordered(right, left))
    message(left, 'WM_CHANGE_STATE', 3)
    expect('iconify releases focus', lambda: focused(right) and left.get_attributes().map_state == X.IsUnmapped
           and geom(right) == work_area and hidden in prop(left, state) and prop(left, atom('WM_STATE'))[0] == 3)
    left.map()
    d.sync()
    expect('deiconify restores maximization', lambda: focused(left) and ordered(right, left)
           and geom(left) == work_area and hidden not in prop(left, state))
    destroy(left)
    expect('close restores visible focus and whole BSP area', lambda: focused(right) and geom(right) == work_area)


def dialogs():
    tile = create('Base')
    owner = create('Float', 640, 480, role=ipc('mode'))
    original = geom(owner)
    extra = atom('_KOHIKO_TEST_UNRELATED')
    owner.change_property(state, Xatom.ATOM, 32, [extra, vert])
    d.sync()
    expect('vertical state independent', lambda: geom(owner) == (original[0], 26, 640, 1054, 0))
    change(owner, 1, horz)
    expect('second axis completes maximize', lambda: geom(owner) == work_area)
    dialog = create('Dialog', 390, 210, parent=owner, hints=[modal])
    expect('modal accessible above max', lambda: ordered(tile, owner, dialog) and focused(dialog))
    message(tile, '_NET_ACTIVE_WINDOW', 2)
    # Use a subsequent PropertyNotify as a barrier on the WM connection.
    dialog.set_wm_name('AfterActivation')
    d.sync()
    expect('covered tile activation respects modal of maximized owner',
           lambda: client(dialog).get('title') == 'AfterActivation' and focused(dialog))
    click(100, 170)
    round_trip()
    expect('modal survives parent click and workspace return', lambda: focused(dialog) and ordered(owner, dialog))
    change(owner, 1, full)
    expect('modal above fullscreen owner', lambda: geom(owner) == screen and ordered(owner, dialog)
           and focused(dialog))
    child = create('Child', 230, 160, parent=dialog)
    expect('nested transient', lambda: ordered(owner, dialog, child) and focused(child))
    destroy(child)
    destroy(dialog)
    expect('focus returns to fullscreen owner', lambda: focused(owner))
    change(owner, 0, full)
    change(owner, 0, vert, horz)
    expect('exact floating restore, unrelated hint retained',
           lambda: geom(owner) == original and prop(owner, state) == [extra])
    change(owner, 1, vert, horz)
    expect('maximize before move', lambda: geom(owner) == work_area)
    underlying = geom(tile)
    drag((1440, 540), (1500, 580))
    expect('restore and move expanded float only', lambda: focused(owner) and geom(tile) == underlying
           and geom(owner) != original and geom(owner)[2:] == original[2:] and prop(owner, state) == [extra])
    dispatch('maximize')
    drag((1300, 600), (1420, 690), button=3)
    expect('resize targets maximized float only', lambda: focused(owner) and geom(tile) == underlying
           and geom(owner)[2:4] == (760, 570))
    destroy(owner)
    pre = create('Float', 520, 330, hints=[vert, horz], role='initial')
    expect('pre-map request', lambda: geom(pre) == work_area and focused(pre))
    dispatch('maximize')
    expect('pre-map restore', lambda: geom(pre)[2:4] == (520, 330))


def sizes():
    w = create('Float', role='editor')
    key_id = client(w)['preferenceKey']
    drag((1100, 650), (1250, 750), button=3)
    expect('manual size selected', lambda: geom(w)[2:4] == (550, 400))
    expect('manual size persisted in Rules', lambda: 'size 550x400' in ipc('preferences', 'list', key_id))
    w.configure(width=300, height=240)
    d.sync()
    expect('client requests do not train', lambda: geom(w)[2:4] == (300, 240))
    dispatch('maximize')
    dispatch('fullscreen')
    dispatch('fullscreen')
    destroy(w)
    other = create('Float', role='other')
    expect('role isolation', lambda: geom(other)[2:4] == (400, 300))
    destroy(other)
    limited = create('Float', role='editor', limit=(450, 320))
    expect('client size constraints', lambda: geom(limited)[2:4] == (450, 320))
    destroy(limited)
    restored = create('Float', role='editor')
    expect('reopen restores original manual size', lambda: geom(restored)[2:4] == (550, 400))
    destroy(restored)


def restarted():
    w = create('Float', role='editor')
    expect('restart preserves size', lambda: geom(w)[2:4] == (550, 400))
    destroy(w)
    assert ipc('preferences', 'reset-size', 'Float') == 'ok'
    w = create('Float', role='editor')
    expect('application size reset', lambda: geom(w)[2:4] == (400, 300))
    destroy(w)


def learn():
    mode('Adaptive')
    for i in range(3):
        w = create('Learn')
        expect('no mode prediction before three actions', lambda: not client(w)['floating'])
        pref = client(w)['preferenceKey']
        dispatch('togglefloating')
        expect('intentional float', lambda: client(w)['floating'])
        drag((960, 550), (1440, 790))
        expect('manual move', lambda: geom(w)[0] > 800)
        destroy(w)
    data = ipc('preferences', 'list', pref)
    assert 'mode floating' in data and 'x right' in data and 'y bottom' in data, data
    w = create('Learn')
    expect('predicted floating mode and placement', lambda: client(w)['floating'] and
           geom(w)[0] + geom(w)[2] >= 1900 and geom(w)[1] + geom(w)[3] >= 1060)
    round_trip()
    destroy(w)
    expect('prediction and workspace return add no votes', lambda: ipc('preferences', 'list', pref) == data)
    mode('Rules')
    w = create('Learn')
    expect('Rules ignores learned mode', lambda: not client(w)['floating'])
    destroy(w)
    mode('Adaptive')
    assert ipc('preferences', 'set', pref, 'workspace', '3') == 'ok'
    w = create('Learn', mapped=False)
    expect('edit destination independently', lambda: client(w)['workspace'] == 3 and client(w)['floating'])
    destroy(w)
    assert ipc('preferences', 'delete', pref, 'workspace') == 'ok'
    path = Path(config)
    original = path.read_text()
    path.write_text(original + '\nwindowrule=app:Learn mode:tiled workspace:1\n')
    ipc('reload')
    w = create('Learn')
    expect('manual mode has priority', lambda: not client(w)['floating'])
    destroy(w)
    assert ipc('preferences', 'reset', pref) == 'ok'
    expect('reset leaves manual rules intact', lambda: 'windowrule=app:Learn' in path.read_text())
    path.write_text(original)
    ipc('reload')
    w = create('Learn')
    expect('reset removes prediction', lambda: not client(w)['floating'])
    destroy(w)
    mode('Rules')


def relative_placement():
    mode('Adaptive')
    peer = create('Peer')
    for _ in range(3):
        w = create('TileChoice')
        expect('tile opens to right while uncertain', lambda: geom(w)[0] > geom(peer)[0])
        dispatch('move', 'left')
        expect('intentional swap to left', lambda: geom(w)[0] < geom(peer)[0])
        destroy(w)
    w = create('TileChoice')
    expect('relative tile preference places in left slot', lambda: geom(w)[0] < geom(peer)[0])
    pref = client(w)['preferenceKey']
    expect('single-axis tile evidence', lambda: 'tile-x left' in ipc('preferences', 'list', pref)
           and 'tile-y' not in ipc('preferences', 'list', pref))
    destroy(w)
    destroy(peer)
    w = create('TileChoice')
    expect('no peer leaves whole workspace intact', lambda: geom(w) == work_area)
    destroy(w)
    for _ in range(3):
        w = create('Moving')
        dispatch('movetoworkspace', '3')
        expect('intentional workspace transfer', lambda: client(w)['workspace'] == 3)
        destroy(w)
    w = create('Moving', mapped=False)
    expect('workspace prediction without floating inference',
           lambda: client(w)['workspace'] == 3 and not client(w)['floating'])
    pref = client(w)['preferenceKey']
    baseline = ipc('preferences', 'list', pref)
    dispatch('workspace', '3')
    mode('Rules')
    mode('Adaptive')
    expect('reveal and reload do not train', lambda: ipc('preferences', 'list', pref) == baseline)
    destroy(w)
    dispatch('workspace', '1')
    mode('Rules')


def close_mid_drag():
    tile = create('DragBase')
    w = create('Float', role='drag')
    drag((960, 540), (910, 530), during=lambda: destroy(w))
    expect('closing client mid-drag leaves safe focus', lambda: focused(tile))
    drag((950, 500), (990, 540))
    destroy(tile)
    expect('closing during snap-back leaves WM responsive', lambda: ipc('activewindow') == 'null')


if len(sys.argv) > 3:
    restarted()
    learn()
    relative_placement()
    close_mid_drag()
    print(checks, 'post-restart checks passed')
    sys.exit(0)


failures = []
for case in (stacking, maximize, dialogs):
    for policy in ('Rules', 'Adaptive'):
        mode(policy)
        try:
            case()
        except AssertionError as error:
            failures.append(f'{case.__name__} {policy}: {error}')
        finally:
            for c in json.loads(ipc('clients')):
                d.create_resource_object('window', c['id']).destroy()
            d.sync()
            expect('clean up clients', lambda: not json.loads(ipc('clients')))
            dispatch('workspace', '1')
if failures:
    raise AssertionError('\n'.join(failures))
mode('Rules')
sizes()
print(checks, 'checks passed')
