param([string]$PythonPath = '', [switch]$IncludeQqDependencies, [switch]$BuildOriginalWeFlow)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$node = (Get-Command node -ErrorAction Stop).Source
& $node (Join-Path $PSScriptRoot 'project-config.mjs')
if ($LASTEXITCODE -ne 0) { throw 'Project config preparation failed.' }
$config = Get-Content (Join-Path $root 'config\wechatagent.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if (-not $PythonPath) { $PythonPath = $config.runtime.python }
$python = (Get-Command $PythonPath -ErrorAction Stop).Source
function Install-Npm([string]$Directory,[bool]$Legacy) {
    Push-Location $Directory
    try {
        $arguments = @('ci','--ignore-scripts','--no-audit','--no-fund','--prefer-offline')
        if ($Legacy) { $arguments += '--legacy-peer-deps' }
        & npm.cmd @arguments
        if ($LASTEXITCODE -ne 0) { throw ('npm ci failed in '+$Directory) }
    } finally { Pop-Location }
}
Install-Npm (Join-Path $root 'packages\dsh-social-bridge-plugin') $false
& $python -m pip install --only-binary=:all: -r (Join-Path $PSScriptRoot 'reader-requirements.txt')
if ($LASTEXITCODE -ne 0) { throw 'Independent reader dependency installation failed.' }
if ($BuildOriginalWeFlow) {
Install-Npm (Join-Path $root 'components\WeFlowComplete') $true
Push-Location (Join-Path $root 'components\WeFlowComplete')
try {
    if (-not (Test-Path -LiteralPath 'node_modules\electron\dist\electron.exe')) {
        & $node 'node_modules\electron\install.js'
        if ($LASTEXITCODE -ne 0) { throw 'Electron runtime download failed.' }
    }
    & npm.cmd run postinstall
    if ($LASTEXITCODE -ne 0) { throw 'WeFlow native runtime preparation failed.' }
    & $node 'node_modules\typescript\bin\tsc' --noEmit
    if ($LASTEXITCODE -ne 0) { throw 'WeFlow typecheck failed.' }
    & $node 'node_modules\vite\bin\vite.js' build
    if ($LASTEXITCODE -ne 0) { throw 'WeFlow build failed.' }
} finally { Pop-Location }
}
if ($IncludeQqDependencies) { Install-Npm (Join-Path $root 'components\qq-bridge') $false }
& $python -m pip check
if ($LASTEXITCODE -ne 0) { throw 'Python dependency conflicts detected.' }
Write-Output ('Install the local plugin in DSH Desktop: '+(Join-Path $root 'packages\dsh-social-bridge-plugin'))
Write-Output 'Dependencies installed. For WeChat-Hook, build the native component and prepare the matching client as described in docs/WECHAT_HOOK.md. Then start WeChatAgent.cmd.'
