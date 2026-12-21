"""Synthetic fixtures only; never inspect an installed BDS instance or process during tests."""
import contextlib
import io
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest import mock

import owner_readiness as ops


class OwnerReadiness(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.home = Path(self.tmp.name)
        self.server = self.home / "test-server"
        self.plugin = self.server / ops.PLUGIN
        self.snap = self.home / "snapshot"
        def put(relative, data=b"dummy"):
            f = self.server / relative
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(data)
            return f
        self.put = put
        put("bedrock_server_mod.exe")
        put("server.properties", b"level-name=Synthetic\n")
        put("worlds/Synthetic/level.dat")
        put("worlds/Synthetic/db/CURRENT", b"fixture world")
        put("mods/Eternal/manifest.json", json.dumps({
            "name":"Eternal","entry":"EternalHost.dll","type":"native","platform":"server"
        }).encode())
        put("mods/Eternal/resources/build-info.json", json.dumps({
            "source_commit":"d"*40, "plugin_name":"Eternal", "plugin_entry":"EternalHost.dll",
            "levilamina":"26.60.14"
        }).encode())
        put("mods/LeviLamina/manifest.json", b'{"version":"26.60.14"}')
        put("mods/Eternal/EternalHost.dll")
        put("mods/Eternal/modules/EternalCore.dll")
        put("mods/Eternal/config/modules.json", json.dumps({"modules":[{
            "id":"core","path":"modules/EternalCore.dll","enabled":True,"required":True
        }]}).encode())
        put("mods/Eternal/data/world/remains.sqlite3", b"opaque auxiliary fixture")
        put("server-secret-not-in-scope", b"not copied")

    def take(self):
        ops.snapshot(self.server, self.snap, True, lambda: None)

    def test_health_and_privacy(self):
        self.put("mods/Eternal/config/core/core.json", b'{"ownerXuid":"12345678901234"}')
        self.put("mods/Eternal/config/presentation/presentation.json", b'{"player_clock_menu":true}')
        report = ops.health(self.server)
        self.assertEqual(report["已配置启用（不等于已加载）"], ["core"])
        self.assertEqual(report["普通钟配置"], "未启用")
        self.assertNotIn("12345678901234", json.dumps(report))
        self.assertEqual(report["检查提示"], [])
        self.put("mods/Eternal/config/core/core.json", b'{"ownerXuid":""}')
        self.assertTrue(ops.health(self.server)["检查提示"])

    def test_reject_bad_or_traversing_module_path(self):
        cfg = self.plugin / "config/modules.json"
        data = json.loads(cfg.read_text())
        data["modules"][0]["path"] = "../other.dll"
        cfg.write_text(json.dumps(data))
        with self.assertRaises(ValueError):
            ops.health(self.server)

    def test_roundtrip_and_scope(self):
        self.take()
        _, manifest = ops.verify(self.snap)
        result = self.home / "restored"
        ops.restore(self.snap, result)
        self.assertEqual(ops.scan(result), manifest)
        self.assertFalse((result / "server-secret-not-in-scope").exists())
        self.assertFalse((result / "bedrock_server_mod.exe").exists())
        other = self.home / "other-server"; other.mkdir(); (other / "server.properties").touch()
        for dest in (result, self.server, self.snap / "inner", self.server / "new", other / "stage"):
            with self.assertRaises(ValueError):
                ops.restore(self.snap, dest)

    def test_wrong_configured_world_not_an_acceptable_backup(self):
        self.put("server.properties", b"level-name=MissingWorld")
        with self.assertRaises(ValueError):
            self.take()
        self.assertFalse(self.snap.exists())

    def test_refuse_live_and_changed_source(self):
        with self.assertRaises(ValueError):
            ops.snapshot(self.server, self.snap, False, lambda: None)
        with self.assertRaises(ValueError):
            ops.snapshot(self.server, self.snap, True, lambda: ops.require(False, "live"))
        self.assertFalse(self.snap.exists())
        copier = ops.copy_entries
        def change(source, target, entries):
            copier(source, target, entries)
            (self.server / "worlds/Synthetic/level.dat").write_bytes(b"changed!")
        with mock.patch.object(ops, "copy_entries", change), self.assertRaises(ValueError):
            self.take()
        self.assertTrue((self.snap / ops.PENDING).exists())
        with self.assertRaises(ValueError):
            ops.verify(self.snap)

    def test_refuse_tampered_files_and_manifest_path(self):
        self.take()
        target = self.snap / "payload/worlds/Synthetic/level.dat"
        target.write_bytes(b"truncated")
        with self.assertRaises(ValueError):
            ops.verify(self.snap)
        target.write_bytes(b"dummy")
        meta = self.snap / "snapshot.json"
        info = json.loads(meta.read_bytes())
        info["entries"]["../not-allowed.txt"] = [0, "x"]
        meta.write_text(json.dumps(info))
        with self.assertRaises(ValueError):
            ops.restore(self.snap, self.home / "extra")
        self.assertFalse((self.home / "extra").exists())

    def test_snapshot_counters_read_wal_without_source_writes(self):
        self.take()
        payload = self.snap / "payload"
        missing = ops.queue_counts(payload)
        self.assertTrue(all("未知" in s for s in missing.values()))
        folder = payload / ops.PLUGIN / "data/commerce"; folder.mkdir(parents=True)
        c = sqlite3.connect(folder / "commerce.sqlite3")
        try:
            self.assertEqual(c.execute("PRAGMA journal_mode=WAL").fetchone()[0], "wal")
            c.execute("PRAGMA wal_autocheckpoint=0")
            c.execute("CREATE TABLE delivery_requests(status TEXT)")
            c.executemany("INSERT INTO delivery_requests VALUES(?)", [("reconciling",),("pending",),("reconciling",)])
            c.commit()
            original = ops.scan(payload)
            report = ops.queue_counts(payload)
            self.assertEqual(report["交付待核对"], 2)
            self.assertEqual(original, ops.scan(payload))
        finally:
            c.close()
        m = payload / ops.PLUGIN / "data/management"; m.mkdir()
        c = sqlite3.connect(m / "management.sqlite3")
        try:
            c.execute("CREATE TABLE cases(state TEXT)")
            c.executemany("INSERT INTO cases VALUES(?)", [("pending",),("approved",),("approved",)])
            c.commit()
        finally:
            c.close()
        out = ops.queue_counts(payload)
        self.assertEqual(out["管理待审批"], 1)
        self.assertEqual(out["管理已审批（非已执行）"], 2)

    def test_cli_nonzero_on_missing_instance_no_private_paths(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(ops.main(["health", "--server", str(self.home / "no-instance")]), 2)
        self.assertNotIn(str(self.home), err.getvalue())


if __name__ == "__main__":
    unittest.main()
