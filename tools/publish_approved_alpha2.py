"""One-time authorized release of the exact, successful alpha.2 main build."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile

from prepare_delivery import ROOT, stage_delivery
from prepare_isolated import require

TAG = 'v0.1.0-alpha.2'
REPO = 'JiangHanAi/EternalWorld-LeviLamina'
BRANCH = 'release/' + TAG


def gh(*args, required=True):
    p = subprocess.run(['gh', *args], capture_output=True, text=True, encoding='utf-8', errors='replace')
    if required:
        require(p.returncode == 0, f'GitHub operation failed: {p.stderr.strip()}')
    return p


def api(path):
    return json.loads(gh('api', path).stdout)


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def release():
    p = gh('release', 'view', TAG, '-R', REPO, '--json', 'tagName,targetCommitish,isDraft,isPrerelease,assets,url', required=False)
    if p.returncode:
        require('not found' in p.stderr.lower() or '404' in p.stderr.lower(), 'Could not determine release state')
        return None
    return json.loads(p.stdout)


def verify_assets(r, expected, work, commit, complete):
    require(r['tagName'] == TAG and r['targetCommitish'] == commit and r['isPrerelease'], 'Wrong release target/type')
    assets = {a['name']: a for a in r['assets']}
    require(len(assets) == len(r['assets']) and set(assets) <= expected, 'Unexpected release asset')
    if complete:
        require(set(assets) == expected, 'Incomplete release assets')
    for name, a in assets.items():
        require(a.get('size') == (work / name).stat().st_size and a.get('digest') == 'sha256:' + sha256(work / name),
                f'Uploaded release asset mismatch: {name}')
    return set(assets)


def main():
    require(os.environ.get('GITHUB_REPOSITORY') == REPO and os.environ.get('GITHUB_EVENT_NAME') == 'create'
            and os.environ.get('GITHUB_REF_NAME') == BRANCH and os.environ.get('GITHUB_REF_TYPE') == 'branch',
            'Not the approved one-time alpha.2 release event')
    commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    require(commit == os.environ['GITHUB_SHA'] == api(f'repos/{REPO}/git/ref/heads/main')['object']['sha']
            == api(f'repos/{REPO}/git/ref/heads/{BRANCH}')['object']['sha'], 'Release must target exact current main')
    manifest = json.loads((ROOT / 'packaging/Eternal/manifest.json').read_text(encoding='utf-8'))
    require(manifest['version'] == TAG[1:], 'Version/tag mismatch')
    runs = api(f'repos/{REPO}/actions/workflows/build.yml/runs?branch=main&event=push&head_sha={commit}&status=success&per_page=30')['workflow_runs']
    require(bool(runs), 'No completed, successful main build for the approved SHA')
    run = runs[0]
    require(run['head_sha'] == commit and run['head_branch'] == 'main' and run['conclusion'] == 'success', 'Wrong main run')
    run_id, attempt = run['id'], run['run_attempt']
    jobs = api(f'repos/{REPO}/actions/runs/{run_id}/attempts/{attempt}/jobs')['jobs']
    require(len(jobs) == 2 and {j['name'] for j in jobs} == {'repository', 'windows'}
            and all(j['conclusion'] == 'success' for j in jobs), 'Both repository and Windows jobs must pass')
    artifacts = api(f'repos/{REPO}/actions/runs/{run_id}/artifacts')['artifacts']
    require(len(artifacts) == 1 and artifacts[0]['name'] == 'EternalWorld-windows-x64' and not artifacts[0]['expired'],
            'Exactly one unexpired standard artifact required')
    artifact = artifacts[0]
    if artifact.get('workflow_run'):
        require(artifact['workflow_run']['head_sha'] == commit, 'Artifact source SHA mismatch')
    names = {f'EternalWorld-{commit}-windows-x64.zip', f'EternalWorld-{commit}-windows-x64.zip.sha256'}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        archive = work / 'artifact.zip'
        download = subprocess.run(['curl', '--fail', '--silent', '--show-error', '--location',
                                   '--proto', '=https', '--proto-redir', '=https',
                                   '--header', 'Authorization: Bearer ' + os.environ['GH_TOKEN'],
                                   '--output', str(archive),
                                   f'https://api.github.com/repos/{REPO}/actions/artifacts/{artifact["id"]}/zip'],
                                  capture_output=True)
        require(download.returncode == 0, 'Artifact archive download failed')
        require(archive.stat().st_size == artifact['size_in_bytes'] and artifact.get('digest') == 'sha256:' + sha256(archive),
                'GitHub artifact size or SHA-256 mismatch')
        with ZipFile(archive) as z:
            require(len(z.namelist()) == 3 and set(z.namelist()) == names | {'test-manifest.json'} and z.testzip() is None,
                    'Unexpected or corrupt standard artifact')
            for name in z.namelist():
                (work / name).write_bytes(z.read(name))
        stage_delivery(work, work / 'test-manifest.json', work / 'verified', commit, run_id, attempt)
        notes = work / 'notes.md'
        notes.write_text(f'''## 永恒世界 {TAG} · 单一完整标准安装包

- Host + 全部 8 个业务模块，9 个 DLL / 53 个生产文件。只下载本页 Windows x64 ZIP 与同名 SHA-256；没有单独隔离安装包。
- 核心可玩版：普通钟菜单、新手行囊、签到 / 补签 / 连签、悬赏原单领取与恢复等；各业务仍按实际配置和授权启用，默认只启用 Core，生产资产默认关闭。
- 保留内部隔离测试、迁移/回滚与防重放检查，验证 DLL 不分发。此版本 Windows 原生 CI 及打包校验通过；不代表已完成本版本真实 BDS、双人、安卓或生产奖励验收。
- 安装前停服备份，核对 BDS 1.26.60.6 / LeviLamina 26.60.14 / 客户端 1.26.60.5；不覆盖现有活动配置。只包含 Eternal 插件，不含服务端、存档、玩家数据或日志。

源码：`{commit}` · [主线构建](https://github.com/{REPO}/actions/runs/{run_id}) · [服主安装指南](https://github.com/{REPO}/blob/{commit}/docs/SERVER_QUICKSTART.md)
''', encoding='utf-8')
        require(api(f'repos/{REPO}/git/ref/heads/main')['object']['sha'] == commit, 'Main changed before publishing')
        r = release()
        if r is None:
            ref = gh('api', f'repos/{REPO}/git/ref/tags/{TAG}', required=False)
            require(ref.returncode != 0 and '404' in ref.stderr, 'Release tag already exists or absence could not be verified')
            gh('release', 'create', TAG, '-R', REPO, '--target', commit, '--title', f'永恒世界 {TAG}（完整标准安装包）',
               '--notes-file', str(notes), '--draft', '--prerelease', *(str(work / name) for name in sorted(names)))
            r = release()
        require(r is not None, 'Release draft absent')
        if r['isDraft']:
            missing = names - verify_assets(r, names, work, commit, complete=False)
            if missing:
                gh('release', 'upload', TAG, '-R', REPO, *(str(work / name) for name in sorted(missing)))
            r = release()
            require(r and r['isDraft'], 'Release draft changed unexpectedly')
            verify_assets(r, names, work, commit, complete=True)
            gh('release', 'edit', TAG, '-R', REPO, '--draft=false', '--prerelease')
        r = release()
        require(r is not None and not r['isDraft'], 'Publication not confirmed')
        verify_assets(r, names, work, commit, complete=True)
        require(api(f'repos/{REPO}/commits/{TAG}')['sha'] == commit, 'Published tag SHA mismatch')
        print('RELEASE_VERIFIED', r['url'], 'source', commit, 'build', run_id, 'artifact', artifact['id'])
        for name in sorted(names):
            print(sha256(work / name), name)


if __name__ == '__main__':
    main()
