"""Run the real qrc and Qt IPC in an isolated offscreen session, with no user data."""
import json
import os
import select
import subprocess as sp
import tempfile
from pathlib import Path


def exercise(w, corrupt=False, replay=False, eof=None):
    with tempfile.TemporaryDirectory(dir=w/'tmp') as tmp:
        env = dict(HOME=tmp, TMPDIR=tmp+'/', PATH='/usr/bin:/bin', QT_QPA_PLATFORM='offscreen',
                   QT_QUICK_BACKEND='software', LANG='en_US.UTF-8', QML_DISABLE_DISK_CACHE='1')
        with sp.Popen([w/'bin/AnkiDeskQt'], stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.PIPE, env=env, cwd=tmp) as p:
            def send(message):
                data = (json.dumps(message, ensure_ascii=False)+'\n').encode()
                assert len(data) <= 32768
                p.stdin.write(data)
                p.stdin.flush()

            def read():
                assert select.select([p.stdout], [], [], 6)[0], 'UI IPC timeout'
                return json.loads(p.stdout.readline())
            try:
                if eof:
                    if eof == 'page':
                        send(dict(v=1, op='snapshot', serial=1, status='online', devices=[dict(id='a')],
                                  moreDevices=True, deviceCount=2))
                        assert read() == dict(v=1, op='device-next', serial=1, index=1)
                        p.stdin.write(b'{"v":1,"op":"device-page","serial":1,"index":1,"devices":[')
                        p.stdin.flush()
                        assert not select.select([p.stdout], [], [], .15)[0]
                    p.stdin.close()
                    assert p.wait(timeout=5) == 0 and not p.stdout.read(), 'incomplete snapshot published'
                    return
                # First-frame ack must not be produced by a fragment or stale
                # render. Split a UTF-8 sequence and verify that no prefix is applied.
                if replay:
                    data = (json.dumps(dict(v=1, op='snapshot', serial=1, status='online', interactive=True,
                                            devices=[dict(id='pc', name='测试', platform='windows',
                                                          local=True, online=True)],
                                            desktop=dict(phase='prompt', sid='fixture', peer='sender', host=True)), ensure_ascii=False)+'\n').encode()
                    offset = data.index('测'.encode())+1
                    p.stdin.write(data[:offset])
                    p.stdin.flush()
                    assert not select.select([p.stdout], [], [], .25)[0]
                    p.stdin.write(data[offset:])
                    p.stdin.flush()
                    assert read() == dict(v=1, op='frame', serial=1, count=1)
                    send(dict(v=1, op='snapshot', serial=1, status='online', devices=[]))
                    assert p.wait(timeout=5) == 0 and not p.stdout.read(), 'replayed frame published'
                    return
                size = 450
                for i in range(0, size, 90):
                    page = i//90
                    msg = dict(v=1, op='device-page' if page else 'snapshot', serial=2 if page and corrupt else 1,
                               devices=[dict(id=str(x), name='测试电脑'+str(x), platform='windows',
                                             online=True, local=False) for x in range(i, i+90)],
                               moreDevices=True, deviceCount=size, desktopCount=200, desktops=[], historyCount=32, fileHistory=[],
                               inboxCount=32, inboxGrants=[], transferCount=5, transfers=[], status='online')
                    if page:
                        msg['index'] = page
                    send(msg)
                    if page and corrupt:
                        assert p.wait(timeout=5) == 0 and not p.stdout.read(), 'stale page published'
                        return
                    assert read() == dict(v=1, op='device-next', serial=1, index=page+1)
                for i in range(0, 200, 50):
                    page += 1
                    send(dict(v=1, op='device-page', index=page, serial=1, devices=[], deviceCount=size,
                              desktopCount=200, moreDevices=True, historyCount=32, fileHistory=[],
                              inboxCount=32, inboxGrants=[], transferCount=5, transfers=[],
                              desktops=[dict(peer=str(x), sid='session-'+str(x)) for x in range(i, i+50)]))
                    assert read() == dict(v=1, op='device-next', serial=1, index=page+1)
                send(dict(v=1, op='device-page', index=page+1, serial=1, devices=[], deviceCount=size,
                          desktopCount=200, desktops=[], historyCount=32, fileHistory=[dict(id=x) for x in range(32)],
                          inboxCount=32, inboxGrants=[dict(peer=str(x), revision=str(x), folder='📁') for x in range(32)],
                          transferCount=5, transfers=[dict(peer=str(x)) for x in range(5)]))
                assert read() == dict(v=1, op='frame', serial=1, count=size)
                send(dict(v=1, op='snapshot', serial=2, status='online', devices=[]))
                ack = read()
                assert ack['op'] in ('frame', 'applied') and ack['serial'] == 2 and ack['count'] == 0
            finally:
                p.stdin.close()
                try:
                    p.wait(timeout=3)
                except sp.TimeoutExpired:
                    p.kill()
                    p.wait()
                assert p.returncode == 0, p.stderr.read()[-300:]


if __name__ == '__main__':
    w = Path(os.environ['ANKIDESK_WORK_DIR'])
    exercise(w)
    exercise(w, True)
    exercise(w, replay=True)
    exercise(w, eof='before-first')
    exercise(w, eof='page')
    print('PASS Qt IPC: atomic 450-device + 200-view + 32-inbox model, empty refresh, split UTF-8 invitation, '
          'stale page, replay, EOF before first read and mid-page')
