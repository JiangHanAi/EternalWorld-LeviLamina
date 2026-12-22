"""Exercise the owner-facing CLI without a server, real account or release binaries."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
CLI = TOOLS / "owner_readiness.py"
PROFILE = "survival-clock-v1"


class SurvivalPreset(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.pkg = self.root / "download/Eternal"
        self.out = self.root / "overlay"
        self.write("manifest.json", (REPO / "packaging/Eternal/manifest.json").read_bytes())
        self.modules = json.loads((REPO / "config/modules.example.json").read_text())
        self.write("config/modules.example.json", self.modules)
        self.info = {"source_commit": "a" * 40, "plugin_name": "Eternal", "plugin_entry": "EternalHost.dll",
                     "survival_clock_profile": PROFILE}
        self.write("resources/build-info.json", self.info)
        for name in ["EternalHost.dll", *(m["path"] for m in self.modules["modules"])]:
            self.write(name, b"synthetic only")
    def write(self, relative, value):
        f = self.pkg / relative
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(value if isinstance(value, bytes) else json.dumps(value).encode())
    def call(self, *args, code=0):
        result = subprocess.run([sys.executable, "-B", str(CLI), "survival-preset",
                                 "--package", str(self.pkg), *map(str, args)],
                                capture_output=True, text=True, encoding="utf-8",
                                env=dict(os.environ, PYTHONIOENCODING="utf-8"))
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        self.assertNotIn("Traceback", result.stderr)
        return result
    def source(self):
        return {f.relative_to(self.pkg): f.read_bytes() for f in self.pkg.rglob("*") if f.is_file()}
    def test_plan_read_only_then_emit_two_configs(self):
        before = self.source()
        siblings = set(self.root.iterdir())
        self.assertEqual(json.loads(self.call().stdout)["启用且必需"], ["core", "presentation"])
        self.assertEqual(set(self.root.iterdir()), siblings)
        self.call("--dest", self.out)
        files = {f.relative_to(self.out).as_posix() for f in self.out.rglob("*") if f.is_file()}
        self.assertEqual(files, {"config/modules.json", "config/presentation/presentation.json"})
        mod = json.loads((self.out / "config/modules.json").read_text())["modules"]
        self.assertEqual({m["id"] for m in mod if m["enabled"]}, {"core", "presentation"})
        self.assertEqual({m["id"] for m in mod if m["required"]}, {"core", "presentation"})
        self.assertTrue(json.loads((self.out / "config/presentation/presentation.json").read_text())["player_clock_menu"])
        self.call("--dest", self.out, code=2)
        self.assertEqual(before, self.source())
    def test_live_or_dangerous_paths_refused(self):
        for dest in (self.pkg / "nested", self.pkg.parent, self.root / "mods" / "candidate",
                     self.root / "existing-server" / "candidate"):
            dest.parent.mkdir(exist_ok=True)
            if dest.parent.name == "existing-server":
                (dest.parent / "server.properties").touch()
            self.call("--dest", dest, code=2)
        self.write("config/core/core.json", b"private-value-no-echo")
        self.assertNotIn("private-value-no-echo", self.call("--dest", self.out, code=2).stderr)
        self.assertFalse(self.out.exists())
    def test_reject_old_and_isolated(self):
        del self.info["survival_clock_profile"]
        self.write("resources/build-info.json", self.info)
        self.call(code=2)
        self.info["source_commit"] = "58ff728c68fe85484296b03093dde28ecc6e7058"
        self.write("resources/build-info.json", self.info)
        self.call()
        self.info["isolated_validation"] = True
        self.write("resources/build-info.json", self.info)
        self.call("--dest", self.out, code=2)
        self.assertFalse(self.out.exists())
    def test_reject_missing_dll_alias_and_changed_policy(self):
        manifest = json.loads(json.dumps(self.modules))
        manifest["modules"][-1] = manifest["modules"][0]
        self.write("config/modules.example.json", manifest)
        self.call(code=2)
        self.modules["modules"][0]["enabled"] = 1
        self.write("config/modules.example.json", self.modules)
        self.call(code=2)
        self.modules["modules"][0]["enabled"] = True
        self.write("config/modules.example.json", self.modules)
        (self.pkg / "modules/EternalCommerce.dll").unlink()
        self.call(code=2)


if __name__ == "__main__":
    unittest.main()
