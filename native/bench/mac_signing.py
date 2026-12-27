"""Sign native macOS candidates inside out, using an explicit Developer ID identity."""
import argparse
import json
import re
import subprocess
import uuid
from pathlib import Path

from mac_target import check_bundle

CODESIGN = '/usr/bin/codesign'
SECURITY = '/usr/bin/security'
XCRUN = '/usr/bin/xcrun'


def developer_team(identity):
    if not re.fullmatch(r'[0-9a-fA-F]{40}', identity or ''):
        raise ValueError('expected the 40-hex Developer ID Application identity from security find-identity')
    listing = subprocess.check_output([SECURITY, 'find-identity', '-v', '-p', 'codesigning'], text=True)
    match = re.search(fr'^\s*\d+\) {identity} "Developer ID Application: [^\n]+ \(([A-Z0-9]{{10}})\)"$',
                      listing, re.M | re.I)
    if not match:
        raise ValueError('the requested Developer ID Application identity is unavailable')
    return match[1].upper()


def sign(path, identity=None, *, executable=True):
    args = ['--timestamp=none'] if identity is None else ['--timestamp']
    if identity is not None and executable:
        args += ['--options', 'runtime']
    subprocess.run([CODESIGN, '--force', '--sign', identity or '-', *args, path], check=True)


def verify_signature(path, team, *, executable=False, deep=False):
    if not re.fullmatch(r'[A-Z0-9]{10}', team or ''):
        raise ValueError('malformed Developer ID team identifier')
    requirement = ('anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists '
                   'and certificate leaf[field.1.2.840.113635.100.6.1.13] exists '
                   f'and certificate leaf[subject.OU] = "{team}"')
    args = [CODESIGN, '--verify', '--strict', '-R='+requirement]
    if deep:
        args.append('--deep')
    subprocess.run([*args, path], check=True)
    info = subprocess.run([CODESIGN, '--display', '--verbose=4', path], check=True, text=True,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE).stderr
    if not re.search(r'^Timestamp=\S', info, re.M):
        raise ValueError('secure timestamp missing: '+path.name)
    if executable and not re.search(r'\bflags=0x[0-9a-f]+\([^)]*\bruntime\b', info):
        raise ValueError('hardened runtime missing: '+path.name)


def verify_bundle(app, team, *, helper=False):
    images = check_bundle(app, helper=helper)
    verify_signature(app, team, executable=True, deep=True)
    for name in images:
        if name.startswith('Resources/'):
            raise ValueError('executable code under Resources: '+name)
        verify_signature(app/'Contents'/name, team, executable=name.startswith('MacOS/'))


def validate_ticket(path):
    subprocess.run([XCRUN, 'stapler', 'validate', path], check=True)


def notarize(archive, target, profile):
    if not profile.strip():
        raise ValueError('expected a nonempty notarytool Keychain profile')
    result = json.loads(subprocess.check_output(
        [XCRUN, 'notarytool', 'submit', archive, '--keychain-profile', profile,
         '--wait', '--timeout', '15m', '--output-format', 'json'], text=True))
    if not isinstance(result, dict) or not isinstance(result.get('id'), str):
        raise ValueError('notarytool response is missing a submission ID')
    submission = uuid.UUID(result['id'])
    status = result.get('status')
    if status != 'Accepted':
        raise ValueError(f'Apple notarization for {archive.name} returned {status!r} ({submission})')
    print(f'Apple accepted {archive.name} ({submission})', flush=True)
    subprocess.run([XCRUN, 'stapler', 'staple', target], check=True)
    validate_ticket(target)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    preflight = commands.add_parser('identity')
    preflight.add_argument('identity')
    image = commands.add_parser('sign-image')
    image.add_argument('identity')
    image.add_argument('image', type=Path)
    check = commands.add_parser('verify')
    check.add_argument('team')
    check.add_argument('path', type=Path)
    check.add_argument('--helper', action='store_true')
    submit = commands.add_parser('notarize')
    submit.add_argument('profile')
    submit.add_argument('archive', type=Path)
    submit.add_argument('target', type=Path)
    ticket = commands.add_parser('validate-ticket')
    ticket.add_argument('target', type=Path)
    args = parser.parse_args()
    if args.action == 'identity':
        print(developer_team(args.identity))
    elif args.action == 'sign-image':
        team = developer_team(args.identity)
        sign(args.image, args.identity, executable=False)
        verify_signature(args.image, team)
    elif args.action == 'notarize':
        notarize(args.archive, args.target, args.profile)
    elif args.action == 'validate-ticket':
        validate_ticket(args.target)
    elif args.path.suffix == '.dmg':
        verify_signature(args.path, args.team)
    else:
        verify_bundle(args.path, args.team, helper=args.helper)
