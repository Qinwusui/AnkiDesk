"""Offline tests for the combined desktop delivery boundaries."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from desktop_delivery import MAC, WIN, checksums, environments, freeze_source, publish


class DeliveryBoundary(unittest.TestCase):
    def test_distribution_names_match_the_installed_application(self):
        root = Path(__file__).resolve().parents[2]
        self.assertEqual((MAC, WIN), ('AnkiDesk-macos-arm64', 'AnkiDesk-windows-x64'))
        for platform, archive in [('macos', MAC), ('windows', WIN)]:
            self.assertIn(f'archive={archive}.zip', (root/f'scripts/{platform}/package.sh').read_text())
        self.assertIn('!define PRODUCT "AnkiDesk"', (root/'scripts/windows/setup.nsi').read_text())
        self.assertIn('L"AnkiDesk.lnk"', (root/'native/agent/login_windows.hpp').read_text())
        self.assertIn('"AnkiDesk.app"', (root/'scripts/macos/upgrade.mm').read_text())
        self.assertIn("'CFBundleDisplayName': 'AnkiDesk'", (root/'native/bench/mac_bundle.py').read_text())

    def test_preview_never_inherits_signing(self):
        values = {'ANKIDESK_WINDOWS_SIGNER': '/tmp/test-signer', 'ANKIDESK_MAC_SIGN_IDENTITY': 'x',
                  'ANKIDESK_MAC_NOTARY_PROFILE': 'fixture', 'JAVA_HOME': '/tmp/java', 'PYTHONPATH': '/tmp/modules'}
        with patch('desktop_delivery.developer_team') as team, patch('desktop_delivery.subprocess.run') as run:
            env, result = environments('preview', Path('/'), values)
        self.assertIsNone(result)
        self.assertFalse(values.keys() & env.keys())
        team.assert_not_called()
        run.assert_not_called()

    def test_signed_mode_requires_both_credential_sets_before_contact(self):
        with patch('desktop_delivery.subprocess.run') as run:
            with self.assertRaisesRegex(ValueError, 'ANKIDESK_SIGNTOOL_HOST'):
                environments('signed-candidate', Path('/'), {'ANKIDESK_MAC_SIGN_IDENTITY': 'f'*40,
                                                              'ANKIDESK_MAC_NOTARY_PROFILE': 'one-side'})
        run.assert_not_called()

    def test_signed_mode_uses_repo_signtool_adapter(self):
        values = dict(ANKIDESK_MAC_SIGN_IDENTITY='f'*40, ANKIDESK_MAC_NOTARY_PROFILE='notary',
                      ANKIDESK_SIGNTOOL_HOST='test.invalid', ANKIDESK_SIGNTOOL_PATH='sdk',
                      ANKIDESK_SIGNTOOL_THUMBPRINT='0'*40, ANKIDESK_SIGNTOOL_TIMESTAMP_URL='https://test.invalid/',
                      ANKIDESK_WINDOWS_SIGNER='/tmp/ignored')
        with patch('desktop_delivery.developer_team', return_value='A123456789'), patch('desktop_delivery.subprocess.run') as run:
            env, team = environments('signed-candidate', Path('/source'), values)
        self.assertEqual(team, 'A123456789')
        self.assertNotIn('ANKIDESK_WINDOWS_SIGNER', env)
        self.assertEqual(run.call_count, 2)
        self.assertEqual(run.call_args_list[0].args[0][1:4], ['notarytool','history','--keychain-profile'])
        self.assertEqual(run.call_args.args[0], [Path('/source/scripts/windows/sign-with-signtool.py'), 'preflight'])

    def test_checksums_require_exact_inventory_and_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            image = root/'artifact.exe'
            image.write_bytes(b'content')
            digest = hashlib.sha256(b'content').hexdigest()
            sums = root/'SHA256SUMS'
            line = f'{digest}  artifact.exe\n'
            sums.write_text(line, encoding='ascii')
            self.assertEqual(checksums(root, ('artifact.exe',)), {'artifact.exe': digest})
            for content in [line+line, '', f'{digest}  ../artifact.exe\n', f'{digest}  artifact.zip\n']:
                sums.write_text(content, encoding='ascii')
                with self.subTest(content=content), self.assertRaises(ValueError):
                    checksums(root, ('artifact.exe',))
            sums.write_text(line, encoding='ascii')
            image.write_bytes(b'wrong')
            with self.assertRaisesRegex(ValueError, 'mismatch'):
                checksums(root, ('artifact.exe',))

    def test_snapshot_includes_only_desktop_build_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()/'repo'
            root.mkdir()
            snapshot = root.parent/'snapshot'
            git = lambda *args: subprocess.run(['git', *args], cwd=root, check=True, stdout=subprocess.DEVNULL,
                                                stderr=subprocess.DEVNULL)
            git('init', '-q')
            for name in ['native/bench/preview_release.py', 'scripts/macos/package.sh', 'scripts/windows/package.sh', 'server/main.go']:
                target = root/name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(name)
            git('add', '.')
            git('-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'fixture')
            entry = root/'scripts/macos/package.sh'
            entry.chmod(0o755)
            entry.write_text('uncommitted build content')
            head, inventory = freeze_source(root, snapshot)
            self.assertRegex(head, '^[a-f0-9]+$')
            self.assertNotIn('server/main.go', inventory)
            self.assertEqual((snapshot/'scripts/macos/package.sh').read_text(), 'uncommitted build content')
            self.assertTrue(os.access(snapshot/'scripts/macos/package.sh', os.X_OK))
            (root/'native/outside').symlink_to(root/'server/main.go')
            with self.assertRaisesRegex(ValueError, 'symbolic link'):
                freeze_source(root, root.parent/'other')

    @unittest.skipUnless(sys.platform == 'darwin', 'uses the native publication primitive')
    def test_publication_never_replaces_an_existing_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, target = root/'staging', root/'delivery'
            source.mkdir()
            (source/'manifest').touch()
            target.mkdir()
            with self.assertRaises(FileExistsError):
                publish(source, target)
            self.assertTrue((source/'manifest').is_file())
            self.assertEqual(list(target.iterdir()), [])
            target.rmdir()
            publish(source, target)
            self.assertTrue((target/'manifest').is_file())
            self.assertFalse(source.exists())


if __name__ == '__main__':
    unittest.main()
