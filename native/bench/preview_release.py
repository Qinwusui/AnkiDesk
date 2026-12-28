"""Build inputs for the native preview, never read from the user's installation."""
VERSION = '0.2.15'
BUILD = '16'
PREDECESSOR = '0.2.14'
# This is the first community build. Fail closed on replacement of any older installation.
# Set these to verified community package digests before the next offline upgrade.
MAC_BASE = '0' * 64
WIN_BASE = '0' * 64
WIN_UNINSTALL = '0' * 64
# A second upgrade must not consume or overwrite the older rollback slot.
MAC_BACKUP = 'AnkiDesk.rollback-' + PREDECESSOR
WIN_BACKUP = '.previous-' + PREDECESSOR
