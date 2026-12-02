# Run the same host suite from Windows PowerShell 7 using the WSL toolchain.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '../../..')
try {
    & wsl.exe --exec bash ./firmware/stm32/tests/run_host_ci.sh
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
}
