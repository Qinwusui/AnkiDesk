"""Pinned notice texts and Qt vendor SBOMs; not a substitute for release review."""
import hashlib

TERMS = {
    'LGPL-3.0-only.txt': 'da7eabb7bafdf7d3ae5e9f223aa5bdc1eece45ac569dc21b3b037520b4464768',
    'GPL-3.0-only.txt': '8ceb4b9ee5adedde47b31e975c1d90c73ad27b6b165a1dcd80c7c545eb65b903',
    'nlohmann-json.txt': '46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603'}
QT_BOMS = ['qtbase-6.8.3.spdx.json', 'qtdeclarative-6.8.3.spdx.json']


def files(w, platform):
    qt = 'mac_x64' if platform == 'mac' else 'windows_x86'
    result = {n: w/'deps/qt-licenses'/n for n in TERMS}
    result.update({n: w/'qt'/qt/'sbom'/n for n in QT_BOMS})
    if platform == 'mac':
        from mac_runtime import verify
        runtime = verify(w)
        result.update({'OpenSSL.txt': runtime/'LICENSE.txt', 'libsodium.txt': runtime/'libsodium.txt',
                       'curl.txt': runtime/'curl.txt'})
    for name, digest in TERMS.items():
        if hashlib.sha256(result[name].read_bytes()).hexdigest() != digest:
            raise ValueError('unexpected license: '+name)
    return result
