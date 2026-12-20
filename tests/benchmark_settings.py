"""Measure native Settings frames on an isolated Xvfb server."""
from pathlib import Path
import json
import os
import tempfile
import time

from Xlib import X, error
from test_interactive_settings import Driver, WM, SETTINGS, fixture, process


def responsive(label, predicate):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        try:
            state = predicate()
            if state:
                return state
        except error.BadWindow:
            pass
        time.sleep(.001)
    raise RuntimeError(label)


def rss(pid):
    for line in Path(f'/proc/{pid}/status').read_text().splitlines():
        if line.startswith('VmRSS:'):
            return int(line.split()[1]) / 1024
    raise RuntimeError('No VmRSS counter')


def cpu_ticks(pid):
    fields = Path(f'/proc/{pid}/stat').read_text().split(') ', 1)[1].split()
    return int(fields[11]) + int(fields[12])


def measure(root):
    _, image = fixture(root)
    ui = Driver()
    stats = {}
    clock = time.perf_counter

    def pixels(window, x, y, w, h):
        return window.get_image(x, y, w, h, X.ZPixmap, 0xffffff).data

    def painted(title):
        window = ui.window(title)
        if window:
            data = pixels(window, 16, 10, 225, 60)
            if len(set(data)) > 12:
                return window

    def click(window, x, y):
        window.warp_pointer(x, y)
        ui.display.sync()
        ui.display.xtest_fake_input(X.ButtonPress, 1)
        ui.display.xtest_fake_input(X.ButtonRelease, 1)
        ui.display.flush()

    def frame(label, title, interaction):
        started = clock()
        interaction()
        window = responsive(label, lambda: painted(title))
        stats[label] = (clock() - started) * 1000
        return window

    def search(window, label, key):
        responsive('search dialog has X input focus', lambda: ui.display.get_input_focus().focus == window)
        before = pixels(window, 26, 100, 310, 260)
        started = clock()
        ui.key(key)
        responsive(label, lambda: pixels(window, 26, 100, 310, 260) != before)
        stats[label] = (clock() - started) * 1000

    with process(WM, root) as wm:
        responsive('WM ready', lambda: ui.root.get_full_property(
            ui.display.intern_atom('_NET_SUPPORTING_WM_CHECK'), 0))
        time.sleep(.4)
        idle_start = clock()
        before = cpu_ticks(wm.pid)
        time.sleep(2)
        stats['wm_idle_cpu_percent'] = (cpu_ticks(wm.pid) - before) * 100 / (
            os.sysconf('SC_CLK_TCK') * (clock() - idle_start))
        stats['wm_idle_rss_mib'] = rss(wm.pid)
        start = clock()
        with process(SETTINGS, root) as app:
            settings = responsive('first Settings frame', lambda: painted('Kohiko Settings'))
            stats['settings_start_ms'] = (clock() - start) * 1000
            stats['initial_rss_mib'] = rss(app.pid)
            old_pixels = pixels(settings, 205, 10, 235, 56)
            start = clock()
            click(settings, 52, 199)
            responsive('Input frame', lambda: pixels(settings, 205, 10, 235, 56) != old_pixels)
            stats['input_ms'] = (clock() - start) * 1000
            if os.environ.get('KOHIKO_SETTINGS_BASELINE') != '1':
                layout = frame('xkb_open_ms', 'Add keyboard layout', lambda: click(settings, 846, 69))
                search(layout, 'xkb_search_ms', 'z')
                ui.close('Add keyboard layout')
                editor = frame('binding_open_ms', 'Keyboard shortcuts', lambda: click(settings, 356, 402))
                search(editor, 'binding_search_ms', 'z')
                ui.close('Keyboard shortcuts')
                ui.page(settings, 'Autostart')
                apps = frame('app_picker_open_ms', 'Add startup application', lambda: click(settings, 331, 102))
                responsive('application catalog', lambda: len(set(pixels(apps, 23, 94, 12, 33))) > 15)
                search(apps, 'app_picker_search_ms', 'f')
                ui.close('Add startup application')
                ui.page(settings, 'Wallpaper')
                picker = frame('wallpaper_picker_open_ms', 'Choose a wallpaper', lambda: click(settings, 550, 145))
                ui.replace(picker, 260, 67, str(image))
                size = picker.get_geometry()
                started = clock()
                ui.key('Return')
                responsive('4K image preview', lambda: pixels(picker, size.width - 118, size.height // 2, 1, 1)[:3] == bytes((92, 72, 25)))
                stats['preview_4k_ms'] = (clock() - started) * 1000
                ui.close('Choose a wallpaper')
            stats['sample_rss_mib'] = rss(app.pid)
    ui.display.close()
    print(json.dumps({key: round(value, 3) for key, value in stats.items()}), flush=True)


if __name__ == '__main__':
    assert os.environ.get('KOHIKO_TEST_XVFB') == '1'
    original = os.environ.copy()
    for _ in range(int(os.environ.get("KOHIKO_SETTINGS_BENCH_TRIALS", "7"))):
        os.environ.update(original)
        with tempfile.TemporaryDirectory(prefix='kohiko-settings-bench-') as directory:
            measure(Path(directory))
