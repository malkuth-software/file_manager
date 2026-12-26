[CmdletBinding()]
param(
    [string]$GoBin = $env:FILE_MANAGER_GO_BIN,
    [string]$RustBin = (Join-Path $env:USERPROFILE '.cargo\bin')
)

# Dot-source to prepare only this session. The toolchain is the pinned
# harness's (template_harness/harness/windows_toolchain.json: LLVM 23.1.7,
# CMake, Ninja and ccache from their own release archives; no MSYS2), restored
# under the workspace at .toolchain/ by harness/restore_local.py toolchain.
# restore_local.py env then writes CI's build environment (that toolchain
# first on PATH, the compiler launchers and the ccache settings the restored
# cache manifest records) to .ci/local-build-env.ps1, which this loads.
# The own runtime GUI.Forms and File Manager link is built by
# tools/build_native.py (gui_forms/tools/own_runtime.py build).
# Go and Rust are optional: only explicit research workflows use them; the
# shipped services come from the pinned backend bundle.
$ErrorActionPreference = 'Stop'
[string]$fileManagerRoot = Split-Path $PSScriptRoot -Parent
[string]$fileManagerHarness = Join-Path $fileManagerRoot 'template_harness\harness'
if (-not (Test-Path -LiteralPath (Join-Path $fileManagerHarness 'restore_local.py') -PathType Leaf)) {
    throw "Missing the pinned harness at $fileManagerHarness. Check it out first: python template_harness/harness/lock.py --lock harness.lock checkout template_harness (docs/adopting.md in the harness)."
}
$env:HARNESS_WORKSPACE = $fileManagerRoot
$env:HARNESS_PROJECT = Join-Path $fileManagerRoot 'template_harness\projects\file_manager.toml'
[string]$fileManagerStep = ''
foreach ($fileManagerStep in @('toolchain', 'env')) {
    & python -B (Join-Path $fileManagerHarness 'restore_local.py') $fileManagerStep --platform windows-x64
    if ($LASTEXITCODE -ne 0) {
        throw "harness/restore_local.py $fileManagerStep failed with exit code $LASTEXITCODE"
    }
}
[string]$fileManagerEnvironment = Join-Path $fileManagerRoot '.ci\local-build-env.ps1'
. $fileManagerEnvironment

if ([string]::IsNullOrWhiteSpace($GoBin)) {
    $GoBin = [Environment]::GetEnvironmentVariable('FILE_MANAGER_GO_BIN', 'User')
}
[string]$fileManagerToolBin = ''
foreach ($fileManagerToolBin in @($GoBin, $RustBin)) {
    if (-not [string]::IsNullOrWhiteSpace($fileManagerToolBin) -and
        (Test-Path -LiteralPath $fileManagerToolBin -PathType Container)) {
        $env:PATH = $env:PATH + ';' + (Resolve-Path -LiteralPath $fileManagerToolBin).Path
    }
}
if (-not [string]::IsNullOrWhiteSpace($GoBin)) {
    $env:FILE_MANAGER_GO_BIN = $GoBin
}
# Compiler names exactly as provider CI sets them.
$env:CC = 'clang'
$env:CXX = 'clang++'
$env:OBJCXX = 'clang++'

[string]$fileManagerToolName = ''
foreach ($fileManagerToolName in @('cmake', 'ninja', 'ccache', 'clang', 'clang++', 'lld-link', 'python', 'gh', 'go', 'cargo')) {
    [System.Management.Automation.ApplicationInfo[]]$fileManagerTools = @(Get-Command $fileManagerToolName -CommandType Application -ErrorAction SilentlyContinue)
    if ($fileManagerTools.Count -eq 0) {
        Write-Warning "$fileManagerToolName is not available in this session."
    } else {
        [System.Management.Automation.ApplicationInfo]$fileManagerTool = $fileManagerTools[0]
        Write-Host ('{0}: {1}' -f $fileManagerToolName, $fileManagerTool.Source)
    }
}
