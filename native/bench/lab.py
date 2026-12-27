"""Run the actual AnkiDesk services behind a private, disposable HTTPS origin.

API and databases bind only to loopback. The explicit two-device relay test binds TURN to the selected private LAN address. No installed clients, system trust stores, deployment
.env files, shared databases, SMTP servers or production accounts are used.
"""
import base64
import contextlib
import json
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import subprocess as sp
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
WORK = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
BIN = WORK / 'bin'
PG = WORK / 'deps/pg/bin'
API_PORT = 18080  # The only upstream permitted by cmd/ankidesk-edge.


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def wait_until(func, message, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            result = func()
            if result:
                return result
        except (OSError, ValueError) as e:
            if isinstance(getattr(e, "reason", None), ssl.SSLError):
                raise
        time.sleep(.12)
    raise RuntimeError(message)


def stop(proc):
    if proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=8)
    except sp.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=4)


class Lab(contextlib.ExitStack):
    def __init__(self, lan_ip=None, *, relay=False, tamper=False, turn_tls=False):
        super().__init__()
        self.lan_ip = lan_ip
        self.relay = relay
        self.tamper = tamper
        self.turn_tls = turn_tls
        self.relay_fixture = None
        self.replaceable_udp = False
        if ROOT.parent != WORK.parent or WORK.stat().st_dev == Path.home().stat().st_dev:
            raise RuntimeError('Run through the external workspace launcher')
        os.umask(0o077)
        self.env = {k: os.environ[k] for k in ('PATH', 'HOME', 'TMPDIR')}
        self.env['LC_ALL'] = 'C'
        self.children = []

    def run(self, *cmd, extra=None, background=False):
        env = {**self.env, **(extra or {})}
        options = dict(env=env, cwd=self.path, stdin=sp.DEVNULL, stderr=self.log, stdout=self.log)
        if not background:
            sp.run(cmd, check=True, timeout=50, **options)
            return
        proc = sp.Popen(cmd, **options)
        self.children.append(proc)
        self.callback(stop, proc)
        return proc

    def __enter__(self):
        super().__enter__()
        try:
            self.path = Path(self.enter_context(
                tempfile.TemporaryDirectory(prefix='ad-', dir=WORK/'tmp')))
            self.log = self.enter_context((self.path/'lab.log').open('wb', buffering=0))
            self.boot()
            return self
        except BaseException:
            if hasattr(self, 'log'):
                # Only emit known bootstrap failure categories; logs can contain one-time codes.
                for line in (self.path/'lab.log').read_text(errors='replace').splitlines()[-8:]:
                    if 'mail' not in line.lower() and not any(x in line for x in ('://', 'token', 'password', 'secret', 'code is')):
                        print(line[:240])
            self.close()
            raise

    def boot(self):
        with socket.socket() as sock:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.bind(('127.0.0.1', API_PORT))
        self.tls_port, dbport, redisport = (free_port() for _ in range(3))
        assert len({self.tls_port, dbport, redisport, API_PORT}) == 4
        self.url = f'https://127.0.0.1:{self.tls_port}'
        # A new test CA for every run, added to the test client's own trust only.
        self.run('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-noenc', '-days', '2', '-subj', '/CN=AnkiDesk disposable lab CA',
                 '-addext', 'subjectKeyIdentifier=hash', '-addext', 'basicConstraints=critical,CA:true', '-addext', 'keyUsage=critical,keyCertSign,cRLSign', '-keyout', 'ca.key', '-out', 'ca.pem')
        self.run('openssl', 'req', '-newkey', 'rsa:2048', '-noenc', '-subj',
                 '/CN=127.0.0.1', '-keyout', 'edge.key', '-out', 'req.csr')
        names = 'IP:127.0.0.1,DNS:localhost' + (f',IP:{self.lan_ip}' if self.lan_ip else '')
        (self.path/'ext').write_text(
            f'subjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid:always\nsubjectAltName={names}\nbasicConstraints=critical,CA:false\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n')
        self.run('openssl', 'x509', '-req', '-days', '2', '-in', 'req.csr', '-CA', 'ca.pem',
                 '-CAkey', 'ca.key', '-CAcreateserial', '-out', 'edge.pem', '-extfile', 'ext')
        self.ca = self.path/'ca.pem'
        sslctx = ssl.create_default_context(cafile=str(self.ca))
        self.client = urllib.request.build_opener(urllib.request.ProxyHandler(
            {}), urllib.request.HTTPSHandler(context=sslctx))
        pgpass = secrets.token_hex(24)
        redispass = secrets.token_hex(24)
        (self.path/'dbpass').write_text(pgpass+'\n')
        self.run(PG/'initdb', '-D', 'db', '-U', 'lab', '--pwfile=dbpass', '-A',
                 'scram-sha-256', '--no-locale', '-E', 'UTF8', '--no-sync')
        self.run(PG/'postgres', '-D', 'db', '-h', '127.0.0.1', '-p', str(dbport), '-k', '',
                 '-c', 'shared_buffers=24MB', '-c', 'max_connections=24', background=True)
        (self.path/'redis.conf').write_text(
            f'bind 127.0.0.1\nport {redisport}\nsave ""\nappendonly no\nrequirepass {redispass}\n')
        self.run(BIN/'redis-server', 'redis.conf', background=True)

        def db_ready():
            with socket.create_connection(('127.0.0.1', dbport), 1), socket.create_connection(('127.0.0.1', redisport), 1):
                return True
        wait_until(db_ready, 'local database failed to start')
        self.server_env = {'ANKIDESK_HTTP_ADDR': f'127.0.0.1:{API_PORT}', 'ANKIDESK_TURN_ADDR': 'off',
                           'ANKIDESK_REDIS_URL': f'redis://:{redispass}@127.0.0.1:{redisport}/0',
                           'ANKIDESK_DATABASE_URL': f'postgres://lab:{pgpass}@127.0.0.1:{dbport}/postgres?sslmode=disable',
                           'ANKIDESK_JWT_PRIVATE_KEY': base64.b64encode(os.urandom(32)).decode()}
        if self.tamper:
            if self.lan_ip:
                raise ValueError('fingerprint fault is loopback-only')
            self.server_env['ANKIDESK_TEST_TAMPER_SDP_FINGERPRINT'] = '1'
        if self.turn_tls or self.replaceable_udp:
            if not self.relay:
                raise ValueError('external TURN requires an explicit relay lab')
            host = self.lan_ip or '127.0.0.1'
            control = '127.0.0.1:'+str(free_port())
            udp = (host if self.replaceable_udp else '127.0.0.1')+':'+str(free_port())
            tls = host+':'+str(free_port())
            secret = base64.b64encode(os.urandom(32)).decode()
            token = secrets.token_hex(32)
            tls_origin = self.relay_fixture(tls) if self.relay_fixture else tls
            self.server_env.update(ANKIDESK_TURN_EXTERNAL_ADDR=udp, ANKIDESK_TURN_CONTROL_TOKEN=token,
                                   ANKIDESK_TURN_CONTROL_ADDR=control, ANKIDESK_TURN_SECRET=secret,
                                   ANKIDESK_TURN_TLS_ORIGIN=tls_origin)
            # Never expose UDP when testing TLS. Only an explicit, disposable
            # UDP migration lab binds the tested private interface instead.
            if self.replaceable_udp:
                del self.server_env['ANKIDESK_TURN_TLS_ORIGIN']
            extra_tls = {} if self.replaceable_udp else dict(ANKIDESK_TURN_TLS_LISTEN=tls,
                     ANKIDESK_TURN_TLS_CERT='edge.pem', ANKIDESK_TURN_TLS_KEY='edge.key')
            self.run(BIN/'ankidesk-turn', extra=dict(ANKIDESK_TURN_ADDR=udp, ANKIDESK_TURN_PUBLIC_IP=host,
                     ANKIDESK_TURN_SECRET=secret, ANKIDESK_TURN_CONTROL_TOKEN=token,
                     ANKIDESK_TURN_CONTROL_URL='http://'+control, ANKIDESK_TURN_RELAY_MIN='50260',
                     ANKIDESK_TURN_RELAY_MAX='50300', **extra_tls), background=True)
        elif self.relay:
            self.server_env.update(ANKIDESK_TURN_ADDR=(self.lan_ip or '127.0.0.1')+':0',
                                   ANKIDESK_TURN_PUBLIC_IP=self.lan_ip or '127.0.0.1', ANKIDESK_TURN_RELAY_MIN='0', ANKIDESK_TURN_RELAY_MAX='0')
        self.run(BIN/'ankideskd', 'migrate', extra=self.server_env)
        self.api = self.run(BIN/'ankideskd', 'serve', extra=self.server_env, background=True)
        self.start_edge()
        if any(p.poll() is not None for p in self.children):
            raise RuntimeError('unexpected service exit')
        self.email = 'lab-'+secrets.token_hex(6)+'@example.invalid'
        self.password = secrets.token_urlsafe(26)+'Ty4#'
        self.call('/v1/auth/register', {'email': self.email, 'password': self.password, 'locale': 'en'})

        def find_code():
            for line in (self.path/'lab.log').read_text(errors='replace').splitlines():
                if self.email in line and 'code is ' in line:
                    item = json.loads(line)
                    if item.get('to') == self.email:
                        return re.search(r'code is (\d{6})\.', item['body'])[1]
        code = wait_until(find_code, 'no local test verification')
        self.observer = self.call('/v1/auth/verify-email', {'email': self.email, 'code': code})
        self.token_at = time.monotonic()

    def start_edge(self):
        self.edge = self.run(BIN/'edge', extra={'ANKIDESK_EDGE_ADDR': f'127.0.0.1:{self.tls_port}',
                                                'ANKIDESK_EDGE_UPSTREAM': f'http://127.0.0.1:{API_PORT}',
                                                'ANKIDESK_EDGE_CERT': 'edge.pem', 'ANKIDESK_EDGE_KEY': 'edge.key'}, background=True)
        wait_until(lambda: self.call('/readyz').get('status') == 'ok', 'isolated TLS endpoint not ready')

    def call(self, path, data=None, token=None, method=None):
        assert path.startswith('/') and not path.startswith('//')
        req = urllib.request.Request(self.url+path, data=json.dumps(data).encode()
                                     if data is not None else None, method=method)
        if data is not None:
            req.add_header('Content-Type', 'application/json')
        if token:
            req.add_header('Authorization', 'Bearer '+token)
        with self.client.open(req, timeout=4) as response:
            body = response.read()
            return json.loads(body) if body else None

    def renew_observer(self):
        if time.monotonic()-self.token_at > 480:
            self.observer = self.call(
                '/v1/auth/refresh', {'refresh_token': self.observer['refresh_token']})
            self.token_at = time.monotonic()

    def devices(self):
        self.renew_observer()
        return self.call('/v1/devices', token=self.observer['access_token'])['devices'] or []

    def bootstrap(self):
        return {'serverUrl': self.url, 'email': self.email, 'password': self.password}


if __name__ == '__main__':
    with Lab() as lab:
        assert not lab.devices()
        print('isolated API, database, TLS, registration, email verification and list devices OK')
    assert not lab.path.exists()
