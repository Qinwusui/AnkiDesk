"""Private rotation fault checks; no installed account, Keychain, or real screen."""
import datetime as dt
import json
import os
import subprocess as sp
from desktop_check import decoded, establish, phase, view
from lab import Lab, WORK, BIN, stop, wait_until
from signed_file import Peer
from transfer_check import sha
from trust_storage import unwritable
from ui_check import children
from view_cycles import record


def journal(p):
    return list(p.profile.glob('renewal-*.sealed'))


def receipt(p, expected):
    def check():
        snapshot=p.frame()
        assert not any(k in snapshot for k in ('refresh_token','access_token','token','seed','journalHash'))
        return snapshot.get('renewalStorage')==expected and snapshot.get('status')=='online'
    p.wait(check, 'missing local renewal state: '+str(expected), 16)


def rotate(p):
    prior=p.events().splitlines().count('refreshed')
    (p.profile/'renew-once-fixture').touch()
    p.wait(lambda:p.events().splitlines().count('refreshed')==prior+1,'no authorized rotation')
    assert not (p.profile/'renew-once-fixture').exists()


def config(p):
    path=p.profile/'test.json'
    data=json.loads(path.read_text())
    data.pop('password',None)
    path.write_text(json.dumps(data))
    (p.root/'frame').unlink(missing_ok=True)
    (p.profile/'stop').unlink(missing_ok=True)
    return path


def alone(lab,p):
    single,=lab.devices()
    assert single['online'] and single['id']==p.id


def cold(lab):
    p=Peer(lab,'cold')
    p.shutdown();p.wait_offline()
    path=config(p)
    sealed=p.profile/'device.sealed'
    before=sha(sealed)
    stop(lab.edge)
    with p.log.open('wb') as output:
        p.agent=sp.Popen([p.root/'AnkiDeskAgent','--lab-config',path],cwd=p.profile,env=lab.env,
                         stdin=sp.PIPE,stdout=output,stderr=output)
        lab.callback(stop,p.agent)
        p.agent.stdin.write(p.key)
        p.agent.stdin.close()
    p.wait(lambda:'retrying' in p.events(),'offline restore missing')
    with unwritable(p) as prior:
        lab.start_edge()
        p.wait(lambda:'pong' in p.events(),'cold restore denied after local failure')
        (p.profile/'open-ui').touch()
        receipt(p,'pending')
        alone(lab,p)
        stage,=journal(p)
        assert stage.name=='renewal-'+before+'.sealed' and not stage.stat().st_mode & 0o077
        assert sha(prior)==before and 'signed-in' not in p.events()
        assert not any(x in stage.read_bytes() for x in (p.key,lab.email.encode(),lab.password.encode()))
        # A second genuine server rotation while locked must replace the
        # pending value, not accumulate a chain of old grants.
        first=sha(stage)
        rotate(p)
        assert journal(p)==[stage] and sha(stage)!=first and sha(prior)==before
        assert p.events().splitlines().count('refreshed')==2
        p.agent.kill();p.agent.wait(timeout=6)
        p.wait_offline()
    assert sha(sealed)==before and stage.is_file()
    p.launch(config(p))
    receipt(p,None)
    alone(lab,p)
    assert not journal(p) and sha(sealed)!=before and 'denied' not in p.events()
    assert p.events().splitlines().count('refreshed')==3
    p.shutdown()
    print('PASS cold restore: signed online, two rotations while held, process death and same-device recovery')
    return dict(same_device=True,rotations=3,replaced=True,crash=True,relogin=False)


def concurrent(lab):
    a,b=[Peer(lab,name,desktop=True) for name in ('viewer','host')]
    a.ready(b);b.ready(a)
    key,start=establish(a,b,False)
    previous=decoded(a,start)
    workers=set(children(a.agent.pid))
    sealed=a.profile/'device.sealed'
    before=sha(sealed)
    with unwritable(a) as prior:
        # The profile must remain writable for the opt-in lab clock marker.
        # Block both atomic destinations, not the control path.
        guard=a.profile/('renewal-'+before+'.sealed')
        guard.mkdir()
        try:
            rotate(a)
            receipt(a,'unsaved')
            a.wait(lambda:decoded(a,start)>previous+15,'no changing frames with blocked rotation')
            assert journal(a)==[guard] and guard.is_dir() and not list(guard.iterdir()) and sha(prior)==before
        finally:
            guard.rmdir()
        receipt(a,'pending')
        assert len(journal(a))==1 and sha(prior)==before
        assert view(a)['sid']==key['sid'] and workers==set(children(a.agent.pid))
    receipt(a,None)
    assert not journal(a) and sha(sealed)!=before and view(a)['phase']=='active' and view(a)['sid']==key['sid']
    assert workers==set(children(a.agent.pid)) and view(b)['sid']==key['sid']
    for event in ('refreshed','renewal-unsaved','renewal-pending','renewal-saved','online','view-active','view-verified'):
        assert a.events().splitlines().count(event)==1,event
    assert 'retrying' not in a.events() and 'denied' not in a.events()
    changed=decoded(a,start)-previous
    a.send('end-view',sid=key['sid'],peer=b.id)
    phase(a,'ended');a.ready(b)
    a.restart();a.ready(b)
    assert 'denied' not in a.events() and a.events().splitlines().count('signed-in')==1
    a.shutdown();b.shutdown()
    print('PASS same Viewer and signed session; memory-only, encrypted journal and durable states;',changed,'frame changes')
    return dict(same_workers=True,same_sid=True,retry_posts=0,restored=True,changes=changed)


def revoke(lab, logout):
    p=Peer(lab,'negative')
    p.wait(lambda:p.frame()['status']=='online','no dashboard')
    sealed=p.profile/'device.sealed'
    with unwritable(p) as prior:
        rotate(p);receipt(p,'pending')
        stage,=journal(p)
        assert stage.name=='renewal-'+sha(prior)+'.sealed'
        if logout:
            p.send('logout')
            assert p.agent.wait(timeout=15)==3 and 'logout-offline' not in p.events()
        else:
            p.agent.kill();p.agent.wait(timeout=6)
    p.wait_offline()
    if not logout:
        lab.call('/v1/devices/'+p.id,token=lab.observer['access_token'],method='DELETE')
    path=config(p)
    with p.log.open('wb') as sink:
        result=sp.run([p.root/'AnkiDeskAgent','--lab-config',path],cwd=p.profile,env=lab.env,
                      stdout=sink,stderr=sink,input=p.key,timeout=16)
    events=p.events().splitlines()
    assert result.returncode==3 and 'denied' in events and not {'online','pong','signed-in'} & set(events)
    assert ('refreshed' in events) != logout and sealed.read_bytes()==bytes(1) and not journal(p)
    assert not any(x['online'] for x in lab.devices())
    if not logout:
        assert lab.devices()==[]
    print('PASS no revival after', 'logout with held profile' if logout else 'offline device revocation')
    return dict(denied=True,online=False,retired=True,refresh_accepted=not logout)


if __name__=='__main__':
    if not __debug__ or not os.getuid():
        raise RuntimeError('unprivileged fixture with assertions required')
    os.umask(0o077)
    path=WORK/'runs'/dt.datetime.now().strftime('mac-renewal-%Y%m%d-%H%M%S')
    path.mkdir();print(path)
    data=dict(complete=False,scope='private HTTPS, synthetic account, pipe-key, pattern only',
              sha256={n:sha(BIN/n) for n in ('AnkiDeskAgent','AnkiDeskHost','AnkiDeskViewer','ankideskd','edge')})
    record(path,data)
    for name,run in [('cold',cold),('active',concurrent),('revoked',lambda lab:revoke(lab,False)),
                     ('logout',lambda lab:revoke(lab,True))]:
        with Lab() as lab:
            data[name]=run(lab)
        record(path,data)
    data['complete']=True
    record(path,data)
