#!/usr/bin/env python3
"""ME1-NX (2026-12-30): your files to the Switch's SD card over FTP (ftpd running on the console, no game running).

    python3 tools/me2nx_upload.py --host <the address ftpd shows> [--port 5000] [--remote /switch/me2-nx] FROM[=TO] ...

FROM: a file or a folder; TO: its place below --remote (default: its own name). Example, the game, the DLC and the port:

    python3 tools/me2nx_upload.py --host <address> assets/game_root out/dlc_sd/switch/me2-nx/me2 \\
        out/sd/switch/me2-nx/me2.nro

Writes only below --remote and deletes nothing. A file that is there with the same size is skipped (so a second run goes
on where the first stopped), except with --force. --verify reads the files named (not the folders) back and compares
them. Files macOS adds (._*, .DS_Store) are never sent. At the end every size is compared with the card's.
Progress: out/upload.log, shown by tools/mac/progress.sh.
"""
import argparse
import ftplib
import hashlib
import os
import posixpath
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Card:
    def __init__(self, host, port):
        self.host, self.port, self.ftp = host, port, None

    def connect(self):
        self.close()
        self.ftp = ftplib.FTP()
        self.ftp.connect(self.host, self.port, timeout=60)
        self.ftp.login()
        self.ftp.voidcmd('TYPE I')

    def close(self):
        if self.ftp:
            try:
                self.ftp.close()
            except OSError:
                pass
        self.ftp = None

    def again(self, what, tries=6):
        """what(ftp), with a new connection after a network error."""
        for n in range(tries):
            try:
                if not self.ftp:
                    self.connect()
                return what(self.ftp)
            except ftplib.error_perm:
                raise
            except (OSError, EOFError, ftplib.Error) as e:
                if isinstance(e, ftplib.error_temp) and 'No such file' in str(e):
                    raise ftplib.error_perm(str(e)) from e  # ftpd's answer for what is not there (450)
                self.close()
                if n == tries - 1:
                    raise
                print(f'connection lost ({e}): trying again', flush=True)
                time.sleep(3 * (n + 1))

    def sizes(self, folder):
        """name -> size (None for a folder) of a folder of the card; None when it is not there."""
        def run(ftp):
            lines = []
            ftp.retrlines('LIST ' + folder, lines.append)
            out = {}
            for l in lines:
                f = l.split(None, 8)
                if len(f) == 9 and f[8] not in ('.', '..'):
                    out[f[8]] = None if l[0] == 'd' else int(f[4])
            return out
        try:
            return self.again(run)
        except ftplib.error_perm:
            return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--host', required=True)
    ap.add_argument('--port', type=int, default=5000)
    ap.add_argument('--remote', default='/switch/me2-nx')
    ap.add_argument('--force', action='store_true', help='send the files that are there with the same size too')
    ap.add_argument('--verify', action='store_true', help='send the single files whatever is there, read them back and compare them')
    ap.add_argument('--log', default=os.path.join(ROOT, 'out', 'upload.log'))
    ap.add_argument('what', nargs='+')
    a = ap.parse_args()
    remote = posixpath.normpath(a.remote)
    if not remote.startswith('/') or remote == '/' or '..' in remote.split('/'):
        sys.exit('--remote: a folder of the card, from its root')

    files, single = [], []  # (local, remote, size)
    for w in a.what:
        src, _, to = w.partition('=')
        src = src.rstrip('/')
        to = to or os.path.basename(src)
        if to.startswith('/') or '..' in to.split('/'):
            sys.exit(f'{w}: the place must be below {remote}')
        if os.path.isfile(src):
            files.append((src, posixpath.join(remote, to), os.path.getsize(src)))
            single.append(files[-1])
        elif os.path.isdir(src):
            for folder, dirs, names in os.walk(src):
                dirs[:] = sorted(d for d in dirs if d != '$SystemUpdate')
                for n in sorted(names):
                    if n.startswith('._') or n == '.DS_Store':
                        continue
                    p = os.path.join(folder, n)
                    rel = os.path.relpath(p, src).replace(os.sep, '/')
                    files.append((p, posixpath.join(remote, to, rel), os.path.getsize(p)))
        else:
            sys.exit(f'{src}: not there')

    log = open(a.log, 'w', encoding='utf-8')

    def say(text):
        print(text, file=log, flush=True)

    card = Card(a.host, a.port)
    card.connect()
    folders = sorted({posixpath.dirname(f[1]) for f in files})
    there = {f: card.sizes(f) for f in folders}
    made = set()

    def make(folder):
        if folder in made or folder in ('', '/'):
            return
        if there.get(folder) is None:
            make(posixpath.dirname(folder))
            try:
                card.again(lambda ftp: ftp.mkd(folder))
            except ftplib.error_perm:
                pass  # it is there
        made.add(folder)

    def same(f):
        return (there.get(posixpath.dirname(f[1])) or {}).get(posixpath.basename(f[1])) == f[2]

    # ME2-NX (2026-12-31): two builds of the NRO can have the same size: with --verify a single file is always sent.
    always = {f[1] for f in single} if a.verify else set()
    todo = [f for f in files if a.force or f[1] in always or not same(f)]
    total, done, start, last = sum(f[2] for f in todo), 0, time.time(), 0.0
    print(f'{len(files)} files, {len(files) - len(todo)} already there; {len(todo)} to send, {total / 1e6:.0f} MB', flush=True)

    def show(index, sent, final=False):
        nonlocal last
        now = time.time()
        if not final and now - last < 2:
            return
        last = now
        speed = (done + sent) / max(now - start, 0.1)
        left = (total - done - sent) / max(speed, 1)
        percent = 100 * (done + sent) / total if total else 100
        say(f'{percent:5.1f}%  {(done + sent) / 1e6:.0f} of {total / 1e6:.0f} MB, file {index} of {len(todo)}, '
            f'{speed / 1e6:.1f} MB/s, about {left / 60:.0f} min left')

    for i, f in enumerate(todo, 1):
        make(posixpath.dirname(f[1]))

        def send(ftp):
            sent = 0

            def count(block):
                nonlocal sent
                sent += len(block)
                show(i, sent)
            with open(f[0], 'rb') as h:
                ftp.storbinary('STOR ' + f[1], h, blocksize=1 << 18, callback=count)
        card.again(send)
        done += f[2]
        show(i, 0, i == len(todo))

    say('checking the sizes on the card')
    there = {f: card.sizes(f) for f in folders}
    bad = [f for f in files if not same(f)]
    if a.verify:
        for f in single:
            say(f'reading {posixpath.basename(f[1])} back')
            h = hashlib.sha256()
            card.again(lambda ftp: ftp.retrbinary('RETR ' + f[1], h.update, blocksize=1 << 18))
            with open(f[0], 'rb') as l:
                if hashlib.file_digest(l, 'sha256').hexdigest() != h.hexdigest() and f not in bad:
                    bad.append(f)
    card.close()
    for f in bad[:20]:
        print('NOT THE SAME:', f[1])
    text = f'{len(files) - len(bad)} of {len(files)} files are right on the card, {len(bad)} are not; ' \
           f'{total / 1e6:.0f} MB in {(time.time() - start) / 60:.1f} min'
    say('done: ' + text)
    print(text)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
