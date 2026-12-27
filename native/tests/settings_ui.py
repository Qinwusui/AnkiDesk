"""Exercise real Qt Bridge request IDs and dialog timing without a network or installed app."""
import json
import os
from pathlib import Path
import select
import subprocess as sp
import tempfile
import time
import uuid


def check():
    if not __debug__:
        raise RuntimeError('settings checks require assertions')
    w=Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    owner=str(uuid.uuid4())
    endpoint='https://127.0.0.1:19531'
    image=w/'build/ui/account/test-account-ui'
    with tempfile.TemporaryDirectory(dir=w/'tmp') as tmp:
        root=Path(tmp)
        (root/'fixture-only').touch()
        (root/'fixture-settings').touch()
        (root/'ui-origin').write_text(endpoint)
        env=dict(HOME=tmp,TMPDIR=tmp+'/',PATH='/usr/bin:/bin',QML_DISABLE_DISK_CACHE='1')
        proc=sp.Popen([image],cwd=root,env=env,stdin=sp.PIPE,stdout=sp.PIPE,bufsize=0)
        model=dict(op='snapshot',v=1,lab=True,interactive=True,status='online',origin=endpoint,
                   devices=[dict(id=owner,name='Fixture',local=True,platform='macos',online=True)],
                   canView=True,canTransfer=True,fileLimits=dict(upload=0,download=0),
                   video=dict(mode=0,height=1080,fps=30),resources=dict(mib=1024,limit=0,used=10,reserved=40,count=0))
        seen=set()

        def receive(seconds=5):
            assert select.select([proc.stdout],[],[],seconds)[0], 'missing Bridge reply'
            raw=proc.stdout.readline()
            assert raw, 'Qt exited'
            return json.loads(raw)

        def snapshot(serial,**changes):
            model.update(changes,serial=serial)
            proc.stdin.write((json.dumps(model)+'\n').encode())
            ack=receive()
            assert ack['op'] in ('frame','applied') and ack['serial']==serial, ack

        def command(op,timeout=5,**values):
            data=receive(timeout)
            req=data.pop('request')
            assert str(uuid.UUID(req))==req and req not in seen
            seen.add(req)
            assert data==dict(v=1,op=op,owner=owner,**values),data
            return dict(owner=owner,request=req,status='saved')

        def step(expected):
            target=root/'ui-step'
            until=time.monotonic()+4
            while time.monotonic()<until:
                if target.is_file() and target.read_text()==expected:
                    return
                assert proc.poll() is None
                time.sleep(.05)
            raise RuntimeError('missed '+expected)

        try:
            limits=dict(upload=262144,download=524288,rate=0,sid='',job='',peer='')
            snapshot(1)
            first=command('set-file-limits',**limits)
            snapshot(2,limitSave=dict(first,status='save-failed'))
            second=command('set-file-limits',**limits)
            snapshot(3,limitSave=first)
            step('ignored')
            snapshot(4,limitSave=second,fileLimits=dict(upload=262144,download=524288))
            video=dict(height=1080,fps=30,mode=3,mib=384,limit=3,codec=0,softwareOnly=False)
            command('set-video',**video)
            assert not select.select([proc.stdout],[],[],7.0)[0], 'implicit resubmission'
            approved=command('set-video',**video)
            snapshot(5,videoSave=approved,video=dict(mode=3,height=1080,fps=30),
                     resources=dict(model['resources'],mib=384,limit=3))
            step('confirmed')
            proc.stdin.close()
            assert proc.wait(timeout=5)==0 and not proc.stdout.read() and len(seen)==4
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    print('PASS real Qt Bridge: four fresh IDs, deferred preset, stale reply, timeout and manual retry')


if __name__=='__main__':
    check()
