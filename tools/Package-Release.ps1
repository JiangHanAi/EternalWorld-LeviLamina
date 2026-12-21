param([string]$Commit)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $Commit) {
    $Commit = (& git -C $projectRoot rev-parse --verify HEAD).Trim()
    if ($LASTEXITCODE -ne 0) { throw 'A Git commit is required to name the release archive' }
}
if ($Commit -notmatch '^[0-9a-fA-F]{40}$') { throw 'Commit must be a full 40-character Git SHA' }
$manifest = Join-Path $projectRoot 'packaging/JiangHuWorld/manifest.json'
$metadata = Get-Content -Raw -LiteralPath $manifest | ConvertFrom-Json
if ($metadata.name -ne 'JiangHuWorld' -or $metadata.entry -ne 'JiangHuWorldHost.dll' -or $metadata.type -ne 'native') {
    throw 'Invalid JiangHuWorld Host manifest'
}
$buildLock = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'build-lock.json') | ConvertFrom-Json
function Read-VersionMacro([string]$relative, [string]$macro) {
    $text = Get-Content -Raw -LiteralPath (Join-Path $projectRoot $relative)
    $match = [regex]::Match($text, '#define\s+'+[regex]::Escape($macro)+'\s+UINT32_C\((\d+)\)')
    if (-not $match.Success) { throw "SDK version macro missing: $macro" }
    return $match.Groups[1].Value
}
$coreHeader = 'sdk/JiangHuWorldSDK/Core/core_abi.h'
$moduleHeader = 'sdk/JiangHuWorldSDK/Module/module_abi.h'
$coreApi = (Read-VersionMacro $coreHeader 'EC_API_MAJOR')+'.'+(Read-VersionMacro $coreHeader 'EC_API_MINOR')
$moduleAbi = (Read-VersionMacro $moduleHeader 'EM_ABI_MAJOR')+'.'+(Read-VersionMacro $moduleHeader 'EM_ABI_MINOR')
$phase2Api = (Read-VersionMacro 'sdk/JiangHuWorldSDK/Core/phase2_abi.h' 'EC_PHASE2_API_MAJOR')+'.'+(Read-VersionMacro 'sdk/JiangHuWorldSDK/Core/phase2_abi.h' 'EC_PHASE2_API_MINOR')
$buildInfoPath = Join-Path $projectRoot 'artifacts/packaging/build-info.json'
New-Item -ItemType Directory -Path (Split-Path -Parent $buildInfoPath) -Force | Out-Null
[pscustomobject]@{
    source_commit=$Commit.ToLowerInvariant()
    plugin_name=$metadata.name
    plugin_entry=$metadata.entry
    jianghu_world_version=$metadata.version
    eternal_version=$metadata.version # legacy consumers
    sdk_core_api=$coreApi
    sdk_phase2_api=$phase2Api
    sdk_module_abi=$moduleAbi
    levilamina=$buildLock.levilamina
    bds=$buildLock.bds
    client=$buildLock.client
    levilamina_commit=$buildLock.levilamina_commit
    bedrockdata=$buildLock.bedrockdata.version
    sqlite=$buildLock.sqlite.version
    llvm=$buildLock.llvm.version
    xmake=$buildLock.xmake.version
    platform=$buildLock.platform
    language='C++20'
    runtime='MD'
    bds_validation='REAL BDS TEST REQUIRED'
} | ConvertTo-Json | Set-Content -LiteralPath $buildInfoPath -Encoding utf8
$files = @(
    @{source='bin/JiangHuWorld/JiangHuWorldHost.dll';entry='JiangHuWorld/JiangHuWorldHost.dll'},
    @{source='packaging/JiangHuWorld/manifest.json';entry='JiangHuWorld/manifest.json'},
    @{source='config/modules.example.json';entry='JiangHuWorld/config/modules.example.json'},
    @{source='config/core.example.json';entry='JiangHuWorld/config/core/core.example.json'},
    @{source='LICENSE';entry='JiangHuWorld/LICENSE'},
    @{source='NOTICE';entry='JiangHuWorld/NOTICE'},
    @{source='THIRD_PARTY_NOTICES.md';entry='JiangHuWorld/THIRD_PARTY_NOTICES.md'},
    @{source='artifacts/packaging/build-info.json';entry='JiangHuWorld/resources/build-info.json'}
)
foreach ($license in Get-ChildItem -LiteralPath (Join-Path $projectRoot 'third_party/licenses') -Recurse -File) {
    $relative = $license.FullName.Substring($projectRoot.Length+1).Replace([char]92,[char]47)
    $files += @{source=$relative;entry=('JiangHuWorld/'+$relative)}
}
foreach ($name in @('JiangHuWorldCore','JiangHuWorldCommerce','JiangHuWorldLife','JiangHuWorldWorld','JiangHuWorldContent','JiangHuWorldManagement','JiangHuWorldPresentation','JiangHuWorldEncounters')) {
    $files += @{source=('bin/JiangHuWorld/modules/'+$name+'.dll');entry=('JiangHuWorld/modules/'+$name+'.dll')}
}
# Ship original optional Fenghua resources as data only. No default server
# installation or required-pack setting is added; no broad directory copy.
$packRoot = 'resources/JiangHuWorldFenghua'
$files += @{source=($packRoot+'/manifest.json');entry=('JiangHuWorld/'+$packRoot+'/manifest.json')}
foreach ($style in @('breeze','ember','frost','gold','ink','sakura')) {
    foreach ($relative in @(('particles/eternal_fenghua_'+$style+'.json'),('textures/eternal_fenghua/'+$style+'.png'))) {
        $path = $packRoot+'/'+$relative
        $files += @{source=$path;entry=('JiangHuWorld/'+$path)}
    }
}
if (@($files | Where-Object { $_.entry.EndsWith('.dll') }).Count -ne 9 -or $files.Count -ne 53) { throw 'Production package must contain exactly 9 DLLs / 53 allowlisted files' }
foreach ($file in $files) {
    $path = Join-Path $projectRoot $file.source
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Release input missing: $($file.source)" }
    if ($file.source.EndsWith('.dll')) {
        $stream = [IO.File]::OpenRead($path)
        try { if ($stream.ReadByte() -ne 77 -or $stream.ReadByte() -ne 90) { throw "Not a PE DLL: $($file.source)" } }
        finally { $stream.Dispose() }
    }
}
$dist = Join-Path $projectRoot 'dist'
New-Item -ItemType Directory -Path $dist -Force | Out-Null
$archivePath = Join-Path $dist ('JiangHuWorld-'+$Commit.ToLowerInvariant()+'-windows-x64.zip')
Add-Type -AssemblyName System.IO.Compression
$archiveStream = [IO.File]::Open($archivePath,[IO.FileMode]::Create)
$archive = [IO.Compression.ZipArchive]::new($archiveStream,[IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in ($files | Sort-Object entry)) {
        $entry = $archive.CreateEntry($file.entry,[IO.Compression.CompressionLevel]::Optimal)
        $sourceStream = [IO.File]::OpenRead((Join-Path $projectRoot $file.source))
        $entryStream = $entry.Open()
        try { $sourceStream.CopyTo($entryStream) } finally { $entryStream.Dispose(); $sourceStream.Dispose() }
    }
} finally { $archive.Dispose(); $archiveStream.Dispose() }
$archive = [IO.Compression.ZipFile]::OpenRead($archivePath)
try {
    if ($archive.Entries.Count -ne $files.Count) { throw 'Production ZIP entry count changed' }
    $names = @($archive.Entries.FullName)
    # Compare the actual archive to every selected input. Case-only aliases,
    # duplicate paths and substitutions must not pass a count-only scan.
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($file in $files) {
        if (-not $seen.Add($file.entry)) { throw "Duplicate release path: $($file.entry)" }
        $entry = $archive.GetEntry($file.entry)
        if (-not $entry -or $entry.FullName -cne $file.entry) { throw "Missing release path: $($file.entry)" }
        $stream = $entry.Open()
        try { $digest = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
        finally { $stream.Dispose() }
        $source = Join-Path $projectRoot $file.source
        if ($digest -ne (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash) {
            throw "Production ZIP differs from its input: $($file.entry)"
        }
    }
    Write-Output "PASS production ZIP readback: $($seen.Count) paths and SHA256 digests matched"
    if (@($names | Where-Object { $_ -notlike 'JiangHuWorld/*' -or $_ -match '(?i)(?:validation|testconsumer|corevalidation|(?:^|/)(?:data|logs|worlds|private|artifacts)/|\.(?:pdb|db|log)$)' }).Count) { throw 'Non-production content leaked into the release ZIP' }
    if (@($names | Where-Object { $_.EndsWith('.dll') }).Count -ne 9) { throw 'Production ZIP DLL count changed' }
} finally { $archive.Dispose() }
$hash = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
($hash+'  '+[IO.Path]::GetFileName($archivePath)) | Set-Content -LiteralPath ($archivePath+'.sha256') -Encoding ascii
Write-Output ('Package: '+$archivePath)
Write-Output ('SHA256: '+$hash)
Write-Output 'PASS production ZIP allowlist: 53 files / 9 DLLs, including optional Fenghua sources; no validation binaries, private data or logs'
