#!/usr/bin/env python3
"""Check the exact Git index before publishing. Do not echo matched strings."""
import hashlib
import re
import subprocess
import sys

# Only test networks, loopback, wildcard binds and fixed public dependency hosts.
HOSTS = {
    'github.com', 'codeload.github.com', 'download.qt.io', 'repo.msys2.org', 'repo1.maven.org', 'repo.maven.apache.org',
    'mirrors.nju.edu.cn', 'mirrors.tuna.tsinghua.edu.cn', 'services.gradle.org', 'proxy.golang.org',
    'www.apple.com', 'www.apache.org', 'schemas.android.com', 'localhost', '127', '127.0.0.1',
    'local', 'public', 'demo', 'configured-server', '192.0.2.', '192.0.2.18', '192.0.2.123',
    '192.0.2.1', '192.0.2.0', '192.0.2.255', '192.0.2.005', '198.51.100.2', '203.0.113.15',
}
# The installer bootstrap can use these additional upstream distribution hosts.
BUILD_HOSTS = {'cdn.jsdelivr.net', 'curl.se', 'download.libsodium.org', 'files.pythonhosted.org', 'ghcr.io'}
# These public service dependencies are limited to the clients and tests that use them.
SERVICE_HOSTS = {
    'native/agent/frontend.cpp': {'turn.cloudflare.com'},
    'native/agent/proxy.cpp': {'turn.cloudflare.com'},
    'native/tests/budget_media_test.cpp': {'turn.cloudflare.com'},
    'server/internal/signal/hub.go': {'turn.cloudflare.com'},
    'server/internal/signal/managed_turn_test.go': {'turn.cloudflare.com', 'stun.cloudflare.com'},
    'server/internal/signal/relay_budget_test.go': {'turn.cloudflare.com'},
    'server/internal/turnsrv/cloudflare.go': {'rtc.live.cloudflare.com', 'turn.cloudflare.com', 'stun.cloudflare.com'},
    'server/internal/turnsrv/cloudflare_test.go': {'turn.cloudflare.com', 'stun.cloudflare.com'},
    'server/internal/turnusage/cloudflare.go': {'api.cloudflare.com'},
    'server/internal/turnusage/cloudflare_test.go': {'api.cloudflare.com'},
}
IP = re.compile(r'(?<![.\d])(?:\d{1,3}\.){3}\d{1,3}(?![.\d])')
HOST = re.compile(r'\b(?:https?://|wss?://|turns?:|stun:)(?:[^/\s"\'@]*@)?([\w.-]+)', re.I)
BLOCKED = re.compile(
    r'(^|/)(?:deploy|private|secrets?|\.ssh|\.env[^/]*|local\.properties|SECRET\.md|[\w-]+\.sealed)(?:/|$)'
    r'|\.(?:pem|key|jks|keystore|pfx|p8|p12|mobileprovision|apk|aab|exe|dmg|zip|log|sqlite|db|env)$', re.I)
WRAPPER = 'clients/gradle/wrapper/gradle-wrapper.jar'
WRAPPER_SHA256 = '7a9ce74cff467ca1bf60a4fcd9f05185acceda4d0f382434d393e17864262c5d'


def reason(name, data):
    if BLOCKED.search(name):
        return 'private file or packaged output'
    if name == WRAPPER:
        return None if hashlib.sha256(data).hexdigest() == WRAPPER_SHA256 else 'unreviewed Gradle wrapper'
    if name.endswith(('.png', '.ico')):
        return None if data.startswith((b'\x89PNG\r\n\x1a\n', b'\0\0\1\0')) else 'invalid image format'
    try:
        text = data.decode('utf-8')
    except UnicodeDecodeError:
        return 'unexpected binary'
    if re.search(r'(?m)^\s*DEVELOPMENT_TEAM\s*=\s*[A-Z\d]+;', text):
        return 'signing team'
    if re.search(r'(?:/Users/|/home/)(?!test/|a/|owner/)[\w.-]+/', text):
        return 'personal home directory'
    for ip in IP.findall(text):
        if not (ip == '0.0.0.0' or ip.startswith(('127.', '192.0.2.', '198.51.100.', '203.0.113.'))):
            return 'unexpected IP literal'
    allowed_hosts = HOSTS | BUILD_HOSTS if name in ('scripts/ci/desktop-deps.py', 'scripts/ci/desktop.lock.json') else HOSTS
    allowed_hosts = allowed_hosts | SERVICE_HOSTS.get(name, set())
    for host in HOST.findall(text):
        if host.lower() not in allowed_hosts and not host.lower().endswith(('.invalid', '.test', '.example', '.example.org')):
            return 'unreviewed network location'
    if name == 'native/endpoint.hpp' and '#define AD_ENDPOINT_HOST "example.invalid"' not in text:
        return 'unexpected default endpoint'
    return None


def check():
    index = subprocess.check_output(['git', 'ls-files', '--stage', '-z']).split(b'\0')
    failures = 0
    with subprocess.Popen(['git', 'cat-file', '--batch'], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as git:
        for entry in filter(None, index):
            meta, raw_name = entry.split(b'\t', 1)
            mode, oid, stage = meta.split()
            if mode not in (b'100644', b'100755') or stage != b'0':
                raise SystemExit('Only regular files in a resolved index can be published')
            git.stdin.write(oid + b'\n')
            git.stdin.flush()
            _, kind, length = git.stdout.readline().split()
            if kind != b'blob' or int(length) > 5_000_000:
                raise SystemExit('Unexpected object or file too large for source review')
            data = git.stdout.read(int(length))
            if git.stdout.read(1) != b'\n':
                raise SystemExit('Invalid git object response')
            name = raw_name.decode()
            failure = reason(name, data)
            if failure:
                print(f'{name!r}: {failure}', file=sys.stderr)
                failures += 1
        git.stdin.close()
        if git.wait() != 0 or failures:
            raise SystemExit('Public source verification failed')
    print(f'Checked {len(index) - 1} staged source files')


if __name__ == '__main__':
    check()
