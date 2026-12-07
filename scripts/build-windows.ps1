param(
    [string]$SdkRoot = '',
    [string]$SdkBin = '',
    [ValidateSet('CTP','Mini')][string]$Flavor = 'CTP',
    [string]$Compiler = '',
    [string]$QueueCompiler = '',
    [string]$CIncludePath = '',
    [string]$OutputDirectory = '',
    [switch]$MockOnly,
    [switch]$SkipTests
)
$ErrorActionPreference = 'Stop'

function Find-Tool([string]$Explicit, [string[]]$Names) {
    if ($Explicit) {
        if (-not (Test-Path -LiteralPath $Explicit -PathType Leaf)) {
            throw "Tool not found: $Explicit"
        }
        return (Resolve-Path -LiteralPath $Explicit).Path
    }
    foreach ($n in $Names) {
        $cmd = Get-Command $n -ErrorAction SilentlyContinue
        if ($cmd) { return $cmd.Source }
    }
    throw "Required tool not found ($($Names -join ', ')). Pass path explicitly."
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$includeDir = Join-Path $repoRoot 'include'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repoRoot 'build' }
$buildDir = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $buildDir -Force | Out-Null
$bridgeDll = Join-Path $buildDir 'ctp_bridge.dll'

$queueCxx = Find-Tool $QueueCompiler @('clang++', 'g++')

if ($MockOnly -or -not $SdkRoot) {
    Write-Host 'Building ctp_bridge.dll in MOCK-ONLY mode...'
    & $queueCxx -std=c++17 -O2 -static -shared -DCTP_BRIDGE_BUILD "-I$includeDir" `
        (Join-Path $repoRoot 'src\ctp_bridge.cpp') -o $bridgeDll
    if ($LASTEXITCODE -ne 0) { throw 'Windows mock bridge build failed.' }
} else {
    $sdkRootPath = (Resolve-Path -LiteralPath $SdkRoot).Path
    if (-not $SdkBin) {
        if ((Test-Path (Join-Path $sdkRootPath 'thostmduserapi_se.dll')) -or
            (Test-Path (Join-Path $sdkRootPath 'thostmduserapi.dll'))) {
            $SdkBin = $sdkRootPath
        } else {
            $SdkBin = Join-Path $sdkRootPath 'x64'
        }
    }
    $clPath = Find-Tool $Compiler @('cl.exe')
    $traderHeader = Get-Content -LiteralPath (Join-Path $sdkRootPath 'ThostFtdcTraderApi.h') -Raw
    $productionFactory = $traderHeader -match '(?s)CreateFtdcTraderApi\s*\([^;]*\bbool\b'

    $objPath = Join-Path $buildDir 'ctp_vendor_msvc.obj'
    if (-not $CIncludePath -and -not $env:INCLUDE) {
        $clangInc = Join-Path (Split-Path (Split-Path $queueCxx -Parent) -Parent) 'include'
        if (Test-Path (Join-Path $clangInc 'stddef.h')) { $CIncludePath = $clangInc }
    }
    $clArgs = @(
        '/nologo', '/c', '/std:c++17', '/Zl', '/GS-', '/GR-', '/EHs-c-', '/O2',
        '/DCTP_BRIDGE_BUILD', '/DCTP_ENABLE_AUTH',
        "/I$includeDir", "/I$sdkRootPath", "/Fo$objPath"
    )
    if ($CIncludePath) { $clArgs += "/I$CIncludePath" }
    if ($Flavor -eq 'Mini') { $clArgs += '/DCTP_MINI' }
    if ($productionFactory) { $clArgs += '/DCTP_FACTORY_PRODUCTION_MODE' }

    Write-Host "Compiling MSVC vendor adapter ($Flavor, productionFactory=$productionFactory)..."
    & $clPath @clArgs (Join-Path $repoRoot 'src\ctp_vendor_msvc.cpp')
    if ($LASTEXITCODE -ne 0) { throw 'MSVC vendor adapter compilation failed.' }

    $qArgs = @(
        '-std=c++17', '-O2', '-static', '-shared',
        '-DCTP_BRIDGE_BUILD', '-DCTP_VENDOR_ADAPTER',
        "-I$includeDir",
        (Join-Path $repoRoot 'src\ctp_bridge.cpp'),
        $objPath, '-lkernel32', '-o', $bridgeDll
    )
    if ($Flavor -eq 'Mini') { $qArgs += '-DCTP_MINI' }

    Write-Host 'Linking ctp_bridge.dll...'
    & $queueCxx @qArgs
    if ($LASTEXITCODE -ne 0) { throw 'Bridge DLL link failed.' }
}

if (-not $SkipTests) {
    $testExe = Join-Path $buildDir 'ctp_bridge_test.exe'
    $tArgs = @('-std=c++17', '-O2', '-static', "-I$includeDir", (Join-Path $repoRoot 'tests\bridge_test.cpp'), $bridgeDll, '-o', $testExe)
    if ($Flavor -eq 'Mini') { $tArgs += '-DCTP_MINI' }
    & $queueCxx @tArgs
    if ($LASTEXITCODE -ne 0) { throw 'Native test compilation failed.' }
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw 'Native test failed.' }
}

Write-Host "Built: $bridgeDll"
