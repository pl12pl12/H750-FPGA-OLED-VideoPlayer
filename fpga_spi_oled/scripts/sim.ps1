# Simulation: ModelSim self-checking testbench
#   powershell -ExecutionPolicy Bypass -File .\scripts\sim.ps1
param(
    [string]$ModelSimBin = 'D:\intelFPGA\17.1\modelsim_ase\win32aloem',
    [string]$Top         = 'tb_spi_frame'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sim  = Join-Path $root 'sim'
$rtl  = Join-Path $root 'rtl'

if (-not (Test-Path (Join-Path $ModelSimBin 'vlog.exe'))) {
    throw "ModelSim not found: $ModelSimBin"
}

Push-Location $sim
try {
    if (Test-Path 'work') { Remove-Item -Recurse -Force 'work' }
    & (Join-Path $ModelSimBin 'vlib.exe') work | Out-Null
    & (Join-Path $ModelSimBin 'vlog.exe') -work work `
        (Join-Path $rtl 'top.v') (Join-Path $rtl 'spi_frame_oled.v') `
        (Join-Path $rtl 'key_debounce.v') (Join-Path $rtl 'key_ctl.v') (Join-Path $rtl 'beat_led.v') 'tb_spi_frame.v'
    if ($LASTEXITCODE -ne 0) { throw 'vlog failed' }

    # +acc keeps internal nets visible: the TB reads dut.frame_buf for byte-by-byte compare
    & (Join-Path $ModelSimBin 'vsim.exe') -c -quiet -voptargs='+acc' $Top -do 'run -all; quit -f' 2>&1 |
        Select-String -Pattern '^#|Error'

    Write-Host ''
    Write-Host 'Last line above should be: ==== TB PASS ====' -ForegroundColor Cyan
}
finally { Pop-Location }
