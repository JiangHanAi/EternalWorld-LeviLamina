"""Read-only operator diagnosis and offline data recovery for the current Eternal layout."""
import argparse
import csv
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import stat
import subprocess
import sys
import tempfile

from prepare_isolated import MODULE_PATHS

PLUGIN = Path("mods/Eternal")
ROOTS = (Path("server.properties"), Path("worlds"), PLUGIN)
SCHEMA = "EternalWorld.offline-data/v1"
PENDING = ".ew-incomplete"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def kind(p):
    st = p.lstat()
    require(not stat.S_ISLNK(st.st_mode) and not (getattr(st, "st_file_attributes", 0) & 0x400),
            "检测到符号链接或重解析点；拒绝跟随。")
    if stat.S_ISDIR(st.st_mode):
        return "dir"
    require(stat.S_ISREG(st.st_mode), "不支持特殊文件。")
    return "file"


def checked(p):
    p = Path(p)
    require(".." not in p.parts and not p.drive.startswith("\\\\"),
            "请使用本机普通路径，不使用上级跳转或网络共享。")
    p = p.absolute()
    for part in (*reversed(p.parents), p):
        if os.path.lexists(part):
            kind(part)
    return p


def read_json(p):
    p = checked(p)
    require(kind(p) == "file", "缺少 JSON 文件。")
    val = json.loads(p.read_text(encoding="utf-8-sig"))
    require(isinstance(val, dict), "JSON 顶层必须为对象。")
    return val


def health(server):
    server = checked(server)
    warnings, enabled = [], []
    root = server / PLUGIN
    settings = {}
    for evidence in ("bedrock_server_mod.exe", "server.properties", "mods/Eternal/EternalHost.dll"):
        p = checked(server / evidence)
        if not p.is_file():
            warnings.append("缺少 " + evidence)
    manifest = read_json(root / "manifest.json")
    if not (manifest.get("name") == "Eternal" and manifest.get("entry") == "EternalHost.dll"
            and manifest.get("platform") == "server" and manifest.get("type") == "native"):
        warnings.append("清单不属于当前 Eternal 原生服务端包。")
    info_file = checked(root / "resources/build-info.json")
    package = "未知；缺少包内构建信息"
    if info_file.is_file():
        info = read_json(info_file)
        commit = info.get("source_commit")
        require(isinstance(commit, str) and re.fullmatch(r"[a-f0-9]{40}", commit) and
                info.get("plugin_name") == "Eternal" and info.get("plugin_entry") == "EternalHost.dll",
                "包内构建信息与 Eternal 不匹配。")
        isolated = info.get("isolated_validation", False)
        require(type(isolated) is bool, "隔离包标识无效。")
        package = ("隔离验证包" if isolated else "普通包") + " @ " + commit[:12]
        llfile = checked(server / "mods/LeviLamina/manifest.json")
        if not llfile.is_file() or read_json(llfile).get("version") != info.get("levilamina"):
            warnings.append("LeviLamina 清单缺失或与本包固定版本不符。")
    else:
        warnings.append("找不到 resources/build-info.json，无法判断包的类型。")
    require(checked(root / "config/modules.json").is_file(),
            "缺少活动 config/modules.json；请按服主指南配置，勿覆盖已有实例。")
    config = read_json(root / "config/modules.json").get("modules")
    require(isinstance(config, list), "模块清单没有 modules 数组。")
    for entry in config:
        require(isinstance(entry, dict), "模块清单项目类型无效。")
        name = entry.get("id")
        require(isinstance(name, str) and name in MODULE_PATHS and name not in settings,
                "发现未知或重复模块；此工具只识别当前八模块格式。")
        on, needed = entry.get("enabled"), entry.get("required")
        require(type(on) is bool and type(needed) is bool, "模块开关必须是布尔值。")
        require(entry.get("path") == MODULE_PATHS[name], "模块 DLL 路径不匹配当前包。")
        settings[name] = (on, needed)
        if on:
            enabled.append(name)
            if not checked(root / MODULE_PATHS[name]).is_file():
                warnings.append(name + " 已启用但 DLL 缺失。")
    if settings.get("core") != (True, True):
        warnings.append("Core 必须同时 enabled 和 required。")
    cfg = checked(root / "config/core/core.json")
    if not cfg.exists():
        owner = "无活动配置；只作加载自检"
    else:
        core = read_json(cfg)
        xuid = core.get("ownerXuid")
        valid = isinstance(xuid, str) and re.fullmatch(r"[1-9][0-9]{0,19}", xuid) and int(xuid) < 2**64
        owner = "已配置格式有效的身份；未认证" if valid else "身份配置无效"
        if not valid:
            warnings.append("Core 服主身份配置无效，勿把空示例作为活动配置。")
        if core.get("validatedAssets") is True or core.get("developmentValidation") is True:
            warnings.append("检测到验证开关，请核对隔离范围；开关不是资产写入授权。")
    clock = False
    cfg = checked(root / "config/presentation/presentation.json")
    if cfg.exists():
        value = read_json(cfg).get("player_clock_menu", False)
        require(type(value) is bool, "player_clock_menu 必须是布尔值。")
        clock = value
    return {"包内自述（非 DLL 完整性证明）": package, "已配置启用（不等于已加载）": enabled, "服主身份": owner,
            "普通钟配置": "已请求启用" if clock and "presentation" in enabled else "未启用",
            "检查提示": warnings, "未检查": "在线人数、当前权限、资产到账及实时待核单；运行时请查 eternal status / ecore selfcheck。"}


def quiet_windows():
    # Fail closed, even for another Bedrock instance. No process is ever stopped here.
    require(os.name == "nt", "只支持在 Windows 上创建停服快照。")
    tasklist = Path(os.environ["SystemRoot"]) / "System32/tasklist.exe"
    result = subprocess.run([str(tasklist), "/FO", "CSV", "/NH"], capture_output=True, timeout=20, check=True)
    rows = list(csv.reader(result.stdout.decode("ascii", errors="replace").splitlines()))
    require(any(len(row) >= 5 and row[1].isdigit() for row in rows), "无法可靠核对 BDS 进程；不开始复制。")
    require(not any(row and row[0].lower() in {"bedrock_server.exe", "bedrock_server_mod.exe"} for row in rows),
            "检测到 BDS 进程；请先安全停服并退出，不会自动关闭进程。")


def sha(p):
    h = hashlib.sha256()
    with p.open("rb") as fp:
        for part in iter(lambda: fp.read(1024 * 1024), b""):
            h.update(part)
    return h.hexdigest()


def scan(root):
    records = {}
    def walk(p):
        k = kind(p)
        key = p.relative_to(root).as_posix()
        if k == "dir":
            records[key] = None
            for entry in p.iterdir():
                walk(entry)
        else:
            records[key] = [p.stat().st_size, sha(p)]
    for item in ROOTS:
        top = checked(root / item)
        expected = "file" if item == ROOTS[0] else "dir"
        require(kind(top) == expected, "快照范围缺失或类型错误。")
        walk(top)
    require("mods/Eternal/manifest.json" in records and "mods/Eternal/EternalHost.dll" in records
            and "mods/Eternal/config/modules.json" in records, "缺少已安装插件的必要文件。")
    props = (root / ROOTS[0]).read_text(encoding="utf-8-sig").splitlines()
    active = [v.strip() for line in props for k, sep, v in [line.partition("=")]
              if sep and k.strip() == "level-name"]
    require(len(active) <= 1, "server.properties 有重复的 level-name。")
    level = active[0] if active else "Bedrock level"
    require(bool(level) and not any(c in level for c in '/\\:<>|"?*')
            and level not in {".", ".."} and not level.endswith((".", " ")),
            "存档名不支持或指向实例外部。")
    require(records.get("worlds/" + level + "/level.dat") is not None,
            "未找到 server.properties 对应的实际世界 level.dat。")
    return records


def outside(source, target):
    require(source != target and source not in target.parents and target not in source.parents,
            "输入与目标须完全分离。")
    require(target.parent.is_dir() and not os.path.lexists(target), "目标须为本地已有父目录下的全新目录。")
    for p in target.parents:
        require(not (p / "server.properties").exists() and not (p / ".git").exists(),
                "目标不得位于服务端或源码仓库内，请选择私有离线目录。")


def copy_entries(source, target, entries):
    # Paths only come from a fresh walk of these three roots, never from a supplied manifest.
    for rel, signature in entries.items():
        dest = target / rel
        if signature is None:
            dest.mkdir(parents=True, exist_ok=True)
        else:
            dest.parent.mkdir(parents=True, exist_ok=True)
            inp = checked(source / rel)
            with inp.open("rb") as src, dest.open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)


def snapshot(server, dest, stopped, offline=None):
    require(stopped, "需确认服已正常停止且自动重启已关闭。")
    server, dest = checked(server), checked(dest)
    outside(server, dest)
    require(checked(server / "bedrock_server_mod.exe").is_file(), "不是预期的 Windows BDS 实例。")
    require(not (server / PENDING).exists(), "不接受未完成的恢复副本。")
    manifest = read_json(server / PLUGIN / "manifest.json")
    require(manifest.get("name") == "Eternal" and manifest.get("entry") == "EternalHost.dll",
            "此工具仅支持新名称 Eternal 的实例。")
    guard = offline or quiet_windows
    guard()
    before = scan(server)
    dest.mkdir(mode=0o700)
    (dest / PENDING).touch(exist_ok=False)
    payload = dest / "payload"
    payload.mkdir()
    copy_entries(server, payload, before)
    require(scan(payload) == before and scan(server) == before, "复制期间有文件变化，快照不可用于恢复。")
    guard()
    (dest / "snapshot.json").write_text(json.dumps({
        "schema": SCHEMA, "created_utc": datetime.now(timezone.utc).isoformat(), "entries": before
    }, ensure_ascii=True, separators=(",", ":")), encoding="ascii")
    (dest / PENDING).unlink()
    return {"状态": "已生成并核对离线数据快照", "文件数": sum(v is not None for v in before.values())}


def verify(snap):
    snap = checked(snap)
    require(not os.path.lexists(snap / PENDING), "快照尚未完成。")
    info = read_json(snap / "snapshot.json")
    require(info.get("schema") == SCHEMA and isinstance(info.get("entries"), dict), "不识别的快照格式。")
    stamp = datetime.fromisoformat(info["created_utc"])
    require(stamp.tzinfo is not None, "缺少有效 UTC 时间。")
    actual = scan(checked(snap / "payload"))
    require(actual == info["entries"], "世界/插件快照内容与清单不符。")
    return stamp, actual


def queue_counts(payload):
    # Never open a user's active DB. Isolated temporary copies allow real WAL recovery
    # without stale immutable reads, writing shm or checkpointing the backup itself.
    result = {}
    for name, query, label in [
        ("commerce", "SELECT count(*) FROM delivery_requests WHERE status='reconciling'", "交付待核对"),
        ("management", "SELECT count(*) FROM cases WHERE state='pending'", "管理待审批"),
        ("management", "SELECT count(*) FROM cases WHERE state='approved'", "管理已审批（非已执行）"),
    ]:
        db = payload / PLUGIN / "data" / name / (name + ".sqlite3")
        if not db.is_file():
            result[label] = "无数据库，未知"
            continue
        try:
            with tempfile.TemporaryDirectory() as tmp:
                dest = Path(tmp) / db.name
                for suffix in ("", "-wal", "-journal"):
                    part = Path(str(db) + suffix)
                    if part.is_file():
                        shutil.copyfile(part, str(dest) + suffix)
                conn = sqlite3.connect(dest, timeout=0)
                try:
                    conn.execute("PRAGMA trusted_schema=OFF")
                    conn.execute("PRAGMA query_only=ON")
                    result[label] = conn.execute(query).fetchone()[0]
                finally:
                    conn.close()
        except sqlite3.Error:
            result[label] = "库版本不匹配或不可读，未知"
    return result


def restore(snap, dest):
    snap, dest = checked(snap), checked(dest)
    outside(snap, dest)
    _, entries = verify(snap)
    dest.mkdir(mode=0o700)
    (dest / PENDING).touch(exist_ok=False)
    copy_entries(snap / "payload", dest, entries)
    require(scan(dest) == entries, "恢复副本复核失败；请勿启动。")
    (dest / PENDING).unlink()
    return {"状态": "已恢复至全新离线数据目录；没有启动服务器或改动旧实例。"}


# Explicitly opted-in, low-risk *configuration overlay* for a fresh normal package.
# No private policy or files from the server are needed for this operation.
CLOCK_PROFILE = "survival-clock-v1"
FIRST_MAIN_WITH_CLOCK = "58ff728c68fe85484296b03093dde28ecc6e7058"


def survival_preset(package, dest=None):
    root = checked(package)
    forbidden = {"mods", "plugins", "worlds"}
    def offline_path(path):
        require(not any(p.name.casefold() in forbidden or (p / "server.properties").exists()
                        or (p / "bedrock_server_mod.exe").exists() or (p / "bedrock_server.exe").exists()
                        for p in (path, *path.parents)),
                "请选择服务端、mods、plugins 和 worlds 目录之外的离线位置。")
    offline_path(root)
    # Reject both installed layouts and isolated test packages. Never open private files.
    for name in ("data", "config/modules.json", "config/core/core.json",
                 "config/presentation/presentation.json"):
        require(not os.path.lexists(root / name), "需要刚解压的普通包，不接受已使用或含活动配置的目录。")
    manifest = read_json(root / "manifest.json")
    info = read_json(root / "resources/build-info.json")
    require(manifest.get("name") == info.get("plugin_name") == "Eternal" and
            manifest.get("entry") == info.get("plugin_entry") == "EternalHost.dll" and
            manifest.get("type") == "native" and manifest.get("platform") == "server",
            "需要新版普通包内的 Eternal 目录。")
    commit = info.get("source_commit")
    require(isinstance(commit, str) and re.fullmatch(r"[0-9a-f]{40}", commit)
            and info.get("isolated_validation", False) is False and "validation_modules" not in info,
            "不支持隔离验证包或构建信息不全的包。")
    require(commit == FIRST_MAIN_WITH_CLOCK or info.get("survival_clock_profile") == CLOCK_PROFILE,
            "此包未声明普通钟预设；请核对普通包构建版本。")
    config = read_json(root / "config/modules.example.json")
    entries = config.get("modules")
    require(set(config) == {"modules"} and isinstance(entries, list) and len(entries) == len(MODULE_PATHS),
            "模块清单结构不是受支持的普通包。")
    seen = set()
    for entry in entries:
        require(isinstance(entry, dict) and set(entry) == {"id", "path", "enabled", "required"},
                "模块条目格式异常。")
        key = entry["id"]
        require(isinstance(key, str) and key in MODULE_PATHS and key not in seen and
                entry["path"] == MODULE_PATHS[key] and entry["enabled"] is (key == "core") and
                entry["required"] is (key == "core"), "非标准模块路径、重复模块或默认策略不符。")
        seen.add(key)
        enabled = key in {"core", "presentation"}
        entry.update(enabled=enabled, required=enabled)
    for rel in ["EternalHost.dll", *MODULE_PATHS.values()]:
        f = checked(root / rel)
        require(f.is_file() and kind(f) == "file" and f.stat().st_size > 0, "缺少普通包内的 DLL。")
    display = {"schema_version": 1, "revision": 1, "player_clock_menu": True}
    report = {"状态": "预检通过，未写入文件", "来源提交": commit, "启用且必需": ["core", "presentation"],
              "关闭": [m for m in MODULE_PATHS if m not in {"core", "presentation"}],
              "范围": "只配置普通玩家钟表入口，不授权、不发钟、不发奖、不验证真实客户端或 DLL 完整性。"}
    if dest is not None:
        dest = checked(dest)
        offline_path(dest)
        outside(root, dest)
        dest.mkdir(mode=0o700)
        flag = dest / PENDING
        flag.touch(exist_ok=False)
        for rel, obj in [("config/modules.json", config), ("config/presentation/presentation.json", display)]:
            target = dest / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open("x", encoding="utf-8") as stream:
                json.dump(obj, stream, ensure_ascii=False, indent=2)
                stream.write("\n")
            require(read_json(target) == obj, "输出未通过回读；请勿使用不完整的预设。")
        flag.unlink()
        report["状态"] = "预设已生成至新目录，未部署、未启动 BDS。"
    return report


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    subs = p.add_subparsers(dest="cmd", required=True)
    for name, paths in [("health", ["server"]), ("snapshot", ["server", "dest"]),
                        ("verify", ["snapshot"]), ("restore-new", ["snapshot", "dest"])]:
        cmd = subs.add_parser(name)
        for field in paths:
            cmd.add_argument("--" + field, required=True, type=Path)
        if name == "snapshot":
            cmd.add_argument("--confirm-stopped", action="store_true")
    preset = subs.add_parser("survival-preset", help="为标准包预检生存服钟表入口，可选生成离线配置")
    preset.add_argument("--package", required=True, type=Path, help="刚解压的普通包 Eternal 目录")
    preset.add_argument("--dest", type=Path, help="可选；服务器之外的全新输出目录（只含两份配置）")
    a = p.parse_args(argv)
    try:
        if a.cmd == "survival-preset":
            output = survival_preset(a.package, a.dest)
        elif a.cmd == "health":
            output = health(a.server)
        elif a.cmd == "snapshot":
            output = snapshot(a.server, a.dest, a.confirm_stopped)
        elif a.cmd == "verify":
            stamp, entries = verify(a.snapshot)
            output = {"核对的备份时间": stamp.isoformat(), "条目数（含目录）": len(entries),
                      "快照中的状态（非实时）": queue_counts(a.snapshot / "payload")}
        else:
            output = restore(a.snapshot, a.dest)
        print(json.dumps(output, ensure_ascii=False, indent=2))
        return 2 if output.get("检查提示") else 0
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError, RecursionError) as exc:
        # Specific operator guidance for validation errors, never print config values or private raw paths.
        print("未完成：" + (str(exc) if type(exc) is ValueError else type(exc).__name__), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
