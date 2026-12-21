"""Expand an eight-module candidate into a new, offline staging directory."""
import argparse
from getpass import getpass
import hashlib
import json
from pathlib import Path
import re
import tempfile

PLUGIN = "Eternal"
HOST_DLL = PLUGIN + "Host.dll"
# Module IDs remain stable for service discovery and per-module storage.
MODULES = {
    "core": "EternalCore", "commerce": "EternalCommerce", "life": "EternalLife",
    "world": "EternalWorld", "content": "EternalContent", "management": "EternalManagement",
    "presentation": "EternalPresentation", "encounters": "EternalEncounters",
}
MODULE_PATHS = {key: f"modules/{binary}.dll" for key, binary in MODULES.items()}
CAPS = ("core.player.read.v1", "core.permission.check.v1", "core.transaction.money.v1",
        "core.transaction.reputation.v1", "core.audit.write.v1", "core.events.v1")


def require(ok, why):
    if not ok:
        raise ValueError(why)


def policy(owner):
    require(re.fullmatch("[1-9][0-9]{0,19}", owner) and int(owner) < 2**64,
            "Enter the canonical private owner XUID for this isolated instance.")
    return {"ownerXuid": owner, "developmentValidation": True, "validatedAssets": False,
            "moduleCapabilities": {"core": CAPS, "commerce": CAPS, "life": [CAPS[0], CAPS[3]],
                                   "world": CAPS[:1], "content": CAPS[:2], "management": CAPS[:1],
                                   "encounters": CAPS[:1]}}


def write_json(path, obj):
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def check_plugin(root, info):
    manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8-sig"))
    require(manifest.get("name") == info.get("plugin_name") == PLUGIN
            and manifest.get("entry") == info.get("plugin_entry") == HOST_DLL
            and manifest.get("type") == "native" and manifest.get("platform") == "server",
            "Wrong Eternal plugin or entry point. Use the scripts shipped with this build.")


def stage(base, dest, owner):
    private = policy(owner)
    dest = dest.absolute()
    require(not dest.exists() and not dest.is_symlink() and dest.parent.is_dir(),
            "Use a new staging directory under an existing folder.")
    require(not any(p.lower() in {"plugins", "worlds"} for p in dest.resolve().parts),
            "Stage offline, outside any plugins or worlds directory.")
    manifest = json.loads((base / "isolated.json").read_text(encoding="utf-8"))
    require(manifest["mode"] == "eight-module-isolated-v1" and
            re.fullmatch("[0-9a-f]{40}", manifest["source_commit"]), "Bad isolated manifest")
    files = manifest["files"]
    require(len(files) == 53 and {p for p in files if p.lower().endswith(".dll")} ==
            {HOST_DLL, *MODULE_PATHS.values()}, "Unexpected package shape or DLL layout")
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        root = Path(temp) / PLUGIN
        for name, digest in files.items():
            parts = name.split("/")
            require(all(re.fullmatch("[a-zA-Z0-9_][a-zA-Z0-9_.-]*", p) and not p.endswith(".") for p in parts),
                    "Invalid payload path")
            source = base.joinpath("payload", *parts)
            require(source.resolve().is_relative_to((base / "payload").resolve()) and not source.is_symlink(),
                    "Payload path escapes package")
            data = source.read_bytes()
            require(hashlib.sha256(data).hexdigest() == digest, "Payload checksum mismatch")
            target = root.joinpath(*parts)
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open("xb") as output:
                output.write(data)
        info = json.loads((root / "resources/build-info.json").read_text(encoding="utf-8-sig"))
        check_plugin(root, info)
        require(info["source_commit"] == manifest["source_commit"] and info["isolated_validation"] is True,
                "Mismatched candidate")
        modules = json.loads((root / "config/modules.example.json").read_text(encoding="utf-8-sig"))
        require(tuple(m["id"] for m in modules["modules"]) == tuple(MODULES), "Unexpected module order")
        for item in modules["modules"]:
            expected = MODULE_PATHS[item["id"]]
            require(item["path"] == expected and expected in files, "Unexpected DLL mapping")
            item["enabled"] = item["required"] = True
        write_json(root / "config/modules.json", modules)
        write_json(root / "config/core/core.json", private)
        # Only the new, empty eight-module test staging folder opts in to player clocks.
        display = root / "config/presentation/presentation.json"
        require(not display.exists(), "Refusing to overwrite an existing presentation configuration")
        display.parent.mkdir(parents=True, exist_ok=True)
        write_json(display, {"schema_version": 1, "revision": 1, "player_clock_menu": True})
        dest.mkdir()
        root.rename(dest / PLUGIN)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="A NEW offline folder, outside the server")
    args = parser.parse_args()
    stage(Path(__file__).resolve().parent, args.directory, getpass("Test server owner XUID (private): "))
    print("Ready for an isolated server only. The staged config contains a private identity. Do not share it.")
