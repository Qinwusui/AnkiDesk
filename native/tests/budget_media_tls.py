"""Isolated proxy/TLS bridge check. No external network or shared build outputs."""
import os
from pathlib import Path
import select
import socket
import ssl
import subprocess
import tempfile
import threading


def listener():
    sock = socket.socket()
    sock.bind(('127.0.0.1', 0))
    sock.listen()
    sock.settimeout(10)
    return sock


def main():
    work = Path(os.environ['ANKIDESK_WORK_DIR'])
    source = Path(__file__).resolve().with_suffix('.cpp')
    with tempfile.TemporaryDirectory(prefix='budget-media-tls-') as folder:
        root = Path(folder)
        config = root / 'cert.cnf'
        config.write_text('[req]\ndistinguished_name=dn\nx509_extensions=ext\nprompt=no\n'
                          '[dn]\nCN=127.0.0.1\n[ext]\nsubjectAltName=IP:127.0.0.1\n'
                          'basicConstraints=critical,CA:TRUE\n')
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                        '-config', str(config), '-keyout', str(root / 'key.pem'), '-out', str(root / 'ca.pem')],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        exe = root / 'bridge'
        subprocess.run(['clang++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-I' + str(work / 'deps/prefix/include'), str(source),
                        str(work / 'deps/prefix/lib/libsodium.a'), '-lcurl', '-o', str(exe)], check=True)
        tls, proxy = listener(), listener()
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(root / 'ca.pem', root / 'key.pem')
        seen, connects, errors = [], [], []

        def echo():
            try:
                for _ in range(2):
                    raw, _ = tls.accept()
                    with context.wrap_socket(raw, server_side=True) as conn:
                        conn.settimeout(8)
                        packet = b''
                        while len(packet) < 32:
                            block = conn.recv(32 - len(packet))
                            if not block:
                                raise AssertionError('partial Allocate')
                            packet += block
                        seen.append(packet[24:32])
                        # Exercise fragmented TLS reads at the UDP bridge.
                        conn.sendall(packet[:7])
                        conn.sendall(packet[7:])
                        while conn.recv(1024):
                            pass
            except Exception as error:
                errors.append(error)

        def tunnel():
            try:
                for _ in range(2):
                    client, _ = proxy.accept()
                    with client:
                        client.settimeout(8)
                        header = b''
                        while not header.endswith(b'\r\n\r\n'):
                            header += client.recv(1)
                            assert len(header) < 8192
                        target = f'127.0.0.1:{tls.getsockname()[1]}'
                        assert header.startswith(f'CONNECT {target} HTTP/1.1\r\n'.encode())
                        connects.append(target)
                        with socket.create_connection(tls.getsockname(), timeout=8) as upstream:
                            client.sendall(b'HTTP/1.1 200 Connection established\r\n\r\n')
                            running = True
                            while running:
                                readable, _, _ = select.select([client, upstream], [], [], 8)
                                assert readable
                                for current in readable:
                                    data = current.recv(65536)
                                    if not data:
                                        running = False
                                        break
                                    (upstream if current is client else client).sendall(data)
            except Exception as error:
                errors.append(error)

        threads = [threading.Thread(target=fn, daemon=True) for fn in (echo, tunnel)]
        for thread in threads:
            thread.start()
        try:
            subprocess.run([str(exe), f'turns:127.0.0.1:{tls.getsockname()[1]}?transport=tcp',
                            str(root / 'ca.pem'), str(proxy.getsockname()[1])], check=True, timeout=25)
            for thread in threads:
                thread.join(10)
            assert not errors, errors
            assert seen == [b'rot00001', b'rot00002'] and len(connects) == 2, (seen, connects)
        finally:
            tls.close()
            proxy.close()


if __name__ == '__main__':
    main()
