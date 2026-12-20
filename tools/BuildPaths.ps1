# Resolve the same versioned tools for the official and portable build scripts.
$buildLock = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'build-lock.json') -Raw | ConvertFrom-Json
$llvmBinPath = Join-Path $projectRoot ('.deps/LLVM-'+$buildLock.llvm.version+'/bin')
$sqliteSource = Join-Path $projectRoot $buildLock.sqlite.source
