"""Stage the one public CI download, after production and isolation tests pass."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import tempfile
from zipfile import ZipFile

from prepare_isolated import HOST_DLL, MODULE_PATHS, PLUGIN, require

ROOT = Path(__file__).resolve().parents[1]


def expected_entries():
    paths = {HOST_DLL, *MODULE_PATHS.values(), 'manifest.json',
             'config/modules.example.json', 'config/core/core.example.json',
             'LICENSE', 'NOTICE', 'THIRD_PARTY_NOTICES.md', 'resources/build-info.json'}
    paths.update(p.relative_to(ROOT).as_posix() for p in (ROOT / 'third_party/licenses').rglob('*') if p.is_file())
    prefix = 'resources/EternalFenghua/'
    paths.add(prefix + 'manifest.json')
    for style in ('breeze', 'ember', 'frost', 'gold', 'ink', 'sakura'):
        paths.update((prefix + f'particles/eternal_fenghua_{style}.json',
                      prefix + f'textures/eternal_fenghua/{style}.png'))
    return {PLUGIN + '/' + p for p in paths}


def stage_delivery(dist, evidence, output, commit, run_id, attempt):
    require(re.fullmatch('[0-9a-f]{40}', commit) is not None, 'Invalid source commit')
    archive = dist / f'EternalWorld-{commit}-windows-x64.zip'
    checksum = archive.with_suffix('.zip.sha256')
    require(archive.is_file() and checksum.is_file(), 'Standard archive/checksum absent')
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    require(checksum.read_text(encoding='ascii').strip() == digest + '  ' + archive.name,
            'Standard ZIP checksum mismatch')
    report = json.loads(evidence.read_text(encoding='utf-8-sig'))
    require(report.get('source_commit') == commit and str(report.get('workflow_run_id')) == str(run_id)
            and str(report.get('workflow_run_attempt')) == str(attempt), 'Test evidence belongs to a different run')
    suites = json.loads((ROOT / 'tools/test-suites.json').read_text(encoding='utf-8'))['suites']
    for name, classification in suites.items():
        rows = [r for r in report['suites'] if r.get('suite') == name]
        require(len(rows) == 1 and rows[0].get('result') == 'PASS' and rows[0].get('classification') == classification,
                f'Unverified suite: {name}')
    with ZipFile(archive) as z:
        names = z.namelist()
        require(len(names) == 53 and set(names) == expected_entries(), 'Production archive must contain exactly the 53 allowed paths')
        require(z.testzip() is None, 'Corrupt production archive')
        for name in names:
            if name.endswith('.dll'):
                with z.open(name) as stream:
                    require(stream.read(2) == b'MZ', f'Invalid DLL: {name}')
        manifest = json.loads(z.read(PLUGIN + '/manifest.json').decode('utf-8-sig'))
        info = json.loads(z.read(PLUGIN + '/resources/build-info.json').decode('utf-8-sig'))
        require(manifest.get('name') == PLUGIN and manifest.get('entry') == HOST_DLL and manifest.get('type') == 'native',
                'Wrong production plugin')
        require(info.get('source_commit') == commit and 'isolated_validation' not in info and 'validation_modules' not in info,
                'Mismatched or development-only build info')
        modules = json.loads(z.read(PLUGIN + '/config/modules.example.json').decode('utf-8-sig'))['modules']
        require([x['id'] for x in modules] == list(MODULE_PATHS)
                and all(x['path'] == MODULE_PATHS[x['id']] and x['required'] == x['enabled'] == (x['id'] == 'core') for x in modules),
                'Unsafe or incomplete public module configuration')
        core = json.loads(z.read(PLUGIN + '/config/core/core.example.json').decode('utf-8-sig'))
        require(core.get('developmentValidation') is False and core.get('validatedAssets') is False and core.get('ownerXuid') == '',
                'Unsafe public asset/owner configuration')
    require(not output.exists() and not output.is_symlink() and output.parent.is_dir(), 'Delivery directory must be fresh')
    # The isolated ZIPs, developer DLLs and logs never enter this directory.
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        staging = Path(staging)
        for source, name in ((archive, archive.name), (checksum, checksum.name), (evidence, 'test-manifest.json')):
            shutil.copyfile(source, staging / name)
        output.mkdir()
        for path in staging.iterdir():
            path.rename(output / path.name)
    print(f'PASS single standard delivery: 9 DLLs / 53 inputs, SHA256 {digest}, one evidence manifest')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--commit', required=True)
    parser.add_argument('--run-id', required=True)
    parser.add_argument('--attempt', required=True)
    a = parser.parse_args()
    stage_delivery(ROOT / 'dist', ROOT / 'artifacts/ci/test-manifest.json', ROOT / 'dist/delivery',
                   a.commit, a.run_id, a.attempt)


if __name__ == '__main__':
    main()
