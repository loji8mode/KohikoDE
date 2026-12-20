"""Use the private PipeWire graph supplied by test_audio_notification_live.sh."""
import os
from pathlib import Path
import json
import subprocess as sp
import time

from PIL import Image
from Xlib import X, Xatom, display, error
from Xlib.ext import xtest

d = display.Display()
root = d.screen().root
base = Path(os.environ['KOHIKO_TEST_SHOTS']) if os.environ.get('KOHIKO_TEST_SHOTS') else None


def pactl(*args):
    return sp.check_output(['pactl', *args], text=True).strip()


def wait(fn, label):
    until = time.monotonic() + 5
    while time.monotonic() < until:
        try:
            result = fn()
            if result:
                return result
        except error.BadWindow:
            pass
        time.sleep(.005)
    raise AssertionError(label)


def snapshot(w):
    g = w.get_geometry()
    return Image.frombytes('RGB', (g.width,g.height), w.get_image(0,0,g.width,g.height,X.ZPixmap,0xffffff).data, 'raw', 'BGRX')


def shot(w, name):
    if base:
        snapshot(w).save(base/(name+'.png'))


def click(w, x, y, button=1):
    w.warp_pointer(x,y)
    d.sync()
    d.xtest_fake_input(X.ButtonPress,button)
    d.xtest_fake_input(X.ButtonRelease,button)
    d.sync()


def windows(w):
    for child in w.query_tree().children:
        yield child
        yield from windows(child)


def popup():
    return next((w for w in root.query_tree().children if w.get_wm_name() == 'Audio tray popup'
                 and w.get_attributes().map_state == X.IsViewable), None)


def streams():
    return {i['index']:i for i in json.loads(pactl('-f','json','list','sink-inputs'))}


playback = []
try:
    audio = wait(lambda: next((w for w in root.query_tree().children if
                      'kohiko-audio' in (w.get_wm_class() or ()) and w.get_attributes().map_state == X.IsViewable), None),
                  'Audio main window missing')
    embed = d.intern_atom('_XEMBED_INFO')
    icon = wait(lambda: next((w for w in windows(root) if w.get_full_property(embed,Xatom.CARDINAL)
                              and w.get_attributes().map_state == X.IsViewable), None),
                'Audio tray icon missing')

    pactl('set-default-sink','existing_hw')
    pactl('set-sink-mute','existing_hw','0')
    pactl('set-sink-volume','existing_hw','62%')
    shot(icon, 'tray-audio-volume')
    click(icon, 8, 8, 3)
    card = wait(popup, 'quick Audio popup missing')
    time.sleep(.1)
    before = snapshot(card).tobytes()
    t = time.monotonic()
    pactl('set-sink-mute','existing_hw','1')
    wait(lambda: snapshot(card).tobytes() != before and popup().id == card.id,
         'Audio mute did not update in the open popup')
    print(f'Audio external mute command-to-popup {1000*(time.monotonic()-t):.2f} ms')
    shot(card,'audio-popup-muted')
    shot(icon, 'tray-audio-muted')
    before = snapshot(card).tobytes()
    pactl('set-sink-mute','existing_hw','0')
    pactl('set-sink-volume','existing_hw','42%')
    wait(lambda: snapshot(card).tobytes() != before and popup().id == card.id,
         'Audio external volume did not update the open popup')
    shot(card,'audio-popup')
    click(root,500,440)
    wait(lambda: popup() is None,'quick Audio popup did not dismiss')
    previous = set(streams())
    for name, icon_name in (('Atlas Player','kohiko-audio'), ('Studio Browser','kohiko-network')):
        properties = '{ application.name = "' + name + '" application.icon-name = "' + icon_name + '" }'
        playback.append(sp.Popen(['pw-play', '--raw', '--target=existing_hw', '-P', properties, '/dev/zero'],
                                  stdout=sp.DEVNULL, stderr=sp.DEVNULL))
    new = wait(lambda: [i for i in streams() if i not in previous] if len(set(streams()) - previous) == 2 else None,
               'private test streams did not appear')
    for stream_id in new: pactl('set-sink-input-volume', str(stream_id), '100%')
    time.sleep(.35)
    shot(audio,'audio-applications')
    assert len(new) == 2
    old = streams()
    # Output and empty input group precede the first and second playback rows.
    w = audio.get_geometry().width
    right = min(w-20, (w+900)//2)
    # An additional source can be advertised by the virtual server, so locate
    # the stream row by looking for a successful per-stream operation.
    for y in (336, 353, 365, 386, 394):
        click(audio, right-148, y)
        time.sleep(.1)
        now = streams()
        changed = [i for i in new if now[i]['volume'] != old[i]['volume']]
        if changed: break
    assert len(changed) == 1, 'moving one app slider must affect exactly one stream'
    unaffected = next(i for i in new if i not in changed)
    assert now[unaffected]['volume'] == old[unaffected]['volume']
    click(audio, right-31, y)
    wait(lambda: streams()[changed[0]]['mute'], 'application stream mute control')
    assert streams()[unaffected]['mute'] == old[unaffected]['mute']
    shot(audio,'audio-applications-adjusted')
    print('PASS: isolated application playback volume and live default-sink controls')
finally:
    for process in playback:
        if process.poll() is None:
            process.terminate()
            process.wait(5)
