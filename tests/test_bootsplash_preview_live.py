"""Verify Settings -> Startup -> Boot Splash and unprivileged animated preview."""
from contextlib import closing
import os
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

from PIL import Image
from Xlib import X, XK, display, error

WM, CTL, SETTINGS = (str(Path(a).resolve()) for a in sys.argv[1:4])
SHOTS = Path(os.environ['KOHIKO_BOOTSPLASH_SHOTS']) if os.environ.get('KOHIKO_BOOTSPLASH_SHOTS') else None


def wait(label, fn, timeout=7):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            v = fn()
            if v:
                return v
        except error.BadWindow:
            pass
        time.sleep(0.02)
    raise AssertionError(label)


with tempfile.TemporaryDirectory(prefix='kohiko-bootsplash-live-') as tmp:
    folder = Path(tmp)
    env = os.environ.copy()
    for k in ('HOME', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR'):
        p = folder / k
        p.mkdir(mode=0o700)
        env[k] = str(p)
    env['XDG_CONFIG_DIRS'] = ''
    env['KOHIKO_NO_AUTO_VOLUMES'] = '1'
    cfg = folder / 'kohiko.conf'
    cfg.write_text('general.window_management_mode=Rules\nkeyboard.layouts=\n'
                   'launcher.file_search=false\nauto_start_programs=\n'
                   'windowrule=app:kohiko-settings mode:floating\n'
                   'bootsplash.enabled=false\nbootsplash.theme=kohiko\n')
    env['KOHIKO_CONFIG_PATH'] = str(cfg)
    shot_dir = SHOTS if SHOTS else (folder / 'shots')
    shot_dir.mkdir(parents=True, exist_ok=True)
    env['KOHIKO_BOOTSPLASH_PREVIEW_SHOT_DIR'] = str(shot_dir)

    with closing(display.Display()) as d:
        root = d.screen().root
        wm_log = (folder / 'wm.log').open('w+')
        wm_proc = sp.Popen([WM], env=env, stdout=wm_log, stderr=sp.STDOUT)
        settings_proc = None
        try:
            wait('wm ready', lambda: '[INFO] ready' in (folder / 'wm.log').read_text())
            settings_proc = sp.Popen([SETTINGS], env=env, stdout=sp.DEVNULL, stderr=sp.DEVNULL)

            def find_win(substr):
                for w in root.query_tree().children:
                    name = w.get_wm_name() or ''
                    if substr in name and w.get_attributes().map_state == X.IsViewable:
                        return w
                return None

            settings = wait('settings window', lambda: find_win('Kohiko Settings'))
            # Click sidebar index 8 ("Startup")
            row_h = min(34, (settings.get_geometry().height - 18) // 17)
            settings.warp_pointer(64, 12 + 8 * row_h + row_h // 2)
            d.sync()
            d.xtest_fake_input(X.ButtonPress, 1)
            d.xtest_fake_input(X.ButtonRelease, 1)
            d.sync()
            time.sleep(0.25)

            if SHOTS:
                g = settings.get_geometry()
                img = settings.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffff)
                Image.frombytes('RGB', (g.width, g.height), img.data, 'raw', 'BGRX').save(
                    SHOTS / 'settings-startup-bootsplash.png')

            # Click directly on the "Live preview" button inside Boot Splash section.
            # On 920x680 Settings (auto_start_programs empty), row center is (560, 448).
            settings.warp_pointer(560, 448)
            d.sync()
            d.xtest_fake_input(X.ButtonPress, 1)
            d.xtest_fake_input(X.ButtonRelease, 1)
            d.sync()
            preview = wait('Boot Splash Live preview window did not open',
                           lambda: find_win('Boot Splash Preview'))
            time.sleep(0.2)
            # Confirm animation frames were generated and actually differ (ambient + BSP tiles)
            f1 = shot_dir / 'bootsplash-preview-frame1.png'
            f2 = shot_dir / 'bootsplash-preview-frame2.png'
            wait('preview frames written', lambda: f1.exists() and f2.exists())
            assert f1.read_bytes() != f2.read_bytes(), 'preview frames did not animate'

            # Escape closes preview cleanly
            esc = d.keysym_to_keycode(XK.string_to_keysym('Escape'))
            d.xtest_fake_input(X.KeyPress, esc)
            d.xtest_fake_input(X.KeyRelease, esc)
            d.sync()
            wait('preview closed on Escape', lambda: find_win('Boot Splash Preview') is None)
            print('PASS: BootSplashPreviewLive rendered Startup->Boot Splash, animated preview, and closed on Escape')
        finally:
            if settings_proc and settings_proc.poll() is None:
                settings_proc.terminate()
                settings_proc.wait(timeout=5)
            wm_proc.terminate()
            wm_proc.wait(timeout=5)
            wm_log.close()
