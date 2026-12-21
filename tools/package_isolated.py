"""Build a separate opt-in fixture from the exact tested production ZIP and validation DLLs."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

from prepare_isolated import MODULES, MODULE_PATHS, PLUGIN, require, stage
from real_bds_smoke import verify_stage

ROOT = Path(__file__).resolve().parents[1]
VARIANTS = ("Core", "Commerce", "Management")


def pack(commit, output):
    name = f"EternalWorld-{commit}-windows-x64.zip"
    package = ROOT / "dist" / name
    digest = sha256(package.read_bytes()).hexdigest()
    require(Path(str(package) + ".sha256").read_text(encoding="ascii").strip() == digest + "  " + name,
            "Production archive digest mismatch")
    with ZipFile(package) as source:
        require(len(source.namelist()) == 53 and all(p.startswith(PLUGIN + "/") for p in source.namelist()),
                "Production archive shape")
        payload = {p.removeprefix(PLUGIN + "/"): source.read(p) for p in source.namelist()}
    meta = json.loads(payload["resources/build-info.json"].decode("utf-8-sig"))
    require(meta["source_commit"] == commit, "Wrong source commit")
    meta.update(isolated_validation=True, validation_modules=list(VARIANTS))
    payload["resources/build-info.json"] = json.dumps(meta, indent=2).encode()
    for module in VARIANTS:
        data = (ROOT / "bin/validation" / f"{MODULES[module.lower()]}Validation.dll").read_bytes()
        key = MODULE_PATHS[module.lower()]
        require(data.startswith(b"MZ") and data != payload[key], "Invalid validation variant")
        payload[key] = data
    index = {"mode": "eight-module-isolated-v1", "source_commit": commit,
             "production_zip_sha256": digest,
             "files": {name: sha256(data).hexdigest() for name, data in payload.items()}}
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as out:
        for name, data in payload.items():
            out.writestr("payload/" + name, data)
        out.writestr("isolated.json", json.dumps(index, indent=2))
        out.write(ROOT / "tools/prepare_isolated.py", "prepare_isolated.py")
        out.write(ROOT / "tools/real_bds_smoke.py", "real_bds_smoke.py")
        out.write(ROOT / "docs/ISOLATED_QUICKSTART.md", "README.md")


def main():
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    out = ROOT / "dist/isolated" / f"EternalWorld-{commit}-isolated.zip"
    out.parent.mkdir(exist_ok=True)
    pack(commit, out)
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        with ZipFile(out) as package:
            require(package.testzip() is None, "Corrupt fixture")
            require(not any(n.endswith(("/core.json", "/modules.json")) for n in package.namelist()),
                    "Live config in fixture")
            package.extractall(work)
        stage(work, work / "check", "1000")
        display = work / "check" / PLUGIN / "config/presentation/presentation.json"
        require(json.loads(display.read_text(encoding="utf-8")).get("player_clock_menu") is True,
                "Fresh isolated stage did not opt in to the player clock menu")
        require(verify_stage(work / "check" / PLUGIN, work / "isolated.json") == commit,
                "Real BDS preflight rejected the staged candidate")
        subprocess.run([str(ROOT / "bin/tests/EightModuleTests.exe"), "--staged",
                        str(work / "check" / PLUGIN)], check=True)
    digest = sha256(out.read_bytes()).hexdigest()
    Path(str(out) + ".sha256").write_text(digest + "  " + out.name + "\n", encoding="ascii")
    print("PASS isolated ZIP readback and eight-module lifecycle", digest)


if __name__ == "__main__":
    main()
