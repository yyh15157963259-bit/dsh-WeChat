param(
    [Parameter(Mandatory = $true)]
    [string]$WeChatHookRoot
)

$ErrorActionPreference = 'Stop'
$module = Split-Path -Parent $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $module)
$hook = (Resolve-Path -LiteralPath $WeChatHookRoot).Path
$required = @(
    (Join-Path $hook 'include\httplib.h'),
    (Join-Path $hook 'include\json.hpp'),
    (Join-Path $hook 'minhook\include\MinHook.h')
)
foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Missing compatible host header: $path"
    }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'vswhere.exe not found'
}
$vs = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
if (-not $vs) { throw 'Visual C++ x64 toolchain not found' }
$devCmd = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'

$build = Join-Path ([IO.Path]::GetTempPath()) (
    'native-moments-tests-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null

$include = @(
    "/I$(Join-Path $root 'native\moments\src')",
    "/I$(Join-Path $root 'native\moments\integration')",
    "/I$(Join-Path $hook 'include')",
    "/I$(Join-Path $hook '3rdparty')",
    "/I$(Join-Path $hook 'minhook\include')",
    "/I$(Join-Path $hook 'xdb')"
)
$common = @('/nologo', '/std:c++20', '/EHsc', '/utf-8', '/W3') + $include

function Invoke-Compiler {
    param([string[]]$Arguments)
    $line = ($Arguments | ForEach-Object {
        '"' + ($_ -replace '"', '\"') + '"'
    }) -join ' '
    & cmd.exe /d /s /c (
        "call `"$devCmd`" -arch=x64 -host_arch=x64 >nul && cl.exe $line")
    if ($LASTEXITCODE -ne 0) { throw "Compiler failed with exit code $LASTEXITCODE" }
}

function Invoke-Test {
    param([string]$Name, [string[]]$LinkLibraries = @())
    $source = Join-Path $root "native\moments\tests\$Name.cpp"
    $exe = Join-Path $build "$Name.exe"
    $obj = Join-Path $build "$Name.obj"
    $arguments = $common + @($source, "/Fe:$exe", "/Fo:$obj")
    if ($LinkLibraries.Count) {
        $arguments += '/link'
        $arguments += $LinkLibraries
    }
    Invoke-Compiler $arguments
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "$Name failed with exit code $LASTEXITCODE" }
}

python (Join-Path $root 'native\moments\tests\verify-source.py')
if ($LASTEXITCODE -ne 0) { throw 'Source verification failed' }

Invoke-Test 'test-sns-wire'
Invoke-Test 'test-image-upload-evidence' @('bcrypt.lib')
Invoke-Test 'test-post-binding-receipt' @('bcrypt.lib')
Invoke-Test 'test-likes' @('bcrypt.lib')

$defines = @(
    '/DSNS_NATIVE_ENABLE_SUBMIT=1',
    '/DSNS_NATIVE_ENABLE_IMAGE_UPLOAD=1',
    '/DSNS_NATIVE_ENABLE_IMAGE_PUBLISH=1'
)
Invoke-Compiler ($common + $defines + @(
    '/c',
    (Join-Path $root 'native\moments\src\native_sns_candidate.cpp'),
    "/Fo:$(Join-Path $build 'native_sns_candidate.obj')"
))
Invoke-Compiler ($common + $defines + @(
    '/c',
    (Join-Path $root 'native\moments\integration\moments_routes.cpp'),
    "/Fo:$(Join-Path $build 'moments_routes.obj')"
))

Write-Host "PASS native Moments source checks; build=$build"
