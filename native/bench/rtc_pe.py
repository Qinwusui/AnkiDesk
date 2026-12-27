"""Check the PE32+ linkage in delivered images, not a substring in a log or PDB."""
import struct


class Image:
    def __init__(self, data):
        self.data = data
        pe, = self.read(60, 'I')
        count, = self.read(pe+6, 'H')
        size, = self.read(pe+20, 'H')
        fmt, = self.read(pe+24, 'H')
        if not 1 <= count <= 96 or fmt != 0x20b or size < 128:
            raise ValueError('Invalid PE32+ image')
        self.exports_rva, _, self.imports_rva, _ = self.read(pe+24+112, '4I')
        self.sections = [self.read(pe+24+size+40*i+8, '4I') for i in range(count)]

    def read(self, offset, fmt):
        try:
            return struct.unpack_from('<'+fmt, self.data, offset)
        except struct.error as exc:
            raise ValueError('Truncated PE record') from exc

    def offset(self, rva):
        for _, start, size, raw in self.sections:
            if start <= rva < start+size and raw+rva-start < len(self.data):
                return raw+rva-start
        raise ValueError('Invalid PE address')

    def text(self, rva):
        start = self.offset(rva)
        end = self.data.find(b'\0', start, start+512)
        if end <= start:
            raise ValueError('Invalid PE name')
        return self.data[start:end].decode('ascii')

    def exports(self):
        start = self.offset(self.exports_rva)
        count, _, table = self.read(start+24, '3I')
        if count > 16384:
            raise ValueError('Unexpected export count')
        addr = self.offset(table)
        return {self.text(self.read(addr+4*i, 'I')[0]) for i in range(count)}

    def imports(self):
        start = self.offset(self.imports_rva)
        result = {}
        for i in range(256):
            lookup, _, _, name, table = self.read(start+i*20, '5I')
            if not name:
                return result
            lib = self.text(name).lower()
            if lib in result:
                raise ValueError('Repeated PE import descriptor')
            symbols = result[lib] = set()
            pos = self.offset(lookup or table)
            for j in range(16384):
                thunk, = self.read(pos+j*8, 'Q')
                if not thunk:
                    break
                if thunk >> 63:
                    if lib == 'datachannel.dll':
                        raise ValueError('Unexpected ordinal in RTC imports')
                else:
                    symbols.add(self.text(thunk+2))
            else:
                raise ValueError('Unterminated PE imports')
        raise ValueError('Too many dependencies')


def check_linkage(archive):
    lib = Image(archive.read('transfer/datachannel.dll'))
    exports = lib.exports()
    if 'rtcRestartIce' not in exports:
        raise ValueError('ICE-capable transport missing')
    for obj in ['Host', 'Viewer', 'Transfer']:
        imports = Image(archive.read('transfer/AnkiDesk'+obj+'.exe')).imports()
        symbols = imports.get('datachannel.dll', set())
        if not {'rtcSetLocalDescription', 'rtcSetRemoteDescription', 'rtcCreatePeerConnection'} <= symbols:
            raise ValueError('Worker not linked to bundled RTC: '+obj)
        if not symbols <= exports or ('rtcRestartIce' in symbols) != (obj != 'Transfer'):
            raise ValueError('RTC export or desktop restart mismatch: '+obj)
        if any(name.startswith(('libdatachannel', 'vcruntime', 'msvcp', 'libssl', 'libcrypto')) for name in imports):
            raise ValueError('Unexpected external runtime in '+obj)
    system = {'advapi32.dll', 'bcrypt.dll', 'crypt32.dll', 'iphlpapi.dll', 'kernel32.dll', 'user32.dll', 'ws2_32.dll'}
    if any(name not in system and not name.startswith('api-ms-win-crt-') for name in lib.imports()):
        raise ValueError('Unexpected dependency of the RTC library')
