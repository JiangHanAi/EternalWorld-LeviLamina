"""Check the exact contents of a pinned upstream recipe archive before extraction."""
from hashlib import sha256
from pathlib import Path
import sys
from zipfile import ZipFile


def verify(path, commit, expected):
    root = 'xmake-repo-' + commit + '/'
    entries = {}
    seen = set()
    with ZipFile(path) as package:
        for record in package.infolist():
            name = record.filename
            parts = name.rstrip('/').split('/')
            if (not name.startswith(root) or any(p in ('', '.', '..') for p in parts)
                    or '\\' in name or ':' in name or name.casefold() in seen
                    or (record.external_attr >> 16) & 0o170000 == 0o120000):
                raise ValueError('Unexpected recipe path')
            seen.add(name.casefold())
            if not record.is_dir():
                entries[name[len(root):]] = sha256(package.read(record)).hexdigest()
    lines = ''.join(f'{entries[name]}  {name}\n' for name in sorted(entries))
    if not entries or sha256(lines.encode()).hexdigest() != expected:
        raise ValueError('Upstream recipe files differ from the pinned source tree')


if __name__ == '__main__':
    source = Path(sys.argv[1])
    verify(source, sys.argv[2], sys.argv[3])
    print("Verified recipe tree. Archive SHA256", sha256(source.read_bytes()).hexdigest())
