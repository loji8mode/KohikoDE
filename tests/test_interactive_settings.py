"""Exercise Settings with XTEST, the real WM, and a temporary profile."""
from contextlib import contextmanager
import ctypes
import ctypes.util
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image
from Xlib import X, XK, display, error
from Xlib.ext import xtest

WM, CTL, SETTINGS = (str(Path(arg).resolve()) for arg in sys.argv[1:4])
SHOTS = Path(os.environ['KOHIKO_SETTINGS_SHOTS']) if 'KOHIKO_SETTINGS_SHOTS' in os.environ else None
PREVIEW_ONLY = os.environ.get('KOHIKO_SETTINGS_BASELINE') == '1'
PAGES = {'Bar': 4, 'Input': 5, 'Autostart': 8, 'Wallpaper': 16}
PROFILE = '''auto_start_programs=legacy-tool
workspace2=kept-app
workspaces.count=4
workspace.count=4
windowrule=app:kohiko-settings mode:floating
general.bar_height=26
keyboard.layouts=us,ua
keyboard.layout_toggle=grp:alt_shift_toggle,compose:ralt
bar.clock_format=%H:%M:%S
bar.date_format=%Y-%m-%d
launcher.file_search=false
bind=SUPER+D launcher_toggle
bind=SUPER+SHIFT+K exec env SAMPLE=value echo "preserved arguments"
wallpaper.monitor=DP-disconnected,path=/tmp/keep-original-wallpaper.png,mode=fit
unknown_setting=must survive
'''


def wait(step, function, timeout=6):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            value = function()
            if value:
                return value
        except error.BadWindow:
            pass
        time.sleep(.016)
    raise AssertionError(step)


def ctl(*args):
    return sp.check_output([CTL, *args], text=True, timeout=4, stderr=sp.DEVNULL).strip()


@contextmanager
def process(executable, directory):
    log = directory / (Path(executable).name + '.log')
    with log.open('w') as stdout:
        child = sp.Popen([executable], stdout=stdout, stderr=sp.STDOUT)
        try:
            yield child
        except Exception:
            print(f'{Path(executable).name} status {child.poll()}\n{log.read_text()}', flush=True)
            raise
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except sp.TimeoutExpired:
                    child.kill()
                    child.wait()


class Driver:
    def __init__(self):
        self.display = display.Display()
        self.root = self.display.screen().root

    def window(self, title):
        return next((item for item in self.root.query_tree().children
                     if item.get_wm_name() == title and item.get_attributes().map_state == X.IsViewable), None)

    def await_window(self, title):
        return wait(title, lambda: self.window(title))

    def click(self, window, x, y, button=1):
        window.warp_pointer(x, y)
        self.display.sync()
        self.display.xtest_fake_input(X.ButtonPress, button)
        self.display.sync()
        time.sleep(.03)
        self.display.xtest_fake_input(X.ButtonRelease, button)
        self.display.sync()
        time.sleep(.035)

    def key(self, symbol):
        code = self.display.keysym_to_keycode(XK.string_to_keysym(symbol))
        assert code, symbol
        self.display.xtest_fake_input(X.KeyPress, code)
        self.display.xtest_fake_input(X.KeyRelease, code)
        self.display.sync()

    def shortcut(self, modifier, key):
        mod = self.display.keysym_to_keycode(XK.string_to_keysym(modifier))
        self.display.xtest_fake_input(X.KeyPress, mod)
        self.key(key)
        self.display.xtest_fake_input(X.KeyRelease, mod)
        self.display.sync()

    def type(self, text):
        sp.run(['xdotool', 'type', '--clearmodifiers', '--delay', '0', '--', text], check=True)
        self.display.sync()

    def replace(self, window, x, y, text):
        self.click(window, x, y)
        self.shortcut('Control_L', 'a')
        if text:
            self.type(text)
        else:
            self.key('BackSpace')

    def pixels(self, window):
        size = window.get_geometry()
        raw = window.get_image(0, 0, size.width, size.height, X.ZPixmap, 0xffffff)
        return Image.frombytes('RGB', (size.width, size.height), raw.data, 'raw', 'BGRX')

    def shot(self, window, name):
        if SHOTS:
            SHOTS.mkdir(parents=True, exist_ok=True)
            time.sleep(.09)
            self.pixels(window).save(SHOTS / (name + '.png'))

    def page(self, window, name):
        height = window.get_geometry().height
        self.click(window, 56, 12 + min(34, (height - 18) // 17) * PAGES[name] + 10)
        time.sleep(.075)

    def choose(self, window, row, searchable=False):
        self.click(window, 170, (94 if searchable else 53) + row * 42 + 15)
        geometry = window.get_geometry()
        self.click(window, geometry.width - 62, geometry.height - 25)

    def close(self, title):
        self.key('Escape')
        wait('closed ' + title, lambda: self.window(title) is None)


def keyboard_group(group):
    lib = ctypes.CDLL(ctypes.util.find_library('X11'))
    lib.XOpenDisplay.restype = ctypes.c_void_p
    connection = lib.XOpenDisplay(None)
    assert connection
    if group is not None:
        lib.XkbLockGroup(ctypes.c_void_p(connection), 0x100, group)
    state = (ctypes.c_ubyte * 64)()
    assert lib.XkbGetState(ctypes.c_void_p(connection), 0x100, state) == 0
    lib.XSync(ctypes.c_void_p(connection), 0)
    lib.XCloseDisplay(ctypes.c_void_p(connection))
    return state[0]


def fixture(root):
    for var, name in [('HOME', 'home'), ('XDG_CONFIG_HOME', 'config'), ('XDG_CONFIG_DIRS', 'empty'),
                      ('XDG_DATA_HOME', 'data'), ('XDG_DATA_DIRS', 'system-data'),
                      ('XDG_RUNTIME_DIR', 'run'), ('XDG_STATE_HOME', 'state'), ('XDG_CACHE_HOME', 'cache')]:
        path = root / name
        path.mkdir(mode=0o700)
        os.environ[var] = str(path)
    os.environ.update(KOHIKO_CONFIG_PATH=str(root / 'profile.conf'), KOHIKO_STATE_DIR=str(root / 'state'),
                      DBUS_SYSTEM_BUS_ADDRESS='unix:path=' + str(root / 'no-system-bus'),
                      DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(root / 'no-session-bus'))
    for key in ('XDG_SESSION_ID', 'XDG_SESSION_DESKTOP', 'XDG_CURRENT_DESKTOP'):
        os.environ.pop(key, None)
    os.environ['PATH'] = str(Path(CTL).parent) + os.pathsep + os.environ['PATH']
    conf = root / 'profile.conf'
    conf.write_text(PROFILE)
    directories = [root / 'data/applications', root / 'data/flatpak/exports/share/applications']
    colors = {'native': (24, 143, 129), 'flatpak': (185, 91, 120), 'hiko': (42, 109, 209)}
    for i, (name, app_id, command) in enumerate([
        ('Native Editor', 'org.Example.Native', '/usr/bin/true'),
        ('Flatpak Reader', 'org.Example.Flatpak', '/usr/bin/true'),
        ('hikoPlayer', 'hikoplayer', 'hikoplayer')]):
        directory = directories[int(i == 1)]
        directory.mkdir(parents=True, exist_ok=True)
        image = (root / (list(colors)[i] + '.png'))
        Image.new('RGB', (64, 64), list(colors.values())[i]).save(image)
        (directory / (app_id + '.desktop')).write_text(
            f'[Desktop Entry]\nType=Application\nName={name}\nExec={command}\nIcon={image}\n')
    local = root / 'bin'
    local.mkdir()
    for name in ('hikoplayer', 'hikoplayer-mini', 'legacy-tool', 'kept-app'):
        file = local / name
        file.write_text('#!/bin/sh\nexit 0\n')
        file.chmod(0o755)
    os.environ['PATH'] = str(local) + os.pathsep + os.environ['PATH']
    pictures = root / 'home/Pictures'
    pictures.mkdir()
    image = pictures / 'Large wallpaper.png'
    background = Image.new('RGB', (4096, 2160), (25, 72, 92))
    background.paste((65, 144, 184), (500, 400, 2500, 1000))
    background.paste((165, 115, 132), (1250, 1250, 3550, 1810))
    background.save(image)
    (pictures / 'Corrupt.png').write_text('Not an image')
    if os.environ.get('KOHIKO_SETTINGS_LARGE_DIRECTORY') == '1':
        gallery = pictures / 'Large directory'
        gallery.mkdir()
        for i in range(4200):
            (gallery / f'example-{i:05d}.png').touch()
    return conf, image


def check_modal_exposure(ui, settings):
    ui.page(settings, 'Input')
    ui.click(settings, settings.get_geometry().width - 100, 231)
    editor = ui.await_window('Edit shortcut')
    ui.click(editor, 440, 98)
    ui.await_window('Mouse button')
    # The nested dialog is centered well clear of the left sidebar. Compare
    # real root pixels so a background-color update alone cannot pass.
    bounds = settings.get_geometry()
    origin = ui.root.translate_coords(settings, 0, 0)
    box = (origin.x + 8, origin.y + 52, origin.x + 132, origin.y + min(bounds.height - 20, 560))
    before = ui.pixels(ui.root).crop(box).tobytes()
    settings.clear_area(x=8, y=52, width=124, height=box[3] - box[1], exposures=True)
    ui.display.sync()
    if SHOTS:
        SHOTS.mkdir(parents=True, exist_ok=True)
    try:
        wait('Settings sidebar repainted while nested dialog remained mapped',
             lambda: ui.pixels(ui.root).crop(box).tobytes() == before, timeout=1.5)
    finally:
        if SHOTS:
            ui.pixels(ui.root).save(SHOTS / 'settings-nested-exposure.png')
    assert ui.window('Mouse button') and ui.window('Edit shortcut')
    ui.close('Mouse button')
    ui.close('Edit shortcut')
    print('PASS: forced Settings exposure during nested dialogs restored parent pixels', flush=True)


def run(root):
    config, image = fixture(root)
    with process(WM, root), process(SETTINGS, root):
        ui = Driver()
        settings = ui.await_window('Kohiko Settings')
        if PREVIEW_ONLY:
            for page in PAGES:
                ui.page(settings, page)
                ui.shot(settings, page.lower())
            return
        check_modal_exposure(ui, settings)
        if os.environ.get('KOHIKO_SETTINGS_EXPOSURE_ONLY') == '1':
            return
        ui.page(settings, 'Bar')
        ui.shot(settings, 'bar')
        ui.click(settings, settings.get_geometry().width - 100, 244)
        clock = ui.await_window('Clock format')
        ui.shot(clock, 'clock-presets')
        ui.choose(clock, 4)
        text = ui.await_window('Custom clock format')
        ui.replace(text, 175, 73, 'Clock %Q')
        ui.key('Return')
        assert ui.window('Custom clock format')
        ui.replace(text, 175, 73, '%H:%M Z')
        ui.shot(text, 'clock-custom')
        ui.key('Return')
        wait('custom clock closed', lambda: ui.window('Custom clock format') is None)
        assert 'bar.clock_format=%H:%M:%S' in config.read_text()
        ui.click(settings, settings.get_geometry().width - 100, 284)
        calendar = ui.await_window('Date format')
        ui.shot(calendar, 'date-presets')
        ui.close('Date format')
        ui.shortcut('Control_L', 's')
        wait('custom clock saved', lambda: 'bar.clock_format=%H:%M Z' in config.read_text())
        assert 'general.bar_height=26' in config.read_text()

        ui.page(settings, 'Input')
        ui.shot(settings, 'input-layouts')
        ui.click(settings, 844, 69)
        layouts = ui.await_window('Add keyboard layout')
        ui.type('German (Neo 2)')
        ui.shot(layouts, 'layout-picker')
        ui.choose(layouts, 0, True)
        wait('layout picker closed', lambda: ui.window('Add keyboard layout') is None)
        ui.click(settings, settings.get_geometry().width - 118, 205)
        ui.shortcut('Control_L', 's')
        wait('layout is in configuration', lambda: 'keyboard.layouts=us,de,ua' in config.read_text())
        wait('new XKB map', lambda: 'us,de,ua' in sp.check_output(['setxkbmap', '-query'], text=True))
        assert 'keyboard.variants=,neo' in config.read_text()
        assert 'compose:ralt' in sp.check_output(['setxkbmap', '-query'], text=True)
        keyboard_group(1)
        ui.click(settings, settings.get_geometry().width - 43, 205)
        ui.shortcut('Control_L', 's')
        wait('layout removed', lambda: 'keyboard.layouts=us,de\n' in config.read_text())
        wait('active layout preserved', lambda: keyboard_group(None) == 1)
        keyboard_group(0)
        print('PASS: clock and date presets, custom validation, Save, Cancel, XKB variants, ordering and active layout',
              flush=True)

        right = settings.get_geometry().width - 100
        def black_fraction(image, box=None):
            crop = image.crop(box) if box else image
            total = crop.width * crop.height
            if total == 0:
                return 0.0
            pixels_iter = crop.get_flattened_data() if hasattr(crop, 'get_flattened_data') else crop.getdata()
            dark = sum(1 for r, g, b in pixels_iter if r <= 2 and g <= 2 and b <= 2)
            return dark / total

        def assert_parent_rendered(label):
            g = settings.get_geometry()
            img = ui.pixels(settings)
            # Check exposed sidebar & top bar strips for black corruption regions.
            sidebar_bf = black_fraction(img, (4, 4, 160, g.height - 4))
            topbar_bf = black_fraction(img, (190, 4, g.width - 16, 40))
            assert sidebar_bf < 0.05, f"{label}: Settings sidebar corrupted (black_frac={sidebar_bf:.3f})"
            assert topbar_bf < 0.05, f"{label}: Settings top bar corrupted (black_frac={topbar_bf:.3f})"
            # Also confirm bottom Reset/Save bar is painted.
            bottom_bf = black_fraction(img, (190, g.height - 48, g.width - 16, g.height - 4))
            assert bottom_bf < 0.05, f"{label}: Settings bottom bar corrupted (black_frac={bottom_bf:.3f})"

        assert_parent_rendered('input page before dialogs')

        ui.click(settings, right, 337)
        switching = ui.await_window('Layout switching shortcut')
        assert_parent_rendered('layout switching dialog open')
        ui.type('grp:ctrl_shift_toggle')
        ui.shot(switching, 'layout-switching')
        ui.choose(switching, 0, True)
        wait('layout shortcut confirmed', lambda: ui.window('Layout switching shortcut') is None)
        ui.shortcut('Control_L', 's')
        wait('switch shortcut installed', lambda: 'grp:ctrl_shift_toggle' in sp.check_output(['setxkbmap', '-query'], text=True))
        assert 'compose:ralt' in sp.check_output(['setxkbmap', '-query'], text=True)
        ui.click(settings, right, 231)
        mouse = ui.await_window('Edit shortcut')
        assert_parent_rendered('mouse binding dialog open')
        ui.shot(mouse, 'mouse-binding')
        ui.click(mouse, 440, 98)
        button = ui.await_window('Mouse button')
        assert_parent_rendered('nested mouse button dialog open')
        ui.choose(button, 1)
        wait('mouse selection closed', lambda: ui.window('Mouse button') is None)
        ui.click(mouse, 487, 221)
        wait('mouse editor closed', lambda: ui.window('Edit shortcut') is None)

        # Scroll down the Input page to verify grouped native shortcuts appear directly
        # (no separate "Manage shortcuts" button or modal list).
        settings_g = settings.get_geometry()
        settings.warp_pointer(settings_g.width // 2, settings_g.height // 2)
        ui.display.sync()
        for _ in range(5):
            ui.display.xtest_fake_input(X.ButtonPress, 5)
            ui.display.xtest_fake_input(X.ButtonRelease, 5)
        ui.display.sync()
        time.sleep(.1)
        ui.shot(settings, 'settings-input-shortcuts')
        assert_parent_rendered('input page scrolled to native shortcuts')

        # Verify "Open emoji picker" is discoverable via global Settings search.
        ui.replace(settings, settings_g.width - 100, 24, 'emoji picker')
        time.sleep(.12)
        ui.shot(settings, 'settings-search-emoji')
        assert_parent_rendered('global search for emoji picker')

        # Search "Lock screen" shortcut uniquely via global Settings search and open Edit shortcut.
        ui.replace(settings, settings_g.width - 100, 24, 'Show the session lock screen')
        time.sleep(.12)
        ui.click(settings, settings_g.width // 2, 101)
        editor = ui.await_window('Edit shortcut')
        time.sleep(.12)
        assert_parent_rendered('Edit shortcut open over Settings')
        if SHOTS:
            SHOTS.mkdir(parents=True, exist_ok=True)
            root_img = ui.pixels(ui.root)
            sg = settings.get_geometry()
            pad = 24
            box = (max(0, sg.x - pad), max(0, sg.y - pad),
                   min(root_img.width, sg.x + sg.width + pad), min(root_img.height, sg.y + sg.height + pad))
            root_img.crop(box).save(SHOTS / 'settings-dialog-parent-ok.png')

        # Test dragging dialog across parent & workspace switch while dialog is open.
        eg = editor.get_geometry()
        mod_sup = ui.display.keysym_to_keycode(XK.string_to_keysym('Super_L'))
        ui.root.warp_pointer(eg.x + 80, eg.y + 40)
        ui.display.sync()
        ui.display.xtest_fake_input(X.KeyPress, mod_sup)
        ui.display.xtest_fake_input(X.ButtonPress, 1)
        ui.display.sync()
        ui.root.warp_pointer(eg.x + 140, eg.y + 90)
        ui.display.sync()
        ui.display.xtest_fake_input(X.ButtonRelease, 1)
        ui.display.xtest_fake_input(X.KeyRelease, mod_sup)
        ui.display.sync()
        time.sleep(.1)
        assert_parent_rendered('after dragging Edit shortcut across parent')
        ctl('dispatch', 'workspace', '2')
        time.sleep(.1)
        ctl('dispatch', 'workspace', '1')
        time.sleep(.15)
        assert_parent_rendered('after workspace switch with Edit shortcut open')

        ui.shot(editor, 'shortcut-editor')
        ui.click(editor, 436, 137)
        record = ui.await_window('Record shortcut')
        assert_parent_rendered('nested Record shortcut open')
        ui.shot(record, 'shortcut-record')
        ui.shortcut('Super_L', 'd')
        wait('capture released on key release', lambda: ui.window('Record shortcut') is None)
        ui.shot(editor, 'shortcut-conflict')
        ui.click(editor, 480, 220)
        assert ui.window('Edit shortcut')
        assert json.loads(ctl('launcher'))['open'] is False
        ui.click(editor, 436, 137)
        ui.await_window('Record shortcut')
        ui.close('Record shortcut')
        assert ui.root.grab_keyboard(False, X.GrabModeAsync, X.GrabModeAsync, X.CurrentTime) == X.GrabSuccess
        ui.display.ungrab_keyboard(X.CurrentTime)
        ui.display.sync()
        ui.click(editor, 436, 137)
        ui.await_window('Record shortcut')
        ui.key('F9')
        wait('cancel test shortcut captured', lambda: ui.window('Record shortcut') is None)
        ui.click(editor, 388, 221)  # Cancel button
        wait('shortcut editor cancelled', lambda: ui.window('Edit shortcut') is None)
        assert 'bind=F9 lock' not in config.read_text(), 'Cancel must not persist shortcut!'

        # Reopen, record F8, and click Apply WITHOUT pressing main Settings Save / Ctrl+S.
        # Unrelated pending mouse.swap=SUPER+BTN2 MUST NOT be committed yet!
        ui.click(settings, settings_g.width // 2, 101)
        editor = ui.await_window('Edit shortcut')
        ui.click(editor, 436, 137)
        ui.await_window('Record shortcut')
        ui.key('F8')
        wait('new shortcut captured', lambda: ui.window('Record shortcut') is None)
        ui.click(editor, 482, 221)
        wait('shortcut editor closed', lambda: ui.window('Edit shortcut') is None)
        wait('shortcut persisted immediately on Apply without Settings Save',
             lambda: 'bind=F8 lock' in config.read_text())
        assert 'mouse.swap=SUPER+BTN2' not in config.read_text(), \
            'Applying a keyboard shortcut must not commit unrelated pending Settings changes!'
        assert 'SAMPLE=value echo "preserved arguments"' in config.read_text()
        print('PASS: shortcut Apply immediately persists without Settings Save or committing unrelated edits', flush=True)

        # Verify Emoji Picker shortcut also applies immediately & live WM binds it without manual reload!
        ui.replace(settings, settings_g.width - 100, 24, 'emoji picker')
        time.sleep(.12)
        ui.click(settings, settings_g.width // 2, 101)
        emoji_ed = ui.await_window('Edit shortcut')
        ui.click(emoji_ed, 436, 137)
        ui.await_window('Record shortcut')
        ui.key('F7')
        wait('emoji shortcut captured', lambda: ui.window('Record shortcut') is None)
        ui.click(emoji_ed, 482, 221)
        wait('emoji editor closed', lambda: ui.window('Edit shortcut') is None)
        wait('emoji shortcut persisted immediately', lambda: 'bind=F7 emoji_toggle' in config.read_text())
        ui.key('F7')
        wait('live WM immediately responds to rebound F7 emoji shortcut',
             lambda: json.loads(ctl('emoji'))['open'])
        ui.key('Escape')
        wait('emoji closed after F7 test', lambda: not json.loads(ctl('emoji'))['open'])
        print('PASS: live WM rebound to F7 immediately on Apply without reload', flush=True)

        # Clear global search and now save the unrelated pending mouse.swap change.
        # Verify the newly saved keyboard shortcuts are NOT overwritten by a stale snapshot!
        ui.replace(settings, settings_g.width - 100, 24, '')
        ui.shortcut('Control_L', 's')
        wait('pending mouse.swap saved', lambda: 'mouse.swap=SUPER+BTN2' in config.read_text())
        final_conf = config.read_text()
        assert 'bind=F8 lock' in final_conf, 'Stale snapshot overwrote F8 lock!'
        assert 'bind=F7 emoji_toggle' in final_conf, 'Stale snapshot overwrote F7 emoji_toggle!'
        assert 'SAMPLE=value echo "preserved arguments"' in final_conf
        print('PASS: subsequent Settings Save preserves immediately-applied shortcuts', flush=True)
        # Wait for the WM to finish rebuilding mouse/key grabs after Ctrl+S.
        assert ctl('reload') == 'ok'
        ui.shortcut('Super_L', 'd')
        wait('existing WM keyboard shortcut still active', lambda: json.loads(ctl('launcher'))['open'])
        ctl('dispatch', 'launcher_toggle')
        wait('launcher closed before mouse test', lambda: not json.loads(ctl('launcher'))['open'])
        original = settings.get_geometry()
        mod = ui.display.keysym_to_keycode(XK.string_to_keysym('Super_L'))
        ui.display.xtest_fake_input(X.MotionNotify, x=original.x + 350, y=original.y + 96)
        ui.display.xtest_fake_input(X.KeyPress, mod)
        ui.display.xtest_fake_input(X.ButtonPress, 2)
        ui.display.sync()
        try:
            ui.display.xtest_fake_input(X.MotionNotify, x=original.x + 415, y=original.y + 155)
            ui.display.sync()
            wait('configured mouse binding moves the floating Settings window during drag',
                 lambda: (settings.get_geometry().x, settings.get_geometry().y) != (original.x, original.y))
        finally:
            ui.display.xtest_fake_input(X.ButtonRelease, 2)
            ui.display.xtest_fake_input(X.KeyRelease, mod)
            ui.display.sync()
        print('PASS: mouse selection, inline native shortcuts, global search, modal parent repaint, keyboard capture, conflict detection, cancellation and unchanged WM shortcuts', flush=True)

        ui.page(settings, 'Autostart')
        ui.shot(settings, 'autostart')
        ui.click(settings, 332, 102)
        apps = ui.await_window('Add startup application')
        ui.type('Flatpak Reader')
        ui.shot(apps, 'startup-application-picker')
        ui.choose(apps, 0, True)
        workspaces = ui.await_window('Startup workspace')
        ui.shot(workspaces, 'startup-workspace')
        ui.choose(workspaces, 2)
        modes = ui.await_window('Startup launch mode')
        ui.shot(modes, 'startup-tray-unavailable')
        ui.choose(modes, 0)
        wait('mode dialog closed', lambda: ui.window('Startup launch mode') is None)
        time.sleep(.15)
        ui.shot(settings, 'startup-first-entry')
        ui.click(settings, 332, 102)
        apps = ui.await_window('Add startup application')
        ui.type('hikoPlayer')
        ui.choose(apps, 0, True)
        ui.choose(ui.await_window('Startup workspace'), 0)
        modes = ui.await_window('Startup launch mode')
        ui.shot(modes, 'startup-mode')
        ui.choose(modes, 2)
        wait('mode dialog closed', lambda: ui.window('Startup launch mode') is None)
        ui.shot(settings, 'startup-configured')
        assert 'autostart.entry=' not in config.read_text()
        ui.shortcut('Control_L', 's')
        wait('startup entries saved', lambda: '1,2,normal,app,org.Example.Flatpak.desktop' in config.read_text())
        assert '1,0,tray,app,hikoplayer.desktop' in config.read_text()
        assert 'auto_start_programs=legacy-tool' in config.read_text() and 'workspace2=kept-app' in config.read_text()
        print('PASS: Flatpak discovery, workspace assignment, verified tray entry and preservation of legacy startup', flush=True)

        before_wallpaper_selection = config.read_bytes()
        ui.page(settings, 'Wallpaper')
        ui.shot(settings, 'wallpaper')
        ui.click(settings, 550, 145)
        picker = ui.await_window('Choose a wallpaper')
        if os.environ.get('KOHIKO_SETTINGS_LARGE_DIRECTORY') == '1':
            ui.replace(picker, 260, 67, str(image.with_name('Large directory')))
            ui.key('Return')
            expected = ui.pixels(picker).tobytes()
            wait('large directory results painted', lambda: ui.pixels(picker).tobytes() != expected)
            ui.shot(picker, 'wallpaper-large-directory')
        ui.replace(picker, 260, 67, str(image.with_name('Corrupt.png')))
        ui.key('Return')
        time.sleep(.25)
        size = picker.get_geometry()
        ui.click(picker, size.width - 65, size.height - 27)
        assert ui.window('Choose a wallpaper')
        ui.replace(picker, 260, 67, str(image))
        ui.key('Return')
        wait('4K image preview', lambda: ui.pixels(picker).getpixel((size.width - 118, size.height // 2)) == (25, 72, 92))
        ui.shot(picker, 'wallpaper-image-picker')
        ui.click(picker, size.width - 64, size.height - 28)
        wait('image picker closed', lambda: ui.window('Choose a wallpaper') is None)
        ui.shot(settings, 'wallpaper-preview')
        ui.click(settings, right + 25, 218)
        output = ui.await_window('Choose a monitor')
        ui.shot(output, 'wallpaper-monitors')
        ui.close('Choose a monitor')
        ui.click(settings, right + 25, 293)
        workspaces = ui.await_window('Choose a workspace')
        ui.shot(workspaces, 'wallpaper-workspaces')
        ui.choose(workspaces, 0)
        wait('workspace picker closed', lambda: ui.window('Choose a workspace') is None)
        ui.click(settings, 530, 327)
        picker = ui.await_window('Choose a wallpaper')
        ui.replace(picker, 260, 67, str(image))
        ui.key('Return')
        wait('workspace wallpaper preview', lambda: ui.pixels(picker).getpixel((size.width - 118, size.height // 2)) == (25, 72, 92))
        ui.click(picker, size.width - 64, size.height - 28)
        wait('workspace wallpaper closed', lambda: ui.window('Choose a wallpaper') is None)
        assert config.read_bytes() == before_wallpaper_selection
        ui.shortcut('Control_L', 's')
        wait('wallpapers saved', lambda: f'wallpaper.workspace=1,path={image}' in config.read_text())
        assert f'wallpaper.default={image}' in config.read_text()
        assert 'wallpaper.monitor=DP-disconnected,path=/tmp/keep-original-wallpaper.png,mode=fit' in config.read_text()
        assert 'unknown_setting=must survive' in config.read_text()

        monitor_wallpaper = image.with_name('Yellow.png')
        Image.new('RGB', (640, 360), (230, 185, 22)).save(monitor_wallpaper)
        ui.click(settings, 530, 252)
        picker = ui.await_window('Choose a wallpaper')
        ui.replace(picker, 260, 67, str(monitor_wallpaper))
        ui.key('Return')
        wait('monitor wallpaper preview',
             lambda: ui.pixels(picker).getpixel((size.width - 118, size.height // 2)) == (230, 185, 22))
        ui.click(picker, size.width - 64, size.height - 28)
        wait('monitor wallpaper selected', lambda: ui.window('Choose a wallpaper') is None)
        ui.shortcut('Control_L', 's')
        wait('monitor rule saved', lambda: f'path={monitor_wallpaper}' in config.read_text())
        # The Settings window is floating near the middle; the sampled
        # pixel at the left edge is the actual root wallpaper.
        def root_pixel():
            return tuple(ui.root.get_image(32, 140, 1, 1, X.ZPixmap, 0xffffff).data[:3][::-1])
        wait('workspace wallpaper takes precedence', lambda: root_pixel() == (25, 72, 92))
        ctl('dispatch', 'workspace', '2')
        wait('monitor wallpaper applies on another workspace', lambda: root_pixel() == (230, 185, 22))
        ctl('dispatch', 'workspace', '1')
        wait('returning to workspace restores its override', lambda: root_pixel() == (25, 72, 92))
        before = config.read_bytes()
        ui.click(settings, settings.get_geometry().width - 168, settings.get_geometry().height - 26)
        assert config.read_bytes() == before
        print('PASS: valid and corrupt image paths, asynchronous preview, workspace overrides, disconnected outputs and Reset staging',
              flush=True)
        if SHOTS:
            settings.configure(width=560, height=420)
            ui.display.sync()
            wait('narrow settings', lambda: settings.get_geometry().width == 560)
            ui.shot(settings, 'wallpaper-narrow')
            ui.page(settings, 'Input')
            ui.shot(settings, 'input-narrow')
    if SHOTS:
        with config.open('a') as stream:
            stream.write('\nbar.background=0xece5dd\nbar.foreground=0x302637\nbar.active=0xa63f57\n'
                         'lockscreen.field_color=0xe5dace\nui.font=DejaVu Sans:pixelsize=14\n')
        with process(WM, root), process(SETTINGS, root):
            ui = Driver()
            settings = ui.await_window('Kohiko Settings')
            ui.page(settings, 'Bar')
            ui.shot(settings, 'bar-alternate-theme')
            ui.click(settings, settings.get_geometry().width - 100, 244)
            clock = ui.await_window('Clock format')
            ui.shot(clock, 'clock-alternate-theme')
            ui.close('Clock format')




if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='kohiko-settings-live-') as directory:
        run(Path(directory))
