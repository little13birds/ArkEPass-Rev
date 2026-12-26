param(
    [string]$SdRoot = "",
    [string]$SimExe = "",
    [string]$QemuDir = "",
    [switch]$NoCad,
    [switch]$NoQemu
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $SdRoot)  { $SdRoot  = Join-Path $RepoRoot "fixtures\qemu_sd" }
if (-not $SimExe)  { $SimExe  = Join-Path $RepoRoot "out\sim\Release\passport_sim.exe" }
if (-not $QemuDir) { $QemuDir = Join-Path $RepoRoot "out\qemu" }

if (-not (Test-Path $SdRoot)) {
    New-Item -ItemType Directory -Force -Path $SdRoot | Out-Null
}
if (-not (Test-Path $SimExe)) {
    Write-Error "Missing $SimExe. Run: python scripts/passport.py sim-build"
    exit 1
}

$env:PASSPORT_SIM_QEMU_DIR = $QemuDir
$localQemu = Join-Path $PSScriptRoot "runtime\qemu\qemu-system-arm.exe"
if (Test-Path $localQemu) { $env:PASSPORT_SIM_QEMU = $localQemu }

$simArgs = @("--sd-root", $SdRoot)
if ($NoCad)  { $simArgs += "--no-cad" }
if ($NoQemu) { $simArgs += "--no-qemu" }
Write-Host "Launching: $SimExe $($simArgs -join ' ')"
& $SimExe @simArgs
exit $LASTEXITCODE
