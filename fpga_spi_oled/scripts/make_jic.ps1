# Regenerate the JTAG-Indirect (JIC) file used to store the bitstream in the
# board's EPCS4 configuration flash, so the FPGA boots from it at power-up.
#
# Usage: powershell -ExecutionPolicy Bypass -File .\scripts\make_jic.ps1
# ASCII only: PowerShell 5.1 reads .ps1 as ANSI.
param(
    [string]$QuartusBin = 'D:\intelFPGA\17.1\quartus\bin64',
    [string]$Revision   = 'spi_frame_oled',
    [string]$ConfigDevice = 'EPCS4',      # board has EPCS4 (4 Mbit)
    [string]$FpgaDevice   = 'EP4CE6'      # device that acts as flash loader
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$par  = Join-Path $root 'par'
$cpf  = Join-Path $QuartusBin 'quartus_cpf.exe'

if (-not (Test-Path $cpf))    { throw "quartus_cpf not found: $cpf" }
if (-not (Test-Path (Join-Path $par "$Revision.sof"))) { throw "missing $Revision.sof, run build.ps1 first" }

# Quartus 17.1 crashes in atcl_package_require when HOME is empty.
if (-not [string]::IsNullOrEmpty($env:USERPROFILE)) { $env:HOME = $env:USERPROFILE }

Push-Location $par
try {
    & $cpf -c -d $ConfigDevice -s $FpgaDevice "$Revision.sof" "$Revision.jic" 2>&1 |
        Select-String -Pattern 'Info: Command|Error|Warning|successful'
    if ($LASTEXITCODE -ne 0) { throw "quartus_cpf failed ($LASTEXITCODE)" }

    $jic = Join-Path $par "$Revision.jic"
    Write-Output ""
    Write-Output "OK: $jic"
    Write-Output "    size = $((Get-Item $jic).Length) bytes (EPCS4 = 524288 bytes total)"
    Write-Output ""
    Write-Output "Next: Quartus Programmer -> Mode: JTAG -> Add File: $Revision.jic"
    Write-Output "      tick Program/Configure (+ Verify) -> Start -> power cycle"
}
finally { Pop-Location }
