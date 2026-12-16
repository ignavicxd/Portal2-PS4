#!/usr/bin/env python3
"""PS4 fork: uploads files or folders to the console over GoldHEN's FTP server
(port 2121), resumable: a remote file with the local size is skipped, and a
dropped connection is retried. Python standard library only, so it runs on
Windows directly against the game copy (also used by tools/ps4/install.py,
task T044).

    python tools/ps4/ftp_upload.py HOST LOCAL REMOTE_DIR [LOCAL REMOTE_DIR ...]

LOCAL is a file (uploaded into REMOTE_DIR) or a folder (its contents go to
REMOTE_DIR, recursively). Progress lines go to stdout.
"""
import ftplib
import os
import sys
import time
from pathlib import Path

PORT = 2121
BLOCK = 1 << 20
RETRIES = 5


class Uploader:
    def __init__(self, host, port=PORT):
        self.host, self.port = host, port
        self.ftp = None
        self.made = set()
        self.sent = self.skipped = 0
        self.started = time.time()

    def connect(self):
        if self.ftp:
            try:
                self.ftp.close()
            except OSError:
                pass
        self.ftp = ftplib.FTP()
        self.ftp.connect(self.host, self.port, timeout=60)
        self.ftp.login()
        self.ftp.voidcmd('TYPE I')

    def makedirs(self, remote):
        parts = [p for p in remote.split('/') if p]
        path = ''
        for part in parts:
            path += '/' + part
            if path in self.made:
                continue
            try:
                self.ftp.mkd(path)
            except ftplib.error_perm:
                pass   # exists
            self.made.add(path)

    def remote_size(self, remote):
        try:
            return self.ftp.size(remote)
        except ftplib.error_perm:
            return None

    def upload_file(self, local, remote):
        size = local.stat().st_size
        for attempt in range(RETRIES):
            try:
                if self.ftp is None:
                    self.connect()
                self.makedirs(remote.rsplit('/', 1)[0])
                if self.remote_size(remote) == size:
                    self.skipped += size
                    return
                with open(local, 'rb') as f:
                    self.ftp.storbinary(f'STOR {remote}', f, BLOCK)
                if self.remote_size(remote) != size:
                    raise OSError(f'size mismatch after upload: {remote}')
                self.sent += size
                return
            except (OSError, EOFError, ftplib.Error) as error:
                print(f'  retry {attempt + 1}/{RETRIES} for {remote}: {error}', flush=True)
                self.ftp = None
                time.sleep(2 + 3 * attempt)
        raise SystemExit(f'giving up on {remote}')

    def progress(self, done, total, name):
        elapsed = max(time.time() - self.started, 1e-3)
        rate = self.sent / elapsed / 1e6
        print(f'  {done / 1e9:6.2f}/{total / 1e9:.2f} GB  {rate:5.1f} MB/s  {name}', flush=True)


def plan(local, remote_dir):
    local = Path(local)
    if local.is_file():
        return [(local, f'{remote_dir.rstrip("/")}/{local.name}')]
    items = []
    for root, _, files in os.walk(local):
        for name in sorted(files):
            path = Path(root) / name
            relative = path.relative_to(local).as_posix()
            items.append((path, f'{remote_dir.rstrip("/")}/{relative}'))
    return items


def main(argv):
    if len(argv) < 3 or len(argv) % 2 == 0:
        sys.exit(__doc__)
    host, pairs = argv[0], argv[1:]
    items = []
    for i in range(0, len(pairs), 2):
        # Guards against a missing REMOTE_DIR shifting the pairs (local paths as remote dirs).
        if not pairs[i + 1].startswith('/') or ':' in pairs[i + 1]:
            sys.exit(f'remote dir must be an absolute console path, got {pairs[i + 1]!r}\n\n{__doc__}')
        items += plan(pairs[i], pairs[i + 1])
    total = sum(p.stat().st_size for p, _ in items)
    print(f'{len(items)} files, {total / 1e9:.2f} GB to {host}:{PORT}', flush=True)
    uploader = Uploader(host)
    done, next_report = 0, 0
    for path, remote in items:
        uploader.upload_file(path, remote)
        done += path.stat().st_size
        if done >= next_report or done == total:
            uploader.progress(done, total, remote)
            next_report = done + 250 * 1000 * 1000
    print(f'done: {uploader.sent / 1e9:.2f} GB sent, {uploader.skipped / 1e9:.2f} GB already there, '
          f'{(time.time() - uploader.started) / 60:.1f} min', flush=True)


if __name__ == '__main__':
    main(sys.argv[1:])
