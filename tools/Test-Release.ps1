param([string]$Xmake = 'xmake', [string]$Python = 'python')
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'BuildPaths.ps1')
. (Join-Path $PSScriptRoot 'Test-Manifest.ps1')
# Run independent test binaries even if an earlier test returns nonzero.
# A failing suite still blocks packaging, and setup/build failures stop immediately.
$failedSuites = [Collections.Generic.List[string]]::new()
function Invoke-ReleaseTest([string]$Name, [string[]]$Arguments = @()) {
    & $Xmake 'build' $Name
    if ($LASTEXITCODE -ne 0) { throw "Test build failed: $Name" }
    $testOutput = @(& (Join-Path $projectRoot ('bin/tests/'+$Name+'.exe')) @Arguments 2>&1)
    $testExit = $LASTEXITCODE
    $testOutput | Out-Host
    Add-TestResult $Name $testOutput $(if ($testExit -eq 0) {'PASS'} else {'FAIL'})
    if ($testExit -ne 0) {
        $failedSuites.Add($Name)
        Write-Warning "Test failed: $Name (exit $testExit)"
    }
}
Push-Location -LiteralPath $projectRoot
try {
    & $Python 'sdk/JiangHuWorldSDK/tests/validate_sdk.py' '--clang' (Join-Path $llvmBinPath 'clang.exe')
    if ($LASTEXITCODE -ne 0) { throw 'Public SDK contract/layout checks failed' }
    foreach ($probe in @('module_abi_layout.c','phase2_abi_layout.c','native_ingress_layout.c')) {
        foreach ($language in @('c','c++')) {
            $standard = if ($language -eq 'c') { 'c11' } else { 'c++20' }
            & (Join-Path $llvmBinPath 'clang.exe') '--target=x86_64-pc-windows-msvc' '-ffreestanding' '-fsyntax-only' '-Wall' '-Wextra' '-Werror' '-x' $language ('-std='+$standard) ('sdk/JiangHuWorldSDK/tests/'+$probe)
            if ($LASTEXITCODE -ne 0) { throw "SDK layout checks failed: $probe ($language)" }
        }
    }
    Add-TestResult 'SDKLayoutChecks'
    $marketAuditOutput = @(& $Python 'tools/Audit-MarketRecipes.py' '--self-test' 2>&1)
    $marketAuditExit = $LASTEXITCODE
    $marketAuditOutput | Out-Host
    Add-TestResult 'MarketRecipeCertificateTests' $marketAuditOutput $(if ($marketAuditExit -eq 0) {'PASS'} else {'FAIL'})
    if ($marketAuditExit -ne 0) { throw 'Market recipe certificate tests failed' }
    foreach ($name in @('CoreDomainTests','Phase2DomainTests','CommerceDomainTests','ContentDomainTests','EncountersDomainTests','ManagementDomainTests','WorldDomainTests','LifeCheckinClosureTests','PresentationTests','Phase2RuntimeTests','SyntheticMultiUserTests','ProductionRuntimeIsolationTests','CoreApiTests','HostRuntimeTests','Phase2NativeBridgeTests','EternalExampleContracts','ConfigTests','SDKCppTests','Phase2ClientContracts')) {
        Invoke-ReleaseTest $name
    }
    Invoke-ReleaseTest 'ModuleArtifactTests' @('bin/JiangHuWorld')
    foreach ($fixture in @('CoreValidationModule','JiangHuWorldCoreValidation','EternalTestConsumer','EternalCommerceValidation','EternalManagementValidation')) {
        & $Xmake 'build' $fixture
        if ($LASTEXITCODE -ne 0) { throw "Independent validation DLL build failed: $fixture" }
    }
    Invoke-ReleaseTest 'ValidationModuleTests' @('bin/JiangHuWorld','bin/validation/CoreValidationModule.dll')
    Invoke-ReleaseTest 'ConsumerModuleTests' @('bin/JiangHuWorld','bin/validation/JiangHuWorldCoreValidation.dll','bin/validation/EternalTestConsumer.dll')
    Invoke-ReleaseTest 'ProductionIsolationTests' @('bin/JiangHuWorld/modules/JiangHuWorldCore.dll','bin/validation/JiangHuWorldCoreValidation.dll')
    Invoke-ReleaseTest 'CommerceModuleTests' @('bin/JiangHuWorld','bin/validation/JiangHuWorldCoreValidation.dll','bin/validation/EternalCommerceValidation.dll')
    Invoke-ReleaseTest 'EightModuleTests' @('bin/JiangHuWorld','bin/validation')
    & (Join-Path $PSScriptRoot 'Test-ProductionArtifacts.ps1') -Report 'artifacts/ci/production-isolation.json'
    Add-TestResult 'ProductionArtifactScan'
    & (Join-Path $PSScriptRoot 'Test-PublicTree.ps1')
    if ($LASTEXITCODE -ne 0) { throw 'Public source audit failed' }
    Add-TestResult 'PublicTreeAudit'
    & (Join-Path $PSScriptRoot 'Test-NativeBoundary.ps1') -SourceOnly
    if ($LASTEXITCODE -ne 0) { throw 'Cross-module source boundary failed' }
    Add-TestResult 'SourceBoundaryChecks'
    if ($failedSuites.Count) {
        throw ('Failed release tests: ' + ($failedSuites -join ', '))
    }
} finally { Write-TestManifest 'artifacts/ci/test-manifest.json'; Pop-Location }
