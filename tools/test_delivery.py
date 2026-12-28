"""Synthetic packaging-boundary test: only a standard ZIP, checksum and evidence escape."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from zipfile import ZipFile

from prepare_delivery import ROOT, expected_entries, stage_delivery

COMMIT = 'a' * 40


class DeliveryTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.dist = self.root / 'dist'
        self.dist.mkdir()
        self.output = self.dist / 'delivery'
        self.archive = self.dist / f'EternalWorld-{COMMIT}-windows-x64.zip'
        self.checksum = self.archive.with_suffix('.zip.sha256')
        self.evidence = self.root / 'test-manifest.json'
        suites = json.loads((ROOT / 'tools/test-suites.json').read_text())['suites']
        self.report = {'source_commit': COMMIT, 'workflow_run_id': '17', 'workflow_run_attempt': '1',
                       'suites': [{'suite': k, 'classification': v, 'result': 'PASS'} for k, v in suites.items()]}
        self.info = {'source_commit': COMMIT}
        self.entries = expected_entries()
        self.core = json.loads((ROOT / 'config/core.example.json').read_text())
        self.write_fixture()

    def write_fixture(self):
        self.evidence.write_text(json.dumps(self.report))
        with ZipFile(self.archive, 'w') as z:
            for name in sorted(self.entries):
                if name.endswith('.dll'):
                    data = b'MZsynthetic fixture (not a real DLL)'
                elif name.endswith('/build-info.json'):
                    data = json.dumps(self.info).encode()
                elif name == 'Eternal/manifest.json':
                    data = (ROOT / 'packaging/Eternal/manifest.json').read_bytes()
                elif name == 'Eternal/config/modules.example.json':
                    data = (ROOT / 'config/modules.example.json').read_bytes()
                elif name == 'Eternal/config/core/core.example.json':
                    data = json.dumps(self.core).encode()
                else:
                    data = b'synthetic fixture'
                z.writestr(name, data)
        self.checksum.write_text(hashlib.sha256(self.archive.read_bytes()).hexdigest() + '  ' + self.archive.name + '\n')

    def stage(self):
        stage_delivery(self.dist, self.evidence, self.output, COMMIT, '17', '1')

    def test_single_download_with_dev_siblings(self):
        for p in ('isolated', 'validation'):
            (self.dist / p).mkdir()
            (self.dist / p / 'test.dll').write_bytes(b'MZfixture')
        self.stage()
        self.assertEqual({p.name for p in self.output.iterdir()}, {self.archive.name, self.checksum.name, 'test-manifest.json'})
        self.assertEqual((self.output / self.archive.name).read_bytes(), self.archive.read_bytes())
        self.assertEqual((self.output / 'test-manifest.json').read_bytes(), self.evidence.read_bytes())
        with self.assertRaisesRegex(ValueError, 'fresh'):
            self.stage()

    def test_bad_checksum(self):
        self.checksum.write_text('bad')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            self.stage()

    def test_mismatched_evidence(self):
        self.report['workflow_run_id'] = '18'
        self.write_fixture()
        with self.assertRaisesRegex(ValueError, 'different run'):
            self.stage()

    def test_failed_suite(self):
        self.report['suites'][0]['result'] = 'FAIL'
        self.write_fixture()
        with self.assertRaisesRegex(ValueError, 'Unverified suite'):
            self.stage()

    def test_substituted_development_dll(self):
        self.entries.remove('Eternal/modules/EternalCore.dll')
        self.entries.add('Eternal/modules/EternalCoreValidation.dll')
        self.write_fixture()
        with self.assertRaisesRegex(ValueError, '53 allowed paths'):
            self.stage()

    def test_development_info(self):
        self.info['isolated_validation'] = True
        self.write_fixture()
        with self.assertRaisesRegex(ValueError, 'development-only'):
            self.stage()

    def test_unsafe_core(self):
        self.core['developmentValidation'] = True
        self.write_fixture()
        with self.assertRaisesRegex(ValueError, 'Unsafe public'):
            self.stage()


if __name__ == '__main__':
    unittest.main(verbosity=2)
