"""Measure the untouched Mac preview login frame in a new, private home. No account input."""
import argparse
import datetime as dt
import os
from pathlib import Path
import re
import subprocess as sp
import tempfile
import time
from lab import ROOT, WORK, stop
from mac_target import check_bundle
from mac_upgrade import APP, fingerprint
from online import mac_footprint
from transfer_check import sha
from ui_check import children
from view_cycles import record


def login_frame(text):
    """Correlate the Agent's login model with the actual swap of that same page."""
    lines = text.splitlines(keepends=True)
    frames = {}
    for line in lines:
        if not line.endswith('\n'):
            continue
        match = re.fullmatch(r'ui-frame ([1-9][0-9]*) ([0-9]+) 0\n', line)
        if match:
            frames[match[1]] = match[2]
        login = re.fullmatch(r'ui-login-frame ([1-9][0-9]*) ([0-9]+)\n', line)
        if login:
            if frames.get(login[1]) != login[2]:
                raise ValueError('unmatched login frame')
            return int(login[1]), int(login[2])
    return None


def exercise(archive, pin):
    with tempfile.TemporaryDirectory(dir=WORK/'tmp',prefix='packaged-login-') as tmp:
        home=Path(tmp)
        app=home/APP
        sp.run(['ditto','-x','-k',archive,home],check=True,timeout=24)
        sp.run(['codesign','--verify','--deep','--strict',app],check=True)
        assert fingerprint(app)==pin
        exe=app/'Contents/MacOS/AnkiDesk'
        qt=exe.parent/'AnkiDeskQt'
        log=home/'events'
        env=dict(HOME=tmp,TMPDIR=tmp+'/',PATH='/usr/bin:/bin',LANG='en_US.UTF-8')
        with log.open('wb') as trace:
            start=time.monotonic_ns()
            proc=sp.Popen([exe],cwd=home,env=env,stdin=sp.DEVNULL,stdout=trace,stderr=trace)
            started=(time.monotonic_ns()-start)/1e6
            launched=None
            try:
                while True:
                    text=log.read_text(errors='replace')
                    assert proc.poll() is None and 'ui-unavailable' not in text and 'ui-closed' not in text
                    match=login_frame(text)
                    elapsed=(time.monotonic_ns()-start)/1e6
                    if launched is None and re.search(r'^ui-launched [1-9][0-9]*$',text,re.M):
                        launched=elapsed
                    if match:
                        assert launched is not None
                        break
                    if elapsed>10000:
                        raise RuntimeError('no first login frame')
                    time.sleep(.005)
                child,=children(proc.pid)
                assert text.splitlines().count(f'ui-launched {child}')==1
                for pid,image in ((proc.pid,exe),(child,qt)):
                    mapped=sp.check_output(['lsof','-a','-d','txt','-Fn','-p',str(pid)],text=True,timeout=7)
                    assert 'n'+str(image) in mapped.splitlines() and 'libjvm' not in mapped and str(WORK/'qt') not in mapped
                    assert ('QtQuick.framework' in mapped)==(pid==child)
                samples=[]
                for _ in range(5):
                    back=mac_footprint(proc.pid,expected_child=child)
                    front=mac_footprint(child)
                    samples.append(dict(ms=round((time.monotonic_ns()-start)/1e6),agent=back,qt=front,total=back+front))
                    time.sleep(.4)
                assert not set(log.read_text(errors='replace').splitlines()) & {'signed-in','restored','online','pong'}
                assert not list(home.rglob('device.sealed'))
            finally:
                stop(proc)
        assert proc.returncode==0 and sp.run(['ps','-p',str(child)],stdout=sp.DEVNULL).returncode==1
        assert fingerprint(app)==pin
        # These outer observations include process creation, OS work and
        # sampling delay; neither one is an application-internal timestamp.
        return dict(agent_to_frame_ms=match[1],spawn_return_ms=round(started,3),
                    spawn_to_observed_child_ms=round(launched,3),
                    spawn_to_observed_frame_ms=round(elapsed,3),samples=samples,
                    receipt='frame',serial=match[0],page='login',device_count=0,clean_exit=True,identity_written=False)


if __name__=='__main__':
    ap=argparse.ArgumentParser()
    ap.add_argument('archive',type=Path)
    ap.add_argument('digest')
    args=ap.parse_args()
    if (not __debug__ or not WORK.name.startswith('startup') or WORK.parent!=ROOT.parent or
            WORK.stat().st_dev==Path.home().stat().st_dev or not args.archive.resolve().is_relative_to(
            WORK.parent/'workspace/delivery') or sha(args.archive)!=args.digest):
        ap.error('expected pinned private delivery in an external workspace')
    os.umask(0o077)
    app=args.archive.parent/APP
    check_bundle(app)
    out=WORK/'runs'/dt.datetime.now().strftime('mac-login-%Y%m%d-%H%M%S')
    out.mkdir();print(out,flush=True)
    report=dict(complete=False,archive=args.digest,manifest=fingerprint(app),source=sha(Path(__file__)),
                scope='relocated ZIP, temporary empty home, no login or cold boot',results=[])
    record(out,report)
    for _ in range(2):
        row=exercise(args.archive,report['manifest'])
        report['results'].append(row)
        record(out,report)
        print('login ms (Agent/observed), peak MiB',row['agent_to_frame_ms'],row['spawn_to_observed_frame_ms'],
              round(max(x['total'] for x in row['samples'])/1048576,3))
    report['complete']=True
    record(out,report)
