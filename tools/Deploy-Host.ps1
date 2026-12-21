param([string]$ServerRoot, [string]$BuildRoot)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $ServerRoot) { $ServerRoot = Join-Path $projectRoot 'server' }
if (-not $BuildRoot) { $BuildRoot = Join-Path $projectRoot 'bin/JiangHuWorld' }
$server = [IO.Path]::GetFullPath($ServerRoot)
$build = [IO.Path]::GetFullPath($BuildRoot)
if (-not (Test-Path -LiteralPath (Join-Path $server 'server.properties'))) { throw 'BDS server.properties is required' }
foreach ($process in Get-CimInstance Win32_Process -Filter "Name='bedrock_server_mod.exe' OR Name='bedrock_server.exe'") {
    if ($process.ExecutablePath -and [IO.Path]::GetDirectoryName($process.ExecutablePath) -eq $server) {
        throw 'Server is running. Stop gracefully before replacing DLLs.'
    }
}
$pluginRoot = Join-Path $server 'plugins'
foreach ($plugin in Get-ChildItem -LiteralPath $pluginRoot -Directory) {
    if ($plugin.Name -eq 'Eternal') { throw 'Legacy Eternal installation detected. Keep it intact and use a separate, clean JiangHuWorld instance.' }
    if ($plugin.Name -notin @('LeviLamina','JiangHuWorld')) { throw "Remove the obsolete runtime plugin before deployment: $($plugin.Name)" }
}
$moduleNames = @('JiangHuWorldCore','JiangHuWorldCommerce','JiangHuWorldLife','JiangHuWorldWorld','JiangHuWorldContent','JiangHuWorldManagement','JiangHuWorldPresentation','JiangHuWorldEncounters')
foreach ($file in @('JiangHuWorldHost.dll') + @($moduleNames | ForEach-Object { 'modules/'+$_+'.dll' })) {
    if (-not (Test-Path -LiteralPath (Join-Path $build $file) -PathType Leaf)) { throw "Built DLL missing: $file" }
}
$target = Join-Path $pluginRoot 'JiangHuWorld'
if ((Test-Path -LiteralPath (Join-Path $target 'EternalHost.dll')) -or
    (Test-Path -LiteralPath (Join-Path $target 'modules/EternalCore.dll'))) {
    throw 'The pre-JiangHuWorld Host/Core layout cannot be upgraded in place. Use a clean test instance.'
}
$existingConfig = Join-Path $target 'config/modules.json'
if (Test-Path -LiteralPath $existingConfig) {
    $installed = Get-Content -Raw -LiteralPath $existingConfig | ConvertFrom-Json
    $core = @($installed.modules | Where-Object id -eq 'core')
    if ($core.Count -ne 1 -or $core[0].path -cne 'modules/JiangHuWorldCore.dll') {
        throw 'Existing core mapping does not match JiangHuWorld. No files were changed.'
    }
}
New-Item -ItemType Directory -Path $target,(Join-Path $target 'modules'),(Join-Path $target 'config') -Force | Out-Null
foreach ($directory in @('data','logs','resources')) {
    $path = Join-Path $target $directory
    if (-not (Test-Path -LiteralPath $path)) { New-Item -ItemType Directory -Path $path | Out-Null }
}
Copy-Item -LiteralPath (Join-Path $build 'JiangHuWorldHost.dll') -Destination (Join-Path $target 'JiangHuWorldHost.dll') -Force
foreach ($name in $moduleNames) {
    Copy-Item -LiteralPath (Join-Path $build ('modules/'+$name+'.dll')) -Destination (Join-Path $target ('modules/'+$name+'.dll')) -Force
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'packaging/JiangHuWorld/manifest.json') -Destination (Join-Path $target 'manifest.json') -Force
$example = Join-Path $projectRoot 'config/modules.example.json'
Copy-Item -LiteralPath $example -Destination (Join-Path $target 'config/modules.example.json') -Force
if (-not (Test-Path -LiteralPath $existingConfig)) { Copy-Item -LiteralPath $example -Destination $existingConfig }
$coreConfig = Join-Path $target 'config/core'
New-Item -ItemType Directory -Path $coreConfig -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $projectRoot 'config/core.example.json') -Destination (Join-Path $coreConfig 'core.example.json') -Force
Write-Output 'Deployed JiangHuWorldHost and internal modules; existing configuration was preserved. No server startup was performed.'
