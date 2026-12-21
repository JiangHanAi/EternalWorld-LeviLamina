"""Rehearse numbered migrations and restore paths on disposable, empty databases."""
from contextlib import closing
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory

MIGRATIONS = Path(__file__).resolve().parents[1] / 'migrations'


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def snapshot(db, version):
    check(db.execute('PRAGMA user_version').fetchone() == (version,), 'Unexpected user_version')
    check(db.execute('PRAGMA integrity_check').fetchall() == [('ok',)], 'Integrity check failed')
    check(not db.execute('PRAGMA foreign_key_check').fetchall(), 'Foreign key check failed')
    return db.execute('SELECT type, name, tbl_name, sql FROM sqlite_schema ORDER BY type, name').fetchall()


def exercise(folder, temp):
    steps = sorted(folder.glob('*.sql'))
    check(steps, f'No numbered SQL in {folder.name}')
    live = temp / 'test.sqlite3'
    with closing(sqlite3.connect(live, isolation_level=None)) as db, \
            closing(sqlite3.connect(':memory:', isolation_level=None)) as backup:
        db.execute('PRAGMA foreign_keys=ON')
        for index, path in enumerate(steps, 1):
            try:
                check(path.name.startswith(f'{index:03d}_'), 'Nonsequential migration')
                sql = 'BEGIN IMMEDIATE;\n' + path.read_text(encoding='utf-8-sig') + '\n'
                before = snapshot(db, index - 1)
                db.backup(backup)
                check(snapshot(backup, index - 1) == before, 'Backup mismatch')
                db.executescript(sql + 'ROLLBACK;')
                check(snapshot(db, index - 1) == before, 'Rollback mismatch')
                db.executescript(sql + 'COMMIT;')
                after = snapshot(db, index)
                backup.backup(db)
                check(snapshot(db, index - 1) == before, 'Restore mismatch')
                db.executescript(sql + 'COMMIT;')
                check(snapshot(db, index) == after, 'Reapplied schema differs')
            except (sqlite3.Error, RuntimeError) as error:
                raise RuntimeError(f'{folder.name}/{path.name}: {error}') from error
    with closing(sqlite3.connect(live.as_uri() + '?mode=ro', uri=True)) as reopened:
        check(snapshot(reopened, len(steps)) == after, 'Reopened schema differs')
    return len(steps)


def main():
    print('Migration rehearsal using Python SQLite', sqlite3.sqlite_version)
    total = 0
    for folder in sorted(MIGRATIONS.glob('JiangHuWorld*')):
        if folder.is_dir():
            with TemporaryDirectory() as temp:
                count = exercise(folder, Path(temp).resolve())
            print('PASS', folder.name, count)
            total += count
    check(total, 'No migrations found')
    print('PASS', total, 'schema migrations with rollback, restore, replay and reopen')


if __name__ == '__main__':
    main()
