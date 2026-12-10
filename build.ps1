# Builds ns2mcp.nro (NRO UI) and ns2mcp_plugin.nso (headless background plugin)
# with the devkitPro Switch 2 toolchain (libounce).
# Run:  powershell -ExecutionPolicy Bypass -File .\build.ps1 [-Clean]
param([switch]$Clean)
$ErrorActionPreference = "Stop"

$win = $PSScriptRoot
$msys = "/" + $win.Substring(0, 1).ToLower() + (($win.Substring(2)) -replace '\\', '/')

$bash = "C:\devkitPro\msys2\usr\bin\bash.exe"
if ($env:DEVKITPRO_MSYS) {
    $cand = Join-Path $env:DEVKITPRO_MSYS "usr\bin\bash.exe"
    if (Test-Path $cand) { $bash = $cand }
}
if (-not (Test-Path $bash)) { throw "msys2 bash.exe not found at $bash" }

$pre = "export DEVKITPRO=/opt/devkitpro; " +
       "export DEVKITARM=/opt/devkitpro/devkitARM; " +
       "export PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:/usr/bin:/bin; " +
       "cd '$msys'; "
if ($Clean) { $pre += "make clean >/dev/null 2>&1; make -f Makefile.plugin clean >/dev/null 2>&1; " }

$rc = 0
& $bash -lc ($pre + "make -j4")
if ($LASTEXITCODE -ne 0) { $rc = $LASTEXITCODE }
& $bash -lc ($pre + "make -f Makefile.plugin -j4")
if ($LASTEXITCODE -ne 0) { $rc = $LASTEXITCODE }
exit $rc
