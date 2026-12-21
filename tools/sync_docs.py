"""Synchronize delimited reference data. Never generate an acceptance result."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

from prepare_isolated import HOST_DLL, MODULE_PATHS, PLUGIN

ROOT = Path(__file__).resolve().parents[1]
START = "<!-- eternal:generated -->"
END = "<!-- /eternal:generated -->"


def read(path):
    return (ROOT / path).read_text(encoding="utf-8-sig")


def load(path):
    return json.loads(read(path))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def macro(source, key):
    match = re.search(rf"^#define\s+{key}\s+UINT32_C\((\d+)\)", source, re.M)
    require(match, f"SDK macro missing: {key}")
    return match[1]


def api_version(source, key):
    return macro(source, key + "_MAJOR") + "." + macro(source, key + "_MINOR")


def check_inputs(lock, manifest):
    xmake = read("xmake.lua")
    for setting in (f'set_project("{PLUGIN}")', f'target("{Path(HOST_DLL).stem}")',
                    f'set_version("{manifest["version"]}")',
                    f'add_requires("levilamina {lock["levilamina"]}"',
                    f'add_requires("levibuildscript {lock["levibuildscript"]}"',
                    f'add_requires("symbolprovider v{lock["symbolprovider"]}"',
                    f'add_requires("nlohmann_json v{lock["nlohmann_json"]}"',
                    f'local sqlite = "{lock["sqlite"]["source"]}"'):
        require(setting in xmake, f"xmake.lua is missing {setting}")
    require(lock["platform"] == "windows-x64" and manifest["name"] == PLUGIN and manifest["entry"] == HOST_DLL,
            "Review platform and entry point before updating documentation")
    require(lock["bds"].startswith("1.") and lock["bedrockdata"]["version"].startswith(
        "v" + lock["bds"][2:] + "-server."), "BDS and server runtime data disagree")
    for record in [lock["sqlite"], lock["llvm"], lock["xmake"], *lock["repositories"]]:
        require(re.fullmatch("[a-f0-9]{64}", record["sha256"]), "Missing archive checksum")
    require(lock["sqlite"]["source"] == ".deps/sqlite/" + Path(lock["sqlite"]["file"]).stem,
            "SQLite source path and archive disagree")
    actions = {a["repository"]: (a["sha"], a["release"])
               for a in load(".github/actions-lock.json")["actions"]}
    used = set()
    for path in sorted((ROOT / ".github/workflows").glob("*.yml")):
        for line in read(path).splitlines():
            match = re.match(r"^\s*(?:-\s+)?uses:\s+([^@\s]+)@(\S+)\s*(?:#\s*(\S+))?", line)
            if match:
                name, sha, release = match.groups()
                require(actions.get(name) == (sha, release) and re.fullmatch("[0-9a-f]{40}", sha),
                        f"Check {name} in {path.name} and actions-lock.json")
                used.add(name)
    require(used == set(actions), "Unused or missing action pins")
    modules = load("config/modules.example.json")["modules"]
    ids = [row["id"] for row in modules]
    require(ids == list(MODULE_PATHS) and all(row["path"] == MODULE_PATHS[row["id"]] for row in modules),
            "Module paths and isolated package mappings disagree")
    require(len(ids) == len(set(ids)) == 8 and
            [m["id"] for m in modules if m["enabled"] or m["required"]] == ["core"] and
            all(m["enabled"] == m["required"] for m in modules), "Review module defaults")
    core = load("config/core.example.json")
    require(core["developmentValidation"] is False and core["validatedAssets"] is False
            and not core["ownerXuid"], "Review public Core defaults")
    return ids


def render():
    lock = load("tools/build-lock.json")
    manifest = load("packaging/JiangHuWorld/manifest.json")
    ids = check_inputs(lock, manifest)
    core = api_version(read("sdk/JiangHuWorldSDK/Core/core_abi.h"), "EC_API")
    abi = api_version(read("sdk/JiangHuWorldSDK/Module/module_abi.h"), "EM_ABI")
    header = read("sdk/JiangHuWorldSDK/Core/phase2_abi.h")
    phase = api_version(header, "EC_PHASE2_API")
    size = macro(header, "EC_PHASE2_API_V" + phase.replace(".", "_") + "_SIZE")
    minimum = phase.split(".")[0] + "." + macro(header, "EC_PHASE2_CLIENT_MIN_MINOR")
    sdk = f"Module ABI **{abi}** · Core API **{core}** · EternalCore.Phase2Api **{phase}**"
    versions = f'Windows x64 · BDS **{lock["bds"]}** · LeviLamina **{lock["levilamina"]}**'
    cn = f'{versions} · 基岩版客户端 **{lock["client"]}**'
    en = f'{versions} · Bedrock client **{lock["client"]}**'
    reference = [
        "| 项目 | 构建目标 | 核对位置 |", "|---|---|---|",
        f'| {manifest["name"]} | {manifest["version"]} / {lock["platform"]} | [插件清单](packaging/JiangHuWorld/manifest.json) |',
        f'| 服务端与客户端 | BDS {lock["bds"]} / 客户端 {lock["client"]} | [官方版本对照](https://levimc.org/LeviLamina/versions/) |',
        f'| LeviLamina | {lock["levilamina"]} | [锁定源码](https://github.com/LiteLDev/LeviLamina/tree/{lock["levilamina_commit"]}) |',
        f'| 服务端符号数据 | {lock["bedrockdata"]["version"]} / prelink {lock["prelink"]} | [上游发布](https://github.com/LiteLDev/bedrock-runtime-data/releases/tag/{lock["bedrockdata"]["version"]}) |',
        f'| LLVM clang-cl | {lock["llvm"]["version"]} / C++20 / MD | [LLVM](https://github.com/llvm/llvm-project/releases/tag/llvmorg-{lock["llvm"]["version"]}) |',
        f'| Xmake | {lock["xmake"]["version"]} | [Xmake](https://github.com/xmake-io/xmake/releases/tag/v{lock["xmake"]["version"]}) |',
        f'| 构建规则 | levibuildscript {lock["levibuildscript"]} / SymbolProvider {lock["symbolprovider"]} | [工程配置](xmake.lua) |',
        f'| EnTT | ENTT_SPARSE_PAGE={lock["entt_sparse_page"]} | [配方仓库](https://github.com/LiteLDev/xmake-repo/tree/{next(r["commit"] for r in lock["repositories"] if r["name"] == "levimc")}) |',
        f'| SQLite | {lock["sqlite"]["version"]} | [官方源码压缩包]({lock["sqlite"]["url"]}) |',
        f'| nlohmann/json | {lock["nlohmann_json"]} | [上游源码](https://github.com/nlohmann/json/tree/v{lock["nlohmann_json"]}) |',
        "", sdk,
    ]
    db = ["| 模块 | 编号脚本数 | 最近的迁移 |", "|---|---:|---|"]
    total = 0
    for module in ids:
        name = "JiangHuWorld" + module.capitalize()
        folder = ROOT / "migrations" / name
        steps = sorted(folder.glob("*.sql"))
        require(steps and all(p.name.startswith(f"{i:03d}_") for i, p in enumerate(steps, 1)),
                f"Missing or nonsequential migrations in {name}")
        last = steps[-1]
        db.append(f"| {Path(MODULE_PATHS[module]).stem} | {len(steps)} | [{last.name}]({last.relative_to(ROOT).as_posix()}) |")
        total += len(steps)
    db += ["", f"共 {total} 份编号 SQL。此处统计仓库脚本，不含模块单独维护的辅助数据库。"]
    suites = load("tools/test-suites.json")["suites"]
    types = Counter(suites.values())
    suite_table = ["| 分类 | 注册套件数 |", "|---|---:|"]
    suite_table.extend(f"| `{k}` | {types[k]} |" for k in sorted(types))
    suite_table.extend(["", f"共 {len(suites)} 套。数量来自[套件清单](tools/test-suites.json)，执行结果见对应提交的测试报告。"])
    return {
        "README.md": cn, "README_EN.md": en,
        "docs/ISOLATED_QUICKSTART.md": cn, "DEPENDENCY.md": "\n".join(reference),
        "DATABASE.md": "\n".join(db), "TESTING.md": "\n".join(suite_table),
        "sdk/JiangHuWorldSDK/README.md": sdk + f"\n\n扩展表长 **{size} 字节**。C++ 客户端最低发现版本为 **{minimum}**。",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="Update only marked documentation blocks.")
    args = parser.parse_args()
    changes = {}
    for path, block in render().items():
        old = read(path)
        require(old.count(START) == old.count(END) == 1 and old.index(START) < old.index(END),
                f"{path} requires one matching marker pair")
        new = old.split(START)[0] + START + "\n\n" + block + "\n\n" + END + old.split(END)[1]
        if new != old:
            changes[path] = new
    if changes and not args.write:
        raise ValueError("Stale documentation: " + ", ".join(changes) + ". Run python tools/sync_docs.py --write")
    for path, content in changes.items():
        (ROOT / path).write_text(content, encoding="utf-8", newline="\n")
        print("Updated", path)
    print("PASS build pins, public defaults and documentation consistency")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, OSError) as exc:
        sys.exit(str(exc))
