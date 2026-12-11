# Command-line build for this Keil MDK project using ARM Compiler 5 (armcc/armasm/armlink).
#
# Why not UV4 -b?  UV4.exe carries a "requireAdministrator" manifest, so a plain
# `UV4.exe -b project.uvprojx -t Target` fails with "requires elevation" from a
# normal shell. This script drives the toolchain directly instead, which is
# enough to verify that both targets compile and link.
#
#   powershell -ExecutionPolicy Bypass -File .\MDK-ARM\build_cli.ps1 -Target Player
#   powershell -ExecutionPolicy Bypass -File .\MDK-ARM\build_cli.ps1 -Target Bootloader
#
# The source list is read from the uvprojx itself, so a wrong group definition
# in the Keil project shows up here as a build failure.
param(
    [Parameter(Mandatory = $true)][string]$Target,
    [string]$ArmCompilerBin = ''
)

# Windows PowerShell 5.1 turns native-tool stderr into terminating error
# records when ErrorActionPreference is Stop, so keep it Continue and rely on
# exit codes instead.
$ErrorActionPreference = 'Continue'

$dir = $PSScriptRoot
[System.IO.Directory]::SetCurrentDirectory($dir)

if (-not $ArmCompilerBin) {
    $candidates = @(
        'D:\Keil_v5\ARM\ARM_Compiler_5.06u7\bin',
        'C:\Keil_v5\ARM\ARM_Compiler_5.06u7\bin',
        'D:\Keil\ARM\ARMCC\bin',
        'C:\Keil\ARM\ARMCC\bin'
    )
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c 'armcc.exe')) { $ArmCompilerBin = $c; break }
    }
}
if (-not $ArmCompilerBin -or -not (Test-Path (Join-Path $ArmCompilerBin 'armcc.exe'))) {
    throw 'armcc not found; pass -ArmCompilerBin <path to ARM_Compiler_5.06u7\bin>'
}

$armcc   = Join-Path $ArmCompilerBin 'armcc.exe'
$armasm  = Join-Path $ArmCompilerBin 'armasm.exe'
$armlink = Join-Path $ArmCompilerBin 'armlink.exe'

$proj   = Join-Path $dir 'H750_Badapple.uvprojx'
$outDir = Join-Path $dir "build_cli_$Target"
if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
New-Item -ItemType Directory -Path $outDir | Out-Null

# ---------------- read target settings out of the project file ----------------
$doc = New-Object System.Xml.XmlDocument
$doc.Load($proj)

$tgt = $null
foreach ($t in $doc.Project.Targets.Target) {
    if ($t.SelectSingleNode('TargetName').InnerText -eq $Target) { $tgt = $t; break }
}
if ($null -eq $tgt) { throw "target '$Target' not found in uvprojx" }

$defineStr = $tgt.SelectSingleNode('TargetOption/TargetArmAds/Cads/VariousControls/Define').InnerText
$incStr    = $tgt.SelectSingleNode('TargetOption/TargetArmAds/Cads/VariousControls/IncludePath').InnerText

$defArgs = @()
foreach ($d in ($defineStr -split ',')) { if ($d.Trim()) { $defArgs += "-D$($d.Trim())" } }

$incArgs = @()
foreach ($i in ($incStr -split ';')) { if ($i.Trim()) { $incArgs += "-I$((Join-Path $dir $i.Trim()))" } }

$cSources = @()
$aSources = @()
foreach ($g in $tgt.SelectSingleNode('Groups').Group) {
    foreach ($f in $g.SelectSingleNode('Files').File) {
        # uVision marks files that must not build in this target with
        # CommonProperty/IncludeInBuild = 0; honour that here as well.
        $iib = $f.SelectSingleNode('FileOption/CommonProperty/IncludeInBuild')
        if (($null -ne $iib) -and ($iib.InnerText -eq '0')) { continue }

        $type = $f.SelectSingleNode('FileType').InnerText
        $path = Join-Path $dir $f.SelectSingleNode('FilePath').InnerText
        if ($type -eq '1') { $cSources += $path }
        elseif ($type -eq '2') { $aSources += $path }
    }
}

# Catch the mistake that uVision turns into "_1.o" objects: the same source
# listed in two groups of one target. Our per-basename object naming would
# silently overwrite instead, so check explicitly.
$dupNames = @($cSources + $aSources | ForEach-Object { Split-Path $_ -Leaf } |
             Group-Object | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name })
if ($dupNames.Count -gt 0) {
    throw "duplicate source names in target '$Target' (would build every one twice): $($dupNames -join ', ')"
}

Write-Output "target=$Target  C=$($cSources.Count)  ASM=$($aSources.Count)"
Write-Output "define=$defineStr"

# ---------------- scatter: RW data first in AXI SRAM (DMA-reachable) ----------------
$sct = Join-Path $outDir 'link.sct'
@"
LR_IROM1 0x08000000 0x00020000  {
  ER_IROM1 0x08000000 0x00020000  {
   *.o (RESET, +First)
   *(InRoot`$`$Sections)
   .ANY (+RO)
   .ANY (+XO)
  }
  RW_IRAM2 0x24000000 0x00080000  {
   .ANY (+RW +ZI)
  }
  RW_IRAM1 0x20000000 0x00020000  {
   .ANY (+RW +ZI)
  }
}
"@ | Set-Content -Path $sct -Encoding ASCII

$common = @('--cpu', 'Cortex-M7.fp.dp', '--apcs=interwork', '-c', '--c99', '--gnu', '-O1', '-g')

# ---------------- compile C ----------------
$objects  = @()
$errCount = 0
foreach ($src in $cSources) {
    $obj     = Join-Path $outDir ((Split-Path $src -Leaf) -replace '\.c$', '.o')
    $args    = $common + $defArgs + $incArgs + @('-o', $obj, $src)
    $logText = (& $armcc @args 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        Write-Output "---- FAILED: $(Split-Path $src -Leaf) ----"
        Write-Output $logText
        $errCount++
    }
    elseif ($logText -match 'warning') {
        $logText -split "`n" | Where-Object { $_ -match 'warning' } | ForEach-Object {
            Write-Output "  WARN $(Split-Path $src -Leaf): $($_.Trim())"
        }
    }
    $objects += $obj
}

# ---------------- assemble startup ----------------
foreach ($src in $aSources) {
    $obj     = Join-Path $outDir ((Split-Path $src -Leaf) -replace '\.s$', '.o')
    $args    = @('--cpu', 'Cortex-M7.fp.dp', '--pd', '__MICROLIB SETA 1', '-g', '-o', $obj, $src)
    $logText = (& $armasm @args 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        Write-Output "---- FAILED: $(Split-Path $src -Leaf) ----"
        Write-Output $logText
        $errCount++
    }
    $objects += $obj
}

if ($errCount -ne 0) { throw "$errCount file(s) failed to compile" }

# ---------------- link ----------------
$axf     = Join-Path $outDir "$Target.axf"
$args    = @('--cpu', 'Cortex-M7.fp.dp', '--library_type=microlib', '--strict',
             '--scatter', $sct, '--info', 'totals', '--summary_stderr',
             '-o', $axf) + $objects
$logText = (& $armlink @args 2>&1 | Out-String)
Write-Output $logText
if ($LASTEXITCODE -ne 0) { throw 'link failed' }

Write-Output "OK: $axf"
