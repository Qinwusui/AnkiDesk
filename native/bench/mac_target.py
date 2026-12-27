"""Reject macOS images whose CPU, platform or actual deployment floor disagrees with the bundle."""
import argparse
from collections import Counter
import mmap
import os
from pathlib import Path
import plistlib
import re
import struct
import subprocess as sp

MINIMUM = (Path(__file__).resolve().parents[1]/'macos-minimum.txt').read_text().strip()
CLIENT = {'AnkiDesk', 'AnkiDeskQt', 'AnkiDeskHost', 'AnkiDeskViewer', 'AnkiDeskTransfer'}


def version(text):
    if not isinstance(text,str) or not re.fullmatch(r'[1-9][0-9]*\.[0-9]+(?:\.[0-9]+)?',text):
        raise ValueError('invalid macOS deployment floor')
    parts = tuple(map(int,text.split('.')))
    return parts if len(parts)==3 else (*parts,0)


TARGET = version(MINIMUM)


def macho(data, start, end, kind, *, exact=False):
    # The shipping app is thin ARM64, including every Qt plugin. Read each
    # relocatable object too: a linker warning must not be the only gate.
    if end-start<32:
        raise ValueError('truncated Mach-O header')
    magic,cpu,subtype,filetype,count,size=struct.unpack_from('<6I',data,start)
    if (magic,cpu,subtype)!=(0xfeedfacf,0x100000c,0) or filetype not in kind:
        raise ValueError('unexpected architecture or Mach-O type')
    pos=start+32
    limit=pos+size
    if limit>end or count>size//8:
        raise ValueError('invalid load command area')
    found=None
    for _ in range(count):
        if pos+8>limit:
            raise ValueError('missing load command')
        cmd,length=struct.unpack_from('<II',data,pos)
        if length<8 or length%8 or pos+length>limit:
            raise ValueError('invalid load command')
        if cmd in (0x25,0x2f,0x30):
            raise ValueError('unexpected non-macOS deployment command')
        if cmd in (0x32,0x24):  # LC_BUILD_VERSION / LC_VERSION_MIN_MACOSX
            if found or length<(24 if cmd==0x32 else 16):
                raise ValueError('ambiguous deployment target')
            if cmd==0x32 and struct.unpack_from('<I',data,pos+8)[0]!=1:
                raise ValueError('not the macOS platform')
            packed=struct.unpack_from('<I',data,pos+(12 if cmd==0x32 else 8))[0]
            found=(packed>>16,(packed>>8)&255,packed&255)
        pos+=length
    if pos!=limit or not found or found[0]<11 or found>TARGET or (exact and found!=TARGET):
        raise ValueError(f'expected macOS {MINIMUM} ({"exact" if exact else "or earlier"}), got {found}')
    return found


def archive(path, *, exact=True):
    counts=Counter()
    with path.open('rb') as f,mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as data:
        if data[:8]!=b'!<arch>\n':
            raise ValueError('expected static archive: '+str(path))
        pos=8
        while pos<len(data):
            name=data[pos:pos+16].strip()
            if data[pos+58:pos+60]!=b'`\n':
                raise ValueError('bad archive member header')
            size=int(data[pos+48:pos+58])
            start=pos+60
            end=start+size
            pos=end+size%2
            if size<=0 or pos>len(data):
                raise ValueError('bad archive member size')
            if name.startswith(b'#1/'):
                n=int(name[3:])
                if not 0<n<=size:
                    raise ValueError('bad archive member name')
                name=data[start:start+n].rstrip(b'\0')
                start+=n
            if name in (b'/',b'//',b'__.SYMDEF',b'__.SYMDEF SORTED',b'__.SYMDEF_64',b'__.SYMDEF_64 SORTED'):
                continue
            try:
                counts[macho(data,start,end,{1},exact=exact)]+=1
            except ValueError as exc:
                raise ValueError(f'{path.name} {name!r}: {exc}') from exc
    if not counts:
        raise ValueError('empty archive')
    return counts


def check_bundle(app, *, helper=False):
    contents=app/'Contents'
    props=plistlib.loads((contents/'Info.plist').read_bytes())
    if props.get('LSMinimumSystemVersion')!=MINIMUM or 'LSMinimumSystemVersionByArchitecture' in props:
        raise ValueError('unexpected bundle deployment target')
    expected={'AnkiDeskUpgrade'} if helper else CLIENT
    main='AnkiDeskUpgrade' if helper else 'AnkiDesk'
    if props.get('CFBundleExecutable')!=main:
        raise ValueError('wrong bundle entry')
    seen=set()
    binaries={}
    for f in contents.rglob('*'):
        if f.is_symlink() or not f.is_file():
            continue
        if f.name=='Info.plist':
            info=plistlib.loads(f.read_bytes())
            if version(info.get('LSMinimumSystemVersion',MINIMUM))>TARGET or 'LSMinimumSystemVersionByArchitecture' in info:
                raise ValueError('incompatible nested bundle: '+str(f))
        entry=f.parent==contents/'MacOS'
        if not entry and not f.stat().st_mode & 0o111 and f.suffix != '.dylib':
            # Framework images might not have the executable bit after a copy.
            with f.open('rb') as stream:
                if stream.read(4) not in (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'):
                    continue
        data=f.read_bytes()
        # Linker object maps and compiler __FILE__ strings can include the
        # builder's home even with a clean dynamic library dependency list.
        prefixes={Path.home(),Path(__file__).resolve().parents[2]}
        if os.environ.get('ANKIDESK_WORK_DIR'):
            prefixes.add(Path(os.environ['ANKIDESK_WORK_DIR']).resolve())
        if any(os.fsencode(p)+b'/' in data for p in prefixes if p.is_absolute() and p!=Path('/')):
            raise ValueError('private build path in '+str(f.name))
        try:
            floor=macho(data,0,len(data),{2} if entry else {6,8},exact=entry)
        except ValueError as exc:
            raise ValueError(f'{f.name}: {exc}') from exc
        binaries[f.relative_to(contents).as_posix()]=floor
        if entry:
            seen.add(f.name)
    if seen!=expected:
        raise ValueError('wrong executable set: '+str(seen))
    if not helper:
        imports=sp.check_output(['/usr/bin/nm','-m','-u',contents/'MacOS'/main],text=True).splitlines()
        if any(' _pipe2 ' in line or (' _posix_spawn_file_actions_addchdir ' in line and
                                    'weak external' not in line) for line in imports):
            raise ValueError('strong reference to a newer OS function')
        if not any(' _posix_spawn_file_actions_addchdir_np ' in line for line in imports):
            raise ValueError('missing compatible child working-directory action')
    print(f'PASS ARM64 deployment floor: {app.name}, {len(binaries)} binaries, macOS {MINIMUM}')
    return binaries


if __name__=='__main__':
    ap=argparse.ArgumentParser()
    ap.add_argument('app',type=Path)
    ap.add_argument('--helper',action='store_true')
    ap.add_argument('--rtc',action='store_true')
    args=ap.parse_args()
    if args.rtc:
        checked = archive(args.app,exact=False)
        print(f'PASS deployment floor: {sum(checked.values())} WebRTC objects')
    else:
        check_bundle(args.app,helper=args.helper)
