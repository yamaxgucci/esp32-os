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
param([switch]$NoBuild, [switch]$Bench, [switch]$Look, [int]$Times = 1, [ValidateSet('', 'sound', 'shots')][string]$Only = '', [int]$Qmp = 45570)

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
    # The emulated board has some 11 KB of internal memory to spare, and its network driver, when there is none for a
    # packet, asks again for ever above every program (esp_eth_mac_openeth.c): nothing moves any more.
    @('[modules]', 'device = c:\drv\kbdvirt.sys', 'device = c:\drv\mousevirt.sys', '[memory]', 'app.stack = only psram',
      'shell.stack = psram', 'console = psram', 'supervisor = psram', 'kernel.tables = psram') | Set-Content -Encoding ascii "$work\SYSTEM.CFG"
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

    # One start of the program a boot: the emulator itself falls now and then (an
    # access violation of its own) when a program is loaded a second time.
    $presets = 1, 4, 13
    $b = @('~run a:\morph.axe pcmnull en rate=22050 log=5\x0d', '=two cores', "!& '$py' apps\morph\check.py shots $Qmp",
           '=slept well')       # the line the script has typed into the shell after the program was left
    if ($Times -gt 1) { $b = $b[0..2] }
    if ($Look) { # when nothing moves any more, check.py calls the debugger and it says who waits where
        $env:MORPH_GDB = (Get-ChildItem (Join-Path $env:IDF_TOOLS_PATH 'tools') -Recurse -Filter 'xtensa-esp32s3-elf-gdb.exe' | Select-Object -First 1).FullName
    }
    $env:MORPH_LAST = if ($Times -gt 1) { 'position' } else { '' }   # many short walks: a fault that comes once in ten
    $env:ARGON_QEMU_EXTRA = "-qmp tcp:127.0.0.1:$Qmp,server=on,wait=off" + $(if ($Look) { ' -gdb tcp:127.0.0.1:45571' })
    $boot = 0
    $runs = @()
    if ($Only -ne 'shots') { $runs += $presets; if ($Bench) { $runs += 'bench' } }
    if ($Only -ne 'sound') { $runs += @('shots') * $Times }
    foreach ($run in $runs) {
        $say = if ($run -eq 'shots') { $b } elseif ($run -eq 'bench') { 'run a:\morph.axe bench' } else { "run a:\morph.axe a:\s$run.wav sec=4 preset=$run" }
        # The emulator itself falls now and then (an access violation in qemu-system-xtensa.exe) while a program is
        # being loaded.  Only a fall of that process is tried again, and it is said aloud.
        for ($try = 1; ; $try++) {
            $since = Get-Date
            & .\tools\qemu-boot.ps1 -Gfx:($run -eq 'shots') -SysFs "$work\sysfs.bin" -Sd -SdImage $card -TimeoutSec 120 -BudgetSec 600 -LogPath "build\morph-$run.log" -Send $say | Out-Host
            $code = $LASTEXITCODE
            $fell = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error'; StartTime = $since } -ErrorAction SilentlyContinue | Where-Object { $_.Message -match 'qemu-system-xtensa' }
            if (-not $fell -or $try -ge 3) { break }
            Write-Host "the emulator fell by itself: $run once more"
        }
        $boot += $code
        if ($Times -gt 1 -and -not (Select-String -Path "build\morph-$run.log" -Pattern 'shots: ok' -Quiet)) { break }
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
