"""Opt-in real BDS regression; never run in GitHub CI or against old servers."""
import argparse
import json
import hashlib
import re
import queue
import subprocess
import threading
import time
from pathlib import Path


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
        if any(" ERR [Eternal]" in line or "Wrong Host thread" in line for line in shutdown):
            raise RuntimeError("Host shutdown logged an error despite process exit 0")
        cleanup = next((line for line in shutdown if "EternalHost stop cleanup PASS" in line), None)
        if cleanup is None:
            raise RuntimeError("Host terminal module cleanup was not confirmed")
        self.evidence.append(cleanup.strip())
        print("PASS Host terminal module cleanup", flush=True)
        print("PASS graceful stop exit 0", flush=True)


MODULES = {"core", "commerce", "life", "world", "content", "management", "presentation", "encounters"}


def verify_stage(folder, manifest):
    index = json.loads(manifest.read_text(encoding="utf-8"))
    info = json.loads((folder / "resources/build-info.json").read_text(encoding="utf-8-sig"))
    if (index.get("mode") != "eight-module-isolated-v1" or not info.get("isolated_validation") or
            not re.fullmatch("[0-9a-f]{40}", info["source_commit"]) or index["source_commit"] != info["source_commit"]):
        raise RuntimeError("Expected the matching isolated build")
    expected = {"EternalHost.dll"} | {"modules/Eternal" + n.capitalize() + ".dll" for n in MODULES}
    if {p.relative_to(folder).as_posix() for p in folder.rglob("*.dll")} != expected:
        raise RuntimeError("Unexpected staged DLL list")
    for name in sorted(expected | {"manifest.json", "resources/build-info.json"}):
        if hashlib.sha256((folder / name).read_bytes()).hexdigest() != index["files"][name]:
            raise RuntimeError("Staged binary or build metadata changed")
    policy = json.loads((folder / "config/core/core.json").read_text(encoding="utf-8-sig"))
    if policy["developmentValidation"] is not True or policy["validatedAssets"] is not False:
        raise RuntimeError("Expected isolated policy without validated assets")
    return info["source_commit"]


def check_modules(instance, all_modules):
    summary = instance.command("eternal status", "EternalHost | module ABI")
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
    args = parser.parse_args()
    server = args.server.resolve()
    # This helper is deliberately limited to the isolated native test checkout.
    if server.name != "server" or server.parent.name != "MC_BDS_Native":
        raise RuntimeError("Refusing a server outside the isolated MC_BDS_Native/server directory")
    if sorted(p.name for p in (server / "plugins").iterdir() if p.is_dir()) != ["Eternal", "LeviLamina"]:
        raise RuntimeError("Expected only Eternal and LeviLamina runtime directories")
    folder = server / "plugins/Eternal"
    commit = verify_stage(folder, args.isolated_manifest) if args.isolated_manifest else None
    if not commit and (folder / "resources/build-info.json").exists():
        info = json.loads((folder / "resources/build-info.json").read_text(encoding="utf-8-sig"))
        if info.get("isolated_validation"):
            raise RuntimeError("Provide --isolated-manifest for the eight-module profile")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "result.json").write_text(json.dumps({"result": "RUNNING"}) + "\n", encoding="utf-8")
    evidence = []
    for iteration in (1, 2):
        instance = Server(server, evidence)
        try:
            instance.expect("Server started")
            instance.command("ecore status", "business features disabled")
            instance.command("ecore selfcheck", "selfcheck PASS")
            check_modules(instance, bool(commit))
            instance.command("ll list", "There are 1 mods: Eternal")
            if iteration == 1:
                instance.command("ll disable Eternal", "Disable mod Eternal successfully")
                instance.command("ll enable Eternal", "Enable mod Eternal successfully")
                instance.command("ecore selfcheck", "selfcheck PASS")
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
        "host": "Eternal", "core": "internal DLL module", "source_commit": commit,
        "checked_modules": sorted(MODULES) if commit else ["core"],
        "authenticated_client": "NOT_RUN", "server_stopped": True,
    }, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
