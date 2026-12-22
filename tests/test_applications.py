"""Exercise the built opener with a private XDG tree and recording desktop entries."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
opener = Path(sys.argv[1]).resolve()
settings = Path(sys.argv[2]).resolve()
sandbox = tempfile.TemporaryDirectory()
home = Path(sandbox.name)
data, config, system = home / 'data', home / 'config', home / 'system'
apps, system_apps = data / 'applications', system / 'applications'
flatpak = data / 'flatpak/exports/share/applications'
bin_dir = home / 'prefix/bin'
bridge = home / 'prefix/libexec/kohiko'
for path in [apps, system_apps, flatpak, config, bin_dir, bridge, home/'runtime', home/'empty']:
    path.mkdir(mode=0o700, parents=True)
(system / 'mime').symlink_to('/usr/share/mime')
(bin_dir / 'kohiko-open').symlink_to(opener)
shutil.copy(root / 'scripts/xdg-open', bridge)
shutil.copy(root / 'scripts/kohiko-session', bin_dir)
log = home / 'record'
env = dict(HOME=str(home), XDG_DATA_HOME=str(data), XDG_CONFIG_HOME=str(config),
           XDG_CONFIG_DIRS=str(home/'empty'), XDG_DATA_DIRS=str(system),
           XDG_CACHE_HOME=str(home/'cache'), XDG_RUNTIME_DIR=str(home/'runtime'),
           PATH=f'{bin_dir}:/usr/bin:/bin', XDG_CURRENT_DESKTOP='Kohiko', LANG='C.UTF-8',
           LANGUAGE='uk', DISPLAY=os.environ.get('DISPLAY', ''), LOG=str(log),
           DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(home/'no-bus'))
for key in ['XAUTHORITY', 'ASAN_OPTIONS', 'UBSAN_OPTIONS']:
    if key in os.environ:
        env[key] = os.environ[key]
count = 0


def check(condition, label):
    global count
    if not condition:
        raise AssertionError(label)
    count += 1
    print('PASS', label, flush=True)


def wait_for(condition):
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        if condition():
            return True
        time.sleep(.01)
    return False


def run(*args, fail=False, exe=opener):
    result = subprocess.run([exe, *args], cwd=home, env=env, capture_output=True,
                            text=True, timeout=12)
    assert (result.returncode != 0) == fail, (args, result.returncode, result.stderr, result.stdout)
    if fail:
        assert result.returncode in (1, 2) and result.stderr, result
    assert 'Sanitizer' not in result.stderr and 'runtime error:' not in result.stderr, result
    return result.stdout.strip()


def script(path, source):
    path.write_text(source)
    path.chmod(0o755)


def record():
    for _ in range(120):
        if log.exists() and log.stat().st_size:
            line = log.read_text()
            if line.endswith('\n'):
                log.unlink()
                return json.loads(line)
        time.sleep(.02)
    raise AssertionError('mock was not invoked')


script(bin_dir/'recorder', '''#!/usr/bin/python3
import json, os, sys
with open(os.environ['LOG'], 'a') as f:
    print(json.dumps(sys.argv[1:]), file=f)
''')
shutil.copy(bin_dir/'recorder', bin_dir/'flatpak')
icon = home / 'test.png'
icon.write_bytes(b'')
https, http = 'x-scheme-handler/https', 'x-scheme-handler/http'
types = [http, https, 'text/html', 'x-scheme-handler/demo', 'text/plain', 'image/png',
         'application/pdf', 'inode/directory', 'audio/mpeg', 'video/mp4', 'application/zip',
         'application/vnd.oasis.opendocument.text', 'x-scheme-handler/mailto']


def desktop(path, name, command, mime=types, extra=''):
    path.write_text(f'[Desktop Entry]\nType=Application\nName={name}\nExec={command}\n'
                    f'MimeType={";".join(mime)};\n{extra}')


native = 'org.test.Native.desktop'
other = 'org.test.Other.desktop'
flat = 'org.test.Flat.desktop'
desktop(apps/native, 'Native', 'recorder "two words" %U --after %% %c %i %k',
        extra=f'Name[uk]=Рідна\nIcon={icon}\nActions=New;\n\n[Desktop Action New]\n'
              'Name=New window\nExec=recorder --action\n')
desktop(system_apps/native, 'Overridden', 'recorder wrong %U')
desktop(system_apps/other, 'Other', 'recorder other %u')
desktop(flatpak/flat, 'Flat', 'flatpak run --branch=stable org.test.Flat @@u %U @@')
desktop(apps/'hidden.desktop', 'Disabled', 'recorder disabled %U', extra='Hidden=true\n')
desktop(apps/'broken.desktop', 'Missing', 'recorder bad %U', extra='TryExec=/no/such/program\n')
desktop(apps/'blocked.desktop', 'Blocked', 'recorder wrong %U', extra='NotShowIn=Kohiko;\n')
desktop(apps/'quiet.desktop', 'Quiet', 'recorder quiet %U', extra='NoDisplay=true\n')
desktop(apps/'loop.desktop', 'Recursive', 'xdg-open %u', ['x-scheme-handler/loop'])
config_file = config / 'mimeapps.list'
config_file.write_text('# keep me\n[Default Applications]\n' +
                       ''.join(f'{t}={native};\n' for t in types) +
                       f'x-scheme-handler/loop=loop.desktop;\napplication/x-keep=keep.desktop;\n'
                       '[Added Associations]\napplication/x-keep=second.desktop;\n')
(system_apps/'mimeapps.list').write_text(f'[Default Applications]\n{https}={other};\n')
original = config_file.read_bytes()
check(run('--default', https) == native and run('--default', http) == native, 'user browser precedence')
specific = config/'kohiko-mimeapps.list'
specific.write_text(f'[Default Applications]\n{https}={other};\n')
check(run('--default', https) == other, 'desktop-specific precedence')
run('--set', flat, https)
check(run('--default', https) == flat and config_file.read_bytes() == original, 'edit existing override only')
specific.unlink()
handlers = run('--list', 'https://example.test')
check(handlers.count(native) == 1 and 'Рідна' in handlers and str(icon) in handlers,
      'localized handler with resolved icon and unique desktop ID')
check(flat in handlers and other in handlers and 'wrong' not in handlers, 'custom locations and Flatpak')
check(all(x not in handlers for x in ['hidden.desktop', 'broken.desktop', 'blocked.desktop']),
      'hidden, disabled and unavailable apps excluded')
url = "https://example.test/тест a?x=1&y=$(touch BAD);'quoted'#fragment"
expected = url.replace(' ', '%20')
run(url)
check(record() == ['two words', expected, '--after', '%', 'Рідна', '--icon', str(icon), str(apps/native)],
      'Unicode URL, query, quotes, literal percent, icon, name, path and trailing arguments')
check(not (home/'BAD').exists(), 'no shell evaluation')
run('--with', flat, 'http://example.test/a%20b')
check(record() == ['run', '--branch=stable', 'org.test.Flat', '@@u', 'http://example.test/a%20b', '@@'],
      'Flatpak forwarding tokens and existing escapes')
run('--with', other, 'demo:one?x=1&y=2')
check(record() == ['other', 'demo:one?x=1&y=2'], 'one-time scheme selection')
check(config_file.read_bytes() == original, 'opening alone never writes defaults')
run('--action', native, 'New')
check(record() == ['--action'], 'desktop action')
run('--launch', native)
check(record()[:3] == ['two words', '--after', '%'], 'no-target launch retains trailing fields')
paths = [home/'файл with spaces.txt', home/"-$(touch BAD);'x'.txt"]
for path in paths:
    path.write_text('some plain text\n')
editor = 'org.test.Editor.desktop'
desktop(apps/editor, 'Editor', 'recorder %F', ['text/plain'])
prior = config_file.read_bytes()
run('--with', editor, '--', paths[0])
check(record() == [str(paths[0])] and config_file.read_bytes() == prior,
      'Just Once opens a local file without changing associations')
run('--with', 'Missing.desktop', '--remember', '--', paths[0], fail=True)
check(not log.exists() and config_file.read_bytes() == prior,
      'unavailable choice neither opens nor changes preferences')
run('--with', editor, '--remember', '--', paths[0].as_uri(), paths[1])
check(record() == list(map(str, paths)), 'multiple absolute paths and file URI passed literally')
check(run('--default', 'text/plain') == editor and not (home/'BAD').exists(), 'remembered choice and literal filenames')
run('--', paths[1])
check(record() == [str(paths[1])] and b'application/x-keep=keep.desktop;' in config_file.read_bytes(),
      'Always persists across opener processes and preserves unrelated defaults')
run('--set', other, https, http)
check(run('--default', https) == other and run('--default', http) == other, 'set both browser schemes')
check(all(s in config_file.read_text() for s in ['# keep me', 'application/x-keep=keep.desktop;',
      'application/x-keep=second.desktop;']), 'comments and unrelated associations preserved')
check(run('query', 'default', https, exe='xdg-mime') == other, 'xdg-mime sees saved browser')
run(home)
check(str(home) in record()[1], 'directory handler')
for name, mime in [('image.png', 'image/png'), ('sound.mp3', 'audio/mpeg'), ('video.mp4', 'video/mp4'),
                   ('document.pdf', 'application/pdf'), ('office.odt', 'application/vnd.oasis.opendocument.text'),
                   ('archive.zip', 'application/zip')]:
    path = home/name
    path.write_bytes(b'\0\1\2\3')
    check(native in run('--list', path), 'handler for ' + mime)
    run(path)
    check(name in record()[1], 'open ' + name)
run('--set', editor, https, fail=True)
run('--with', editor, url, fail=True)
run(home/'absent', fail=True)
run('unregistered:missing', fail=True)
run('loop:hello', fail=True)
run('https://', fail=True)
run('--action', native, 'Unknown', fail=True)
check(not log.exists(), 'invalid, missing, recursive and incompatible targets fail closed')
extra = apps/'installed.desktop'
desktop(extra, 'Installed', 'recorder %U')
check(extra.name in run('--list', url), 'application installation')
desktop(extra, 'Updated', 'recorder %U')
check('Updated' in run('--list', url), 'in-place update')
extra.unlink()
check(extra.name not in run('--list', url), 'application removal')

# Use the actual session wrapper in a private prefix. All changes to the
# activation environment go to this recorder, never the user bus.
script(bin_dir/'dbus-update-activation-environment',
       '#!/bin/sh\nprintf "%s\\n" "$@" > "$HOME/import"\n')
script(bin_dir/'mock-wm', '''#!/bin/sh
env > "$HOME/session"
command -v xdg-open > "$HOME/which"
xdg-open 'https://example.test/from app?q=42&next=1'
''')
env.update(KOHIKO_BIN=str(bin_dir/'mock-wm'), XDG_SESSION_DESKTOP='MyDesktop')
run(exe=bin_dir/'kohiko-session')
check(record() == ['other', 'https://example.test/from%20app?q=42&next=1'], 'external xdg-open dispatch')
session = (home/'session').read_text()
check('XDG_SESSION_DESKTOP=MyDesktop' in session and 'XDG_SESSION_TYPE=x11' in session and
      str(flatpak.parent) in session and str(system) in session, 'session defaults and overrides')
imports = (home/'import').read_text().splitlines()
check(all(x in imports for x in ['--systemd', 'DISPLAY', 'XAUTHORITY', 'PATH', 'XDG_DATA_DIRS',
                                 'XDG_CURRENT_DESKTOP']) and 'LOG' not in imports, 'activation allowlist')
check(not (home/'BAD').exists(), 'no command injection')

# Test the real Settings sidebar, an expanded list and staged Save.
before = config_file.read_bytes()
process = subprocess.Popen([settings], cwd=home, env=env)
try:
    window = run('search', '--sync', '--onlyvisible', '--class', 'kohiko-settings', exe='xdotool').splitlines()[0]

    def click(x, y):
        run('mousemove', '--window', window, str(x), str(y), 'click', '1', exe='xdotool')

    click(78, 61)
    click(540, 104)
    click(420, 144)  # first localized entry sorted by name, Flat
    check(config_file.read_bytes() == before, 'Settings stages changes until Save')
    click(864, 652)
    for _ in range(60):
        if config_file.read_bytes() != before:
            break
        time.sleep(.05)
    check(run('--default', https) == flat and run('--default', http) == other,
          'Settings applies chosen browser to one scheme only')
    check('application/x-keep=keep.desktop;' in config_file.read_text(), 'Settings preserves unrelated defaults')
finally:
    process.terminate()
    process.wait(timeout=4)

# Public UI flows. Each service, MIME file and X selection belongs to this fixture.
def desktop_window(name):
    return run('search', '--sync', '--onlyvisible', '--class', name, exe='xdotool').splitlines()[0]

def keys(*names):
    run('windowfocus', window, 'key', '--delay', '25', *names, exe='xdotool')

def snap(name):
    if not os.getenv('KOHIKO_TEST_SHOTS'):
        return
    from Xlib import display
    from PIL import Image
    time.sleep(.15)
    d = display.Display()
    win = d.create_resource_object('window', int(window))
    g = win.get_geometry()
    raw = win.get_image(0, 0, g.width, g.height, 2, 0xffffffff)
    Image.frombytes('RGB', (g.width,g.height), raw.data, 'raw','BGRX').save(Path(os.environ['KOHIKO_TEST_SHOTS'])/(name+'.png'))
    d.close()

def ask(action):
    global window
    with subprocess.Popen([opener, '--ask', '--', 'choose:notes'], cwd=home, env=env) as proc:
        try:
            window = desktop_window('kohiko-open-with')
            # Discovery is asynchronous. Wait for the selection stripe on
            # the first compatible row before sending selection or activation.
            from Xlib import display
            screen = display.Display()
            try:
                chooser = screen.create_resource_object('window', int(window))
                end = time.monotonic()+5
                while time.monotonic()<end:
                    stripe = chooser.get_image(15, 70, 8, 1, 2, 0xffffffff).data
                    if stripe[:3]!=stripe[-4:-1]:
                        break
                    time.sleep(.01)
                else:
                    raise AssertionError('Open With did not populate')
            finally:
                screen.close()
            keys('Home','Down')
            if action=='always':
                snap('open-with')
                click(305,295)
            else:
                keys(action)
            assert proc.wait(5)==0
        finally:
            if proc.poll() is None:
                proc.terminate()

scheme='x-scheme-handler/choose'
for name in ['Atlas','Birch','Cedar']:
    color=['#91bafb','#a6e3a1','#fab387'][['Atlas','Birch','Cedar'].index(name)]
    art=home/(name+'.svg')
    art.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" rx="7" fill="{color}"/><path d="M7 9H25 M7 16H22 M7 23H16" stroke="#1e1e2e" stroke-width="3"/></svg>')
    desktop(apps/(name+'.desktop'),name,'recorder '+name+' %u',[scheme],f'Icon={art}\n')
run('--set','Atlas.desktop',scheme)
prior=config_file.read_bytes()
ask('Escape')
check(not log.exists() and config_file.read_bytes()==prior,'Open With Cancel')
ask('Return')
check(record()==['Birch','choose:notes'] and config_file.read_bytes()==prior,'Just Once keeps original association')
ask('always')
check(record()==['Birch','choose:notes'] and run('--default',scheme)=='Birch.desktop','Always persists for new process')
check('application/x-keep=keep.desktop;' in config_file.read_text(),'Open With preserves unrelated preferences')
conf=home/'.config/kohiko/kohiko.conf'
conf.parent.mkdir(parents=True,exist_ok=True)
conf.write_text('# keep\ncustom.demo=retain\ngeneral.border_color_active=0x89b4fa\n')
script(bin_dir/'kohikoctl','#!/bin/sh\necho "$@" >> "$HOME/request"\n')
cache=home/'cache/kohiko/files-v1'
cache.mkdir(mode=0o700,parents=True,exist_ok=True)
(cache/'status').write_text('Ready  ·  20000 entries  ·  1 location')
with subprocess.Popen([settings],cwd=home,env=env) as proc:
    try:
        window=desktop_window('kohiko-settings')
        main_window=window
        click(818,140)
        keys('ctrl+s')
        check('general.window_management_mode=Adaptive' in conf.read_text(),'Adaptive radio selection')
        click(388,140)
        keys('ctrl+s')
        check('general.window_management_mode=Rules' in conf.read_text(),'Rules radio selection')
        click(55,98)
        snap('appearance')
        click(652,325)
        window=desktop_window('kohiko-color')
        snap('color-picker')
        click(280,85)
        click(116,105)
        keys('Escape')
        window=main_window
        keys('ctrl+s')
        check('general.border_color_active=0x89b4fa' in conf.read_text(),'Color cancel restores original')
        click(652,325)
        window=desktop_window('kohiko-color')
        click(350,169)
        keys('ctrl+a','x','Return')
        check(desktop_window('kohiko-color')==window,'Invalid HEX rejected')
        keys('ctrl+a','a','a','b','b','c','c')
        click(70,255)
        keys('ctrl+a','1','7','Return')
        window=main_window
        keys('ctrl+s')
        check('general.border_color_active=0x11bbcc' in conf.read_text(),'HEX and RGB editors stay synchronized')
        click(55,132)
        snap('search-settings')
        click(410,317)  # reveal advanced search controls
        click(790,401)
        keys('ctrl+a','slash','t','m','p','slash','d','e','m','o')
        click(860,75)
        request_log = home/'request'
        check(wait_for(lambda: request_log.exists() and
                       request_log.read_text().splitlines()[-1:] == ['reloadsearch'] and
                       'launcher.file_search=false' in conf.read_text() and
                       'launcher.search_directories=' not in conf.read_text()),
              'Immediate toggle saves only the switch')
        snap('search-disabled')
        click(840,108)
        check('reloadlauncher' not in (home/'request').read_text(),'Rebuild inactive while paused')
        click(300,75)
        check(wait_for(lambda: 'launcher.file_search=true' in conf.read_text()),
              'Label restores file search immediately')
        keys('ctrl+s')
        check(wait_for(lambda: 'launcher.search_directories=/tmp/demo\n' in conf.read_text()),
              'Toggle retains staged directory edits')
        click(840,108)
        check(wait_for(lambda: 'reloadlauncher' in request_log.read_text()), 'Explicit index rebuild')
        click(790,450)
        from Xlib import X, display
        observer = display.Display()
        target = observer.create_resource_object('window', int(window))
        paste_property = observer.intern_atom('KOHIKO_EDIT')
        target.change_attributes(event_mask=X.PropertyChangeMask)
        observer.sync()

        def paste():
            while observer.pending_events():
                observer.next_event()
            keys('ctrl+v')
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                while observer.pending_events():
                    event = observer.next_event()
                    if (event.type == X.PropertyNotify and event.atom == paste_property
                            and event.state == X.PropertyDelete):
                        return
                time.sleep(.01)
            raise AssertionError('Settings did not consume the X11 clipboard transfer')

        def saved_path(value):
            expected = f'launcher.search_directories={value}\n'
            return wait_for(lambda: expected in conf.read_text())

        try:
            keys('ctrl+a','slash','t','m','p','slash','a','b','c','ctrl+a','ctrl+c','End')
            paste()
            keys('ctrl+z','ctrl+shift+z','ctrl+z','Home','shift+Right','ctrl+x')
            paste()
            keys('ctrl+s')
            check(saved_path('/tmp/abc'), 'Edit, select, undo, redo, cut, paste and save')
            if shutil.which('xclip'):
                clip_atom = observer.intern_atom('CLIPBOARD')
                original = observer.get_selection_owner(clip_atom)
                clip=subprocess.Popen(['xclip','-selection','clipboard','-quiet','-loops','1'],env=env,
                                      stdin=subprocess.PIPE,stderr=subprocess.DEVNULL)
                try:
                    clip.stdin.write('/tmp/Київ'.encode())
                    clip.stdin.close()
                    deadline = time.monotonic() + 4
                    while time.monotonic() < deadline:
                        owner = observer.get_selection_owner(clip_atom)
                        if owner and owner != original:
                            break
                        time.sleep(.01)
                    else:
                        raise AssertionError('xclip did not acquire the clipboard')
                    keys('ctrl+a')
                    paste()
                    clip.wait(3)
                    keys('End','BackSpace','ctrl+s')
                    check(saved_path('/tmp/Киї'),'UTF-8 clipboard and codepoint deletion')
                finally:
                    if clip.poll() is None:
                        clip.terminate()
                        clip.wait(3)
        finally:
            observer.close()
        click(300,208)
        keys('ctrl+s')
        check('launcher.disabled_volumes='+str(home) in conf.read_text() and 'custom.demo=retain' in conf.read_text(),
              'Volume choice persisted and unknown keys preserved')
        chosen=home/'Projects'
        chosen.mkdir()
        (chosen/'Reference').mkdir()
        (chosen/'Assets').mkdir()
        click(840,165)
        window=desktop_window('kohiko-folder-picker')
        click(215,66)
        keys('ctrl+a')
        run('type','--',str(chosen),exe='xdotool')
        keys('Return')
        time.sleep(.45)
        snap('folder-picker')
        click(546,398)
        window=main_window
        keys('ctrl+s')
        check(str(chosen) in conf.read_text(),'Native folder chooser adds a search location')
        click(867,306)
        keys('ctrl+s')
        check(str(chosen) not in conf.read_text(),'Remove action deletes only the chosen custom location')
    finally:
        proc.terminate()
        proc.wait(5)

desktop(apps/'org.test.Service.desktop', 'D-Bus service', 'recorder fallback %U', ['x-scheme-handler/demo'],
        'DBusActivatable=true\nActions=New;\n[Desktop Action New]\nName=New\nExec=recorder fallback\n')
run('--set', 'org.test.Service.desktop', 'x-scheme-handler/demo')
run('--', sys.executable, root/'tests/live/application_bus.py', opener, exe='dbus-run-session')
check(not log.exists(), 'D-Bus Activate, Open and ActivateAction reach running application once')
run('demo:fallback')
check(record() == ['fallback', 'demo:fallback'], 'D-Bus unavailable falls back to native Exec')

desktop(apps/'unsafe.desktop', 'Unsafe', 'sh -c %u', ['x-scheme-handler/unsafe'])
desktop(apps/'indirect.desktop', 'Loop', 'env xdg-open %u', ['x-scheme-handler/indirect'])
for scheme in ['unsafe', 'indirect']:
    run('--set', scheme + '.desktop', 'x-scheme-handler/' + scheme, fail=True)
check(not log.exists(), 'interpreter and indirect opener rejected')
# A desktop file is never a shell program, including during autostart.
auto = config / 'autostart'
auto.mkdir()
desktop(auto/'start.desktop', 'Startup', 'recorder start ; touch BAD %c')
run('--autostart', 'start.desktop')
check(record() == ['start', ';', 'touch', 'BAD', 'Startup'] and not (home/'BAD').exists(),
      'autostart content is literal argv')
desktop(apps/'invalid.desktop', 'Bad field', 'recorder %Z %u')
run('--launch', 'invalid.desktop', fail=True)
check(not log.exists(), 'unknown Exec field code rejected')
config_file.write_text('corrupted association file\n')
run('--set', native, https, fail=True)
check(config_file.read_text() == 'corrupted association file\n', 'refuse malformed preferences without overwrite')
print(count, 'application integration checks passed')
