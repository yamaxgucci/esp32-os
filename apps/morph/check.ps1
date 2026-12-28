# Drive MORPH.AXE in QEMU with nobody at the desk: sound into files, which are
# measured, and every page photographed with the mouse walking through them.
#
#   .\argon.cmd morphtest                 (or `argon remote morphtest`: it needs no window)
#   .\argon.cmd morphtest -NoBuild
#
# The pictures come out of QEMU by its own monitor (QMP screendump), so this
# runs on a machine with no desktop.  They and the sound are left in build\:
# morph-*.png, morph-*.wav, morph-*.log.
[CmdletBinding()]
param([switch]$NoBuild, [switch]$Bench, [switch]$Look, [ValidateSet('', 'sound', 'shots')][string]$Only = '', [int]$Qmp = 45570)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Push-Location $root
try {
    . .\tools\idf-env.ps1
    if (-not $NoBuild) {
        & idf.py build | Select-Object -Last 3 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'the system does not build' }
        & .\argon.cmd apps --only MORPH.AXE KBDVIRT.SYS MOUSEVIRT.SYS | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'building the images failed' }
    }
    $py = (Get-ChildItem -Path (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Filter 'python.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
    if (-not $py) { throw 'no IDF python for mksysfs (needs littlefs-python)' }
    $work = Join-Path $root 'build\morph'
    if (Test-Path $work) { Remove-Item -Recurse -Force $work }
    New-Item -ItemType Directory -Force "$work\h\WAVE" | Out-Null
    Remove-Item build\morph-*.png, build\morph-*.wav, build\morph-*.log -ErrorAction SilentlyContinue
    @('[modules]', 'device = c:\drv\kbdvirt.sys', 'device = c:\drv\mousevirt.sys') | Set-Content -Encoding ascii "$work\SYSTEM.CFG"
    & $py apps\morph\check.py waves "$work\h\WAVE"
    if ($LASTEXITCODE -ne 0) { throw 'no files to try' }
    & $py tools\mksysfs.py --board none --partitions partitions.csv --display panel --display-size 320x240 --out "$work\sysfs.bin" `
        --add "$work\SYSTEM.CFG=SYSTEM.CFG" --add 'build\apps\KBDVIRT.SYS=drv/kbdvirt.sys' --add 'build\apps\MOUSEVIRT.SYS=drv/mousevirt.sys' | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }
    Copy-Item build\apps\MORPH.AXE "$work\h\MORPH.AXE"
    # A card and not a folder of this machine (HostFS): that one is a serial port, and loses a file of this size
    $card = "$work\card.img"
    & $py tools\mkfatimg.py -o $card -s 64 "$work\h" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'mkfatimg failed' }

    # Two boots, each with little to do: the emulator itself has fallen (an access
    # violation of its own) on the fifth start of the program in one boot.
    $presets = 1, 4, 11, 24
    $a = @()
    foreach ($n in $presets) { $a += "run a:\morph.axe a:\s$n.wav sec=4 preset=$n" }
    if ($Bench) { $a += 'run a:\morph.axe bench' }
    $a += 'dir a:'
    $b = @('~run a:\morph.axe pcmnull en rate=22050 log=5\x0d', '=two cores', "!& '$py' apps\morph\check.py shots $Qmp",
           '=slept well')       # the line the script has typed into the shell after the program was left
    if ($Look) { # a debugger that waits for the system to fall, and says where
        $gdb = (Get-ChildItem (Join-Path $env:IDF_TOOLS_PATH 'tools') -Recurse -Filter 'xtensa-esp32s3-elf-gdb.exe' | Select-Object -First 1).FullName
        @('set pagination off', 'set confirm off', 'set remotetimeout 20', 'target remote 127.0.0.1:45571', 'hbreak panic_abort', 'hbreak ag_proc_check_guards if s_procs[0].app.guard != 0',
          'continue', 'p s_procs[0].app', 'set $g = (unsigned *)s_procs[0].app.guard', 'delete 2', 'watch *(unsigned *)$g', 'continue', 'x/8xw $g', 'info registers pc a0 a1',
          'bt 12', 'continue', 'x/8xw $g', 'info registers pc a0 a1 a2 a3 a4 a5 a6 a7 a8 a9 a10 a11', 'bt 12', 'x/24xw $a1', 'info threads', 'continue', 'thread apply all bt 24') | Set-Content -Encoding ascii "$work\look.gdb"
        $b = @("!Start-Process '$gdb' -ArgumentList '-batch','-x','$work\look.gdb','build\argonos.elf' -RedirectStandardOutput build\morph-gdb.log -RedirectStandardError build\morph-gdb.err -WindowStyle Hidden; Start-Sleep 4") + $b
    }
    $env:ARGON_QEMU_EXTRA = "-qmp tcp:127.0.0.1:$Qmp,server=on,wait=off" + $(if ($Look) { ' -gdb tcp:127.0.0.1:45571' })
    $boot = 0
    foreach ($run in $(if ($Only -eq 'sound') { 'sound' } elseif ($Only -eq 'shots') { 'shots' } else { 'sound', 'shots' })) {
        & .\tools\qemu-boot.ps1 -Gfx:($run -eq 'shots') -SysFs "$work\sysfs.bin" -Sd -SdImage $card -TimeoutSec 120 -BudgetSec 600 -LogPath "build\morph-$run.log" -Send $(if ($run -eq 'sound') { $a } else { $b }) | Out-Host
        $boot += $LASTEXITCODE
    }
    $env:ARGON_QEMU_EXTRA = ''
    $sound = $log = 0
    if ($Only -ne 'shots') {
        foreach ($n in $presets) { & $py tools\fatget.py $card "a:/s$n.wav" -o "build\morph-s$n.wav" | Out-Host }
        & $py apps\morph\check.py sound
        $sound = $LASTEXITCODE
    }
    if ($Only -ne 'sound') {
        & $py apps\morph\check.py log build\morph-shots.log
        $log = $LASTEXITCODE
    }
    Write-Host "emulator $boot, sound $sound, log $log (0: as it should be)"
    exit $(if ($boot -or $sound -or $log) { 1 } else { 0 })
} finally { Pop-Location }
