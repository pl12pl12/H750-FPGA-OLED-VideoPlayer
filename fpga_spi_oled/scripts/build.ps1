# 编译: map -> fit -> asm -> sta
#   pwsh scripts/build.ps1
param(
    [string]$QuartusBin = 'D:\intelFPGA\17.1\quartus\bin64',
    [string]$Revision   = 'spi_frame_oled',
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$par  = Join-Path $root 'par'

if (-not (Test-Path (Join-Path $QuartusBin 'quartus_map.exe'))) {
    throw "找不到 Quartus: $QuartusBin"
}

# Quartus 17.1 in this environment crashes in atcl_package_require when HOME is
# empty (Internal Error ... atcl_tcl.cpp). Always point it at the user profile.
# IMPORTANT: keep this script ASCII-only - PowerShell 5.1 reads .ps1 as ANSI.
if (-not [string]::IsNullOrEmpty($env:USERPROFILE)) {
    $env:HOME = $env:USERPROFILE
}

if ($Clean) {
    foreach ($d in @('db', 'incremental_db')) {
        $p = Join-Path $par $d
        if (Test-Path $p) { Remove-Item -Recurse -Force $p }
    }
}

Push-Location $par
try {
    $steps = @(
        @{ exe = 'quartus_map'; label = 'Analysis & Synthesis' },
        @{ exe = 'quartus_fit'; label = 'Fitter' },
        @{ exe = 'quartus_asm'; label = 'Assembler' },
        @{ exe = 'quartus_sta'; label = 'Timing Analyzer' }
    )
    $fail = 0
    foreach ($s in $steps) {
        Write-Host "`n=== $($s.label) ===" -ForegroundColor Cyan
        & (Join-Path $QuartusBin "$($s.exe).exe") $Revision -c $Revision 2>&1 |
            Select-String -Pattern 'Error|Critical Warning|Warning \(|successful'
        if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: $($s.exe) exit=$LASTEXITCODE" -ForegroundColor Red; $fail++ }
    }

    if ($fail -eq 0) {
        Write-Host "`n=== Timing summary ===" -ForegroundColor Green
        Get-Content (Join-Path $par "$Revision.sta.summary") |
            Select-String -Pattern 'Setup|Hold|Recovery|Removal|Slack|TNS'
        Write-Host "`n=== Resources ===" -ForegroundColor Green
        Get-Content (Join-Path $par "$Revision.fit.summary") |
            Select-String -Pattern 'Status|logic elements|registers|memory bits|pins'
        Write-Host "`nOK: $(Join-Path $par "$Revision.sof")" -ForegroundColor Green
    } else {
        throw "$fail step(s) failed"
    }
}
finally { Pop-Location }
