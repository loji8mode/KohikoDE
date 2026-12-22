"""KOHIKO_TEST_XVFB=1 on disposable display. OLD_WM NEW_WM STORAGE_PARENT [COUNT] [BLOCK_DEVICE]."""
from benchmark_launcher import key, ipc, wait, now
from pathlib import Path
import json, os, subprocess, sys, tempfile, time

def measure(wm, kind, home, root, block):
    def folder(name):
        p = root/name
        p.mkdir(exist_ok=True)
        return str(p)
    env = dict(os.environ, HOME=str(home), XDG_DATA_DIRS=folder('external'),
               XDG_DATA_HOME=folder('data'), XDG_CONFIG_HOME=folder('config'),
               XDG_CACHE_HOME=folder('cache'), XDG_RUNTIME_DIR=folder('run'),
               XDG_STATE_HOME=folder('state'), XDG_CONFIG_DIRS=folder('etc'), KOHIKO_NO_AUTO_VOLUMES='1')
    def sectors():
        return int((Path('/sys/block')/block/'stat').read_text().split()[2]) if block else 0
    def cpu():
        return sum(map(int,(proc/'stat').read_text().split()[13:15]))/os.sysconf('SC_CLK_TCK')
    def io():
        return int((proc/'io').read_text().split('read_bytes: ')[1].split()[0])
    def rss():
        return int((proc/'status').read_text().split('VmRSS:')[1].split()[0])
    def type_query(query):
        t=now()
        for letter in query:
            key(letter)
        wait(lambda: (lambda x: x['query']==query and not x.get('file_pending'))(ipc()), 10)
        return round((now()-t)*1000,3)
    def clear():
        for _ in ipc()['query']:
            key('BackSpace')
        wait(lambda:not ipc()['query'])
    cache = root/'cache/kohiko/files-v1'
    status = cache/'status'
    if status.exists():
        status.unlink()
    indexed_baseline = os.environ.get('KOHIKO_COMPARE_INDEXED') == '1'
    has_index = kind != 'old' or indexed_baseline
    log=root/'log'
    result=dict(kind=kind)
    start=now()
    with log.open('w') as out, subprocess.Popen([wm],env=env,stdout=out,stderr=out) as p:
        try:
            proc=Path(f'/proc/{p.pid}')
            wait(lambda:'[INFO] ready' in log.read_text())
            ipc('dispatch launcher_toggle')
            wait(lambda:ipc()['open'])
            type_query('needle')
            wait(lambda:ipc()['selected_label'].startswith('needle'),60)
            result['first_result_ms']=round((now()-start)*1000,2)
            if has_index:
                wait(lambda:status.exists() and status.read_text().startswith('Ready'),60)
                assert ipc()['width']==508 and ipc()['height']==300
            result['initial_ms']=round((now()-start)*1000,2)
            result['initial_cpu_s']=cpu()
            result['rss_KiB']=rss()
            clear()
            time.sleep(.25)
            result['cold_ms']=type_query('unique')
            assert ipc()['selected_label'].startswith('unique')
            clear()
            start_io, start_sector=io(), sectors()
            result['warm_ms']=[]
            for i in range(16):
                result['warm_ms'].append(type_query('needle' if i%2 else 'unique'))
                clear()
            result['read_bytes']=io()-start_io
            result['device_read_sectors']=sectors()-start_sector
            if has_index:
                type_query('created')
                start=now()
                (home/'set00'/'created.pdf').touch()
                wait(lambda:ipc()['files']==1)
                result['increment_ms']=round((now()-start)*1000,2)
                (home/'set00'/'created.pdf').unlink()
                wait(lambda:ipc()['files']==0)
                result['db_live_bytes']=sum(f.stat().st_size for f in cache.iterdir())
            ipc('dispatch launcher_toggle')
            wait(lambda:not ipc()['open'])
            idle=cpu()
            time.sleep(2)
            result['idle_cpu_s']=round(cpu()-idle,3)
            ipc('dispatch quit')
            assert p.wait(10)==0
            result['db_rest_bytes']=sum(f.stat().st_size for f in cache.glob('index*'))
            print(json.dumps(result),flush=True)
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(5)

if __name__=='__main__':
    old,new,parent=sys.argv[1:4]
    count=int(sys.argv[4]) if len(sys.argv)>4 else 20000
    block=sys.argv[5] if len(sys.argv)>5 else ''
    with tempfile.TemporaryDirectory(dir=parent,prefix='kohiko-test-') as tmp:
        home=Path(tmp)
        config=home/'.config/kohiko'
        config.mkdir(parents=True)
        (config/'kohiko.conf').write_text('workspace.count=4\nauto_start_programs=\nlauncher.internet_search=false\n')
        for i in range(count):
            folder=home/f'set{i%100:02d}'
            if i<100:
                folder.mkdir()
            (folder/f'project-report-{i:06d}.pdf').touch()
        for name in ('needle','unique'):
            (home/'set00'/f'{name}.pdf').touch()
        with tempfile.TemporaryDirectory(dir=os.getenv("W")) as profile:
            profile=Path(profile)
            previous=profile/'previous'
            current=profile/'current'
            previous.mkdir()
            current.mkdir()
            for wm,kind in [(old,'old'),(new,'new'),(new,'restart')]:
                measure(wm,kind,home,previous if kind=='old' else current,block)
