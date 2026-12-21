param([string]$Python = 'python')
. (Join-Path $PSScriptRoot 'NativeToolchain.ps1')
. (Join-Path $PSScriptRoot 'Test-Manifest.ps1')
$build = Join-Path $projectRoot 'artifacts/portable'
$output = Join-Path $projectRoot 'bin/tests'
New-Item -ItemType Directory -Path $output -Force | Out-Null
Push-Location -LiteralPath $projectRoot
try {
    & $Python 'sdk/JiangHuWorldSDK/tests/validate_sdk.py' '--clang' (Join-Path $llvmBinPath 'clang.exe')
    if ($LASTEXITCODE -ne 0) { throw 'SDK contract/layout checks failed' }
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
    $sqlite = $sqliteSource
    $flags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldCore/domain","/I$projectRoot/modules/JiangHuWorldCore/api","/I$projectRoot/modules/JiangHuWorldCore/runtime","/I$projectRoot/host/JiangHuWorldHost/runtime","/I$projectRoot/host/JiangHuWorldHost/native")
    $runtimeLibraries = @('msvcrt.lib','msvcprt.lib','vcruntime.lib','ucrt.lib','kernel32.lib')
    $cases = @(
        @{name='CoreDomainTests';sources=@('tests/JiangHuWorldCore/core_tests.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj')},
        @{name='Phase2DomainTests';sources=@('tests/JiangHuWorldCore/phase2_domain_tests.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj')},
        @{name='CommerceDomainTests';sources=@('tests/JiangHuWorldCommerce/commerce_tests.cpp');extra=@('modules_JiangHuWorldCommerce_domain_Commerce.cpp.obj','modules_JiangHuWorldCommerce_domain_Sha256.cpp.obj','sqlite3.obj')},
        @{name='ContentDomainTests';sources=@('tests/JiangHuWorldContent/content_tests.cpp');extra=@('modules_JiangHuWorldContent_domain_Content.cpp.obj','sqlite3.obj')},
        @{name='EncountersDomainTests';sources=@('tests/JiangHuWorldEncounters/encounters_tests.cpp','modules/JiangHuWorldEncounters/domain/Encounters.cpp');extra=@('sqlite3.obj')},
        @{name='ManagementDomainTests';sources=@('tests/JiangHuWorldManagement/management_tests.cpp','modules/JiangHuWorldManagement/domain/Journal.cpp');extra=@('sqlite3.obj')},
        @{name='WorldDomainTests';sources=@('tests/JiangHuWorldWorld/world_tests.cpp','modules/JiangHuWorldWorld/domain/World.cpp');extra=@('sqlite3.obj')},
        @{name='LifeCheckinClosureTests';sources=@('tests/JiangHuWorldLife/checkin_closure_tests.cpp','modules/JiangHuWorldLife/domain/Life.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj')},
        @{name='PresentationTests';sources=@('tests/JiangHuWorldPresentation/presentation_tests.cpp','modules/JiangHuWorldPresentation/Module.cpp','modules/JiangHuWorldPresentation/domain/Presentation.cpp');extra=@('sqlite3.obj')},
        @{name='Phase2RuntimeTests';sources=@('tests/JiangHuWorldCore/phase2_runtime_tests.cpp','modules/JiangHuWorldCore/runtime/Runtime.cpp','modules/JiangHuWorldCore/api/ApiService.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj');libraries=@('bcrypt.lib')},
        @{name='SyntheticMultiUserTests';sources=@('tests/JiangHuWorldCore/synthetic_multi_user_tests.cpp','modules/JiangHuWorldCore/runtime/Runtime.cpp','modules/JiangHuWorldCore/api/ApiService.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj');libraries=@('bcrypt.lib')},
        @{name='ProductionRuntimeIsolationTests';sources=@('tests/JiangHuWorldCore/production_runtime_tests.cpp','modules/JiangHuWorldCore/runtime/Runtime.cpp','modules/JiangHuWorldCore/api/ApiService.cpp');extra=@('modules_JiangHuWorldCore_domain_Core.cpp.obj','modules_JiangHuWorldCore_domain_Sha256.cpp.obj','sqlite3.obj');libraries=@('bcrypt.lib')},
        @{name='CoreApiTests';sources=@('tests/JiangHuWorldCore/api_service_test.cpp','modules/JiangHuWorldCore/api/ApiService.cpp');extra=@()},
        @{name='HostRuntimeTests';sources=@('tests/JiangHuWorldHost/runtime_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='Phase2NativeBridgeTests';sources=@('tests/Host/phase2_native_bridge_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='EternalExampleContracts';sources=@('templates/JiangHuWorldModule/Module.cpp','templates/JiangHuWorldModule/tests/ModuleContract.cpp');extra=@()},
        @{name='ModuleArtifactTests';sources=@('tests/Host/real_module_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='EightModuleTests';sources=@('tests/Host/eight_module_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='ConfigTests';sources=@('tests/Host/config_tests.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='SDKCppTests';sources=@('sdk/JiangHuWorldSDK/tests/cpp_headers.cpp');extra=@()},
        @{name='Phase2ClientContracts';sources=@('sdk/JiangHuWorldSDK/tests/phase2_client_contract.cpp');extra=@()},
        @{name='ValidationModuleTests';sources=@('tests/Host/validation_module_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@()},
        @{name='ConsumerModuleTests';sources=@('tests/Host/consumer_module_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@('sqlite3.obj')},
        @{name='ProductionIsolationTests';sources=@('tests/Host/production_isolation_tests.cpp');extra=@()}
        @{name='CommerceModuleTests';sources=@('tests/Host/commerce_module_tests.cpp','host/JiangHuWorldHost/runtime/Host.cpp','host/JiangHuWorldHost/runtime/Config.cpp');extra=@('sqlite3.obj')}
    )
    foreach ($case in $cases) {
        if ($case.name -eq 'Phase2RuntimeTests' -and (Test-Path -LiteralPath 'modules/JiangHuWorldCore/api/Phase2Service.cpp' -PathType Leaf)) {
            $case.sources += 'modules/JiangHuWorldCore/api/Phase2Service.cpp'
        }
        $objects = @()
        $caseFlags = $flags
        if ($case.name -eq 'CommerceDomainTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldCommerce/domain") }
        if ($case.name -eq 'ContentDomainTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldContent/domain") }
        if ($case.name -eq 'EncountersDomainTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldEncounters/domain") }
        if ($case.name -eq 'ManagementDomainTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldManagement/domain") }
        if ($case.name -eq 'WorldDomainTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldWorld/domain") }
        if ($case.name -eq 'LifeCheckinClosureTests') { $caseFlags = $nativeCompilerArguments + @('/UNDEBUG',"/I$sqlite","/I$projectRoot/modules/JiangHuWorldLife/domain","/I$projectRoot/modules/JiangHuWorldCore/domain") }
        if ($case.name -in @('Phase2RuntimeTests','SyntheticMultiUserTests')) { $caseFlags += @('/DETERNAL_CORE_RUNTIME_TESTING','/DETERNAL_CORE_VALIDATION_BUILD') }
        foreach ($source in $case.sources) {
            $object = Join-Path $build ('test_'+$case.name+'_'+$source.Replace('/','_')+'.obj')
            & $nativeCompiler @caseFlags '/DETERNAL_MODULE_BUILD' '/c' (Join-Path $projectRoot $source) ('/Fo'+$object)
            if ($LASTEXITCODE -ne 0) { throw "Test compilation failed: $source" }
            $objects += $object
        }
        $objects += @($case.extra | ForEach-Object { Join-Path $build $_ })
        $executable = Join-Path $output ($case.name+'.exe')
        $testLibraries = $runtimeLibraries
        if ($case.libraries) { $testLibraries += $case.libraries }
        & $nativeLinker @nativeLinkerArguments ('/OUT:'+ $executable) @objects @testLibraries
        if ($LASTEXITCODE -ne 0) { throw "Test link failed: $($case.name)" }
        $argumentMap = @{
            'ModuleArtifactTests'      = @('bin/JiangHuWorld')
            'EightModuleTests'         = @('bin/JiangHuWorld','bin/validation')
            'ValidationModuleTests'    = @('bin/JiangHuWorld','bin/validation/CoreValidationModule.dll')
            'ConsumerModuleTests'      = @('bin/JiangHuWorld','bin/validation/JiangHuWorldCoreValidation.dll','bin/validation/EternalTestConsumer.dll')
            'ProductionIsolationTests' = @('bin/JiangHuWorld/modules/JiangHuWorldCore.dll','bin/validation/JiangHuWorldCoreValidation.dll')
            'CommerceModuleTests'      = @('bin/JiangHuWorld','bin/validation/JiangHuWorldCoreValidation.dll','bin/validation/EternalCommerceValidation.dll')
        }
        $arguments = @()
        if ($argumentMap.ContainsKey($case.name)) { $arguments = $argumentMap[$case.name] }
        $testOutput = @(& $executable @arguments 2>&1)
        $testExit = $LASTEXITCODE
        $testOutput | Out-Host
        Add-TestResult $case.name $testOutput $(if ($testExit -eq 0) {'PASS'} else {'FAIL'})
        if ($testExit -ne 0) { throw "Test failed: $($case.name)" }
    }
    & (Join-Path $PSScriptRoot 'Test-ProductionArtifacts.ps1') -Report 'artifacts/portable/production-isolation.json'
    Add-TestResult 'ProductionArtifactScan'
    & (Join-Path $PSScriptRoot 'Test-NativeBoundary.ps1') -SourceOnly
    if ($LASTEXITCODE -ne 0) { throw 'Cross-module source boundary failed' }
    Add-TestResult 'SourceBoundaryChecks'
    & (Join-Path $PSScriptRoot 'Test-PublicTree.ps1') -WorkingTree
    if ($LASTEXITCODE -ne 0) { throw 'Public working-tree audit failed' }
    Add-TestResult 'PublicTreeAudit'
} finally { Write-TestManifest 'artifacts/portable/test-manifest.json'; Pop-Location }
