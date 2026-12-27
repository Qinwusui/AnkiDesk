"""Support offline checks of the Mac distribution preflight and ticket handling."""
from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from mac_signing import developer_team, notarize

IDENTITY = '0123456789ABCDEF0123456789ABCDEF01234567'
TEAM = 'A1B2C3D4E5'
SUBMISSION = '12345678-1234-4000-8000-000000000001'
ARCHIVE = Path('archive.zip')
TARGET = Path('App.app')


class MacSigning(unittest.TestCase):
    @patch('mac_signing.subprocess.check_output')
    def test_only_available_developer_id_application_is_accepted(self, lookup):
        for invalid in ('', '-', 'Apple Development'):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                developer_team(invalid)
        lookup.assert_not_called()
        for kind in ('Developer ID Installer', 'Apple Development'):
            lookup.return_value = f'  1) {IDENTITY} "{kind}: Example ({TEAM})"\n'
            with self.subTest(kind=kind), self.assertRaises(ValueError):
                developer_team(IDENTITY)
        lookup.return_value = f'  1) {IDENTITY} "Developer ID Application: Example ({TEAM})"\n'
        self.assertEqual(developer_team(IDENTITY.lower()), TEAM)
        with self.assertRaises(ValueError):
            developer_team('A'*40)

    @patch('mac_signing.subprocess.run')
    @patch('mac_signing.subprocess.check_output')
    def test_notary_requires_accepted_submission_before_stapling(self, submit, stapler):
        for result in ({'status': 'Accepted'}, {'id': 'invalid', 'status': 'Accepted'},
                       {'id': SUBMISSION, 'status': 'Invalid'}, {'id': SUBMISSION, 'status': 'In Progress'}):
            submit.return_value = json.dumps(result)
            with self.subTest(result=result), self.assertRaises(ValueError):
                notarize(ARCHIVE, TARGET, 'release')
        stapler.assert_not_called()

    @patch('mac_signing.subprocess.run')
    @patch('mac_signing.subprocess.check_output')
    def test_ticket_validation_failure_propagates(self, submit, stapler):
        submit.return_value = json.dumps({'id': SUBMISSION, 'status': 'Accepted'})
        stapler.side_effect = [None, subprocess.CalledProcessError(1, 'validate')]
        with redirect_stdout(StringIO()), self.assertRaises(subprocess.CalledProcessError):
            notarize(ARCHIVE, TARGET, 'release')
        self.assertEqual([call.args[0][1:] for call in stapler.call_args_list],
                         [['stapler', 'staple', TARGET], ['stapler', 'validate', TARGET]])


if __name__ == '__main__':
    unittest.main()
