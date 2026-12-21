"""Offline preflight and optional real BDS regression for a dedicated test instance."""
import argparse
import json
import hashlib
import re
import queue
import subprocess
import threading
import time
from pathlib import Path

from prepare_isolated import HOST_DLL, MODULE_PATHS, PLUGIN, check_plugin


class Server:
    def __init__(self, directory, evidence):
        self.lines = []
        self.incoming = queue.Queue()
        self.evidence = evidence
        self.process = subprocess.Popen(
            [str(directory / "bedrock_server_mod.exe")], cwd=directory,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
            creationflags=subprocess.CREATE_NO_WINDOW if hasattr(subprocess, "CREATE_NO_WINDOW") else 0,
        )
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for line in self.process.stdout:
            self.lines.append(line.rstrip())
            self.incoming.put(line)

    def expect(self, pattern, timeout=40):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"BDS exited {self.process.returncode} while waiting for {pattern}")
            try:
                line = self.incoming.get(timeout=min(1, max(.01, deadline - time.monotonic())))
            except queue.Empty:
                continue
            if pattern in line:
                self.evidence.append(line.strip())
                print(f"PASS {pattern}", flush=True)
                return line
        raise RuntimeError(f"Timeout waiting for {pattern}")

    def command(self, command, expected):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        return self.expect(expected)

    def stop(self):
        start = len(self.lines)
        if self.process.poll() is None:
            self.process.stdin.write("stop\n")
            self.process.stdin.flush()
            try:
                self.process.wait(timeout=40)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
                raise RuntimeError("BDS did not stop gracefully")
        self.reader.join(timeout=2)
        if self.process.returncode != 0:
            raise RuntimeError(f"BDS exit code {self.process.returncode}")
        shutdown = self.lines[start:]
        if any(f" ERR [{PLUGIN}]" in line or "Wrong Host thread" in line for line in shutdown):
            raise RuntimeError("Host shutdown logged an error despite process exit 0")
        cleanup = next((line for line in shutdown if "JiangHuWorldHost stop cleanup PASS" in line), None)
        if cleanup is None:
            raise RuntimeError("Host terminal module cleanup was not confirmed")
        self.evidence.append(cleanup.strip())
        print("PASS Host terminal module cleanup", flush=True)
        print("PASS graceful stop exit 0", flush=True)


MODULES = set(MODULE_PATHS)


def verify_stage(folder, manifest):
    index = json.loads(manifest.read_text(encoding="utf-8"))
    info = json.loads((folder / "resources/build-info.json").read_text(encoding="utf-8-sig"))
    if (index.get("mode") != "eight-module-isolated-v1" or not info.get("isolated_validation") or
            not re.fullmatch("[0-9a-f]{40}", info["source_commit"]) or index["source_commit"] != info["source_commit"]):
        raise RuntimeError("Expected the matching isolated build")
    check_plugin(folder, info)
    expected = {HOST_DLL, *MODULE_PATHS.values()}
    actual = {p.relative_to(folder).as_posix() for p in folder.rglob("*")
              if p.is_file() and p.suffix.lower() == ".dll"}
    if actual != expected:
        raise RuntimeError("Unexpected staged DLL list")
    for name in sorted(expected | {"manifest.json", "resources/build-info.json"}):
        if hashlib.sha256((folder / name).read_bytes()).hexdigest() != index["files"][name]:
            raise RuntimeError("Staged binary or build metadata changed")
    policy = json.loads((folder / "config/core/core.json").read_text(encoding="utf-8-sig"))
    if policy["developmentValidation"] is not True or policy["validatedAssets"] is not False:
        raise RuntimeError("Expected isolated policy without validated assets")
    modules = json.loads((folder / "config/modules.json").read_text(encoding="utf-8-sig"))["modules"]
    if (len(modules) != len(MODULES) or {m["id"] for m in modules} != MODULES or
            any(m["enabled"] is not True or m["required"] is not True or
                m["path"] != MODULE_PATHS[m["id"]] for m in modules)):
        raise RuntimeError("Expected the eight required isolated module mappings")
    return info["source_commit"]


def check_installation(server, manifest):
    folder = server / "plugins" / PLUGIN
    commit = verify_stage(folder, manifest)
    info = json.loads((folder / "resources/build-info.json").read_text(encoding="utf-8-sig"))
    loader = server / "plugins/LeviLamina/manifest.json"
    installed = json.loads(loader.read_text(encoding="utf-8-sig"))["version"]
    if installed != info["levilamina"]:
        raise RuntimeError(f'Expected LeviLamina {info["levilamina"]}, found {installed}')
    if not (server / "bedrock_server_mod.exe").is_file():
        raise RuntimeError("Missing server executable")
    print(f'PASS offline preflight {commit}, LeviLamina {installed}. '
          f'Check target BDS {info["bds"]} and client {info["client"]} separately.')
    return commit


def check_modules(instance, all_modules):
    summary = instance.command("jianghu status", "JiangHuWorldHost | module ABI")
    legacy = instance.command("eternal status", "JiangHuWorldHost | module ABI")
    if legacy != summary:
        raise RuntimeError("Legacy /eternal status did not resolve to /jianghu status")
    actual = re.findall(r"\b([a-z]+):([a-z]+)\b", summary)
    if ("core", "enabled") not in actual:
        raise RuntimeError("Core did not enable")
    if all_modules and (len(actual) != len(MODULES) or set(actual) != {(m, "enabled") for m in MODULES}):
        raise RuntimeError("One or more isolated modules did not enable")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", type=Path, default=Path(__file__).resolve().parents[1] / "server")
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1] / "artifacts" / "real-bds")
    parser.add_argument("--isolated-manifest", type=Path,
                        help="Use the matching isolated.json to require all eight modules")
    parser.add_argument("--preflight", action="store_true",
                        help="Check isolated files and installed LeviLamina without starting BDS")
    args = parser.parse_args()
    if args.preflight and not args.isolated_manifest:
        parser.error("--preflight requires --isolated-manifest")
    server = args.server.resolve()
    # This helper is deliberately limited to the isolated native test checkout.
    if server.name != "server" or server.parent.name != "MC_BDS_Native":
        raise RuntimeError("Refusing a server outside the isolated MC_BDS_Native/server directory")
    if sorted(p.name for p in (server / "plugins").iterdir() if p.is_dir()) != sorted([PLUGIN, "LeviLamina"]):
        raise RuntimeError(f"Expected only {PLUGIN} and LeviLamina runtime directories")
    folder = server / "plugins" / PLUGIN
    commit = check_installation(server, args.isolated_manifest) if args.isolated_manifest else None
    if args.preflight:
        return
    if not commit and (folder / "resources/build-info.json").exists():
        info = json.loads((folder / "resources/build-info.json").read_text(encoding="utf-8-sig"))
        if info.get("isolated_validation"):
            raise RuntimeError("Provide --isolated-manifest for the eight-module profile")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "result.json").write_text(json.dumps({"result": "RUNNING"}) + "\n", encoding="utf-8")
    evidence = []
    for iteration in (1, 2):
        if iteration == 2 and commit and check_installation(server, args.isolated_manifest) != commit:
            raise RuntimeError("Build changed between server runs")
        instance = Server(server, evidence)
        try:
            instance.expect("Server started")
            status = instance.command("ecore status", "JiangHuWorldCore ")
            if "business features disabled" not in status:
                raise RuntimeError("Unexpected Core health status")
            instance.command("ecore selfcheck", "JiangHuWorldCore ABI selfcheck PASS")
            check_modules(instance, bool(commit))
            instance.command("ll list", f"There are 1 mods: {PLUGIN}")
            if iteration == 1:
                instance.command(f"ll disable {PLUGIN}", f"Disable mod {PLUGIN} successfully")
                instance.command(f"ll enable {PLUGIN}", f"Enable mod {PLUGIN} successfully")
                instance.command("ecore selfcheck", "JiangHuWorldCore ABI selfcheck PASS")
                check_modules(instance, bool(commit))
        finally:
            try:
                instance.stop()
            finally:
                (args.output / f"run-{iteration}.log").write_text("\n".join(instance.lines), encoding="utf-8")
    # Selected diagnostic lines only; raw logs stay in ignored artifacts.
    (args.output / "selected-evidence.txt").write_text("\n".join(evidence) + "\n", encoding="utf-8")
    (args.output / "result.json").write_text(json.dumps({
        "result": "PASS", "environment": "REAL BDS", "restart_runs": 2,
        "host": PLUGIN, "core": MODULE_PATHS["core"], "source_commit": commit,
        "checked_modules": sorted(MODULES) if commit else ["core"],
        "authenticated_client": "NOT_RUN", "server_stopped": True,
    }, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
