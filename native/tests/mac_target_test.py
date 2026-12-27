"""Counterexamples for shipping on a host newer than the supported macOS floor."""
from pathlib import Path
import plistlib
import struct
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from mac_target import archive, check_bundle, macho, MINIMUM, TARGET, version


def image(*,cpu=0x100000c,platform=1,kind=1,floor=TARGET,extra=b''):
    packed=(floor[0]<<16)|(floor[1]<<8)|floor[2]
    command=struct.pack('<6I',0x32,24,platform,packed,27<<16,0)
    return struct.pack('<8I',0xfeedfacf,cpu,0,kind,1+int(bool(extra)),len(command)+len(extra),0,0)+command+extra


def member(payload):
    name=b'fixture.o'
    return b'#1/9'.ljust(48)+str(len(name)+len(payload)).encode().ljust(10)+b'`\n'+name+payload+b'\n'


class MacTarget(unittest.TestCase):
    def test_new_sdk_does_not_require_its_os(self):
        blob=image()
        self.assertEqual(macho(blob,0,len(blob),{1},exact=True),TARGET)
        for bad in (image(cpu=0x1000007),image(platform=2),image(kind=2),image(floor=(27,0,0)),
                    image(floor=(14,0,1)),image(extra=struct.pack('<4I',0x24,16,14<<16,27<<16)),
                    image(extra=struct.pack('<4I',0x25,16,14<<16,27<<16)),blob[:-1],blob[:12]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                macho(bad,0,len(bad),{1})
        for floor in ('', '14', '14.x','14.0beta',14,None):
            with self.assertRaises(ValueError):
                version(floor)

    def test_every_archive_member_is_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            lib=Path(tmp)/'test.a'
            good=b'!<arch>\n'+member(image())
            older=member(image(floor=(12,0,0)))
            lib.write_bytes(good+older)
            self.assertEqual(sum(archive(lib,exact=False).values()),2)
            with self.assertRaises(ValueError):
                archive(lib)
            for suffix in (b'broken',member(image(floor=(26,0,0))),member(image(platform=2)),older[:-4]):
                lib.write_bytes(good+suffix)
                with self.assertRaises(ValueError):
                    archive(lib,exact=False)

    def test_label_cannot_hide_newer_code(self):
        with tempfile.TemporaryDirectory() as tmp:
            app=Path(tmp)/'Upgrade.app'
            c=app/'Contents'
            (c/'MacOS').mkdir(parents=True)
            helper=c/'MacOS/AnkiDeskUpgrade'
            helper.write_bytes(image(kind=2))
            info=dict(LSMinimumSystemVersion=MINIMUM,CFBundleExecutable=helper.name)
            (c/'Info.plist').write_bytes(plistlib.dumps(info))
            self.assertEqual(len(check_bundle(app,helper=True)),1)
            for patch in (dict(LSMinimumSystemVersion='27.0'),dict(LSMinimumSystemVersionByArchitecture={'arm64':'27.0'})):
                (c/'Info.plist').write_bytes(plistlib.dumps(info|patch))
                with self.assertRaises(ValueError):
                    check_bundle(app,helper=True)
            (c/'Info.plist').write_bytes(plistlib.dumps(info))
            helper.write_bytes(image(kind=2,floor=(27,0,0)))
            with self.assertRaises(ValueError):
                check_bundle(app,helper=True)
            helper.write_bytes(image(kind=2))
            (c/'Frameworks').mkdir()
            (c/'Frameworks/UserInterface').write_bytes(image(kind=6,floor=(15,0,0)))
            with self.assertRaises(ValueError):
                check_bundle(app,helper=True)


if __name__=='__main__':
    unittest.main()
