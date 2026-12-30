# Drive PIANO.AXE in QEMU with nobody at the desk: the piece it plays by itself
# into a file, compared with the same worked out on this computer; and its page
# photographed while the mouse and the keys play.
#
#   .\argon.cmd pianotest                 (or `argon remote pianotest`: it needs no window)
#   .\argon.cmd pianotest -NoBuild
#   .\argon.cmd pianotest -Cyd            PIANO32.AXE on an emulated ESP32, in a tree set to esp32-cyd (see apps\morph\cyd.ps1)
#
# Pictures and sound are left in build\: piano-*.png, piano-*.wav, piano-*.log.
[CmdletBinding()]
param([switch]$NoBuild, [switch]$Cyd, [int]$Sec = 12, [int]$Qmp = 45580, [int]$Port = 5581)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Push-Location $root
try {
    . .\tools\idf-env.ps1
    $py = (Get-ChildItem -Path (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Filter 'python.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
    $axe = if ($Cyd) { 'PIANO32.AXE' } else { 'PIANO.AXE' }
    if (-not $NoBuild) {
        & idf.py build | Select-Object -Last 3 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'the system does not build' }
        [string[]]$what = if ($Cyd) { @($axe) } else { @($axe, 'KBDVIRT.SYS', 'MOUSEVIRT.SYS') }
        & .\argon.cmd apps --only @what | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'building the images failed' }
    }
    Remove-Item build\piano-*.png, build\piano-*.wav, build\piano-*.log -ErrorAction SilentlyContinue
    if ($Cyd) {
        $cfg = Get-Content sdkconfig -Raw
        if ($cfg -notmatch 'CONFIG_IDF_TARGET="esp32"') { throw 'this tree is not set to esp32-cyd' }
        if ($cfg -notmatch '(?m)^CONFIG_ESPTOOLPY_FLASHMODE_DIO=y') { throw 'the emulator needs CONFIG_ESPTOOLPY_FLASHMODE_DIO=y' }
        @('[power]', 'cruise_mhz = 0', '[console]', 'cols = auto', 'rows = auto', '[stacks]', 'supervisor = 4K', 'console    = 2560', 'shell      = 8K') | Set-Content -Encoding ascii build\piano.cfg
        & $py tools\mksysfs.py --board none --partitions partitions_4mb.csv --display none --out build\piano-sys.bin --add 'build\piano.cfg=SYSTEM.CFG' --add 'build\apps\PIANO32.AXE=PIANO.AXE' | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }
        & $py -m esptool --chip esp32 merge_bin --fill-flash-size 4MB -o build\piano-flash.bin --flash_mode dio --flash_size 4MB `
            0x1000 build\bootloader\bootloader.bin 0x8000 build\partition_table\partition-table.bin 0x10000 build\argonos.bin 0x200000 build\piano-sys.bin | Select-Object -Last 1 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'merge failed' }
        & .\tools\qemu-boot.ps1 -Chip esp32 -FlashAsIs -Flash build\piano-flash.bin -NoNet -KeepOtherEmulators -Port $Port -Tag piano -TimeoutSec 240 -BudgetSec 600 -LogPath build\piano-cyd.log `
            -Send @('mem', 'run c:\piano.axe pcmnull en demo blind log=3 quit=9', 'run c:\piano.axe pcmnull en demo blind log=3 quit=6', 'mem') | Out-Host
        & $py apps\piano\check.py cyd build\piano-cyd.log
        exit $LASTEXITCODE
    }
    $work = Join-Path $root 'build\piano'
    if (Test-Path $work) { Remove-Item -Recurse -Force $work }
    New-Item -ItemType Directory -Force "$work\h" | Out-Null
    & gcc -O2 -Iapps/common/pno -Iapps/common/wt -Iapps/piano tools/pno/play.c apps/common/pno/pno.c apps/common/pno/pno_hot.c apps/common/pno/pno_pad.c apps/common/wt/wt_math.c -o "$work\play.exe"
    if ($LASTEXITCODE -ne 0) { throw 'no host compiler' }
    $env:PIECE = "$Sec"
    & "$work\play.exe" apps\piano\piano.pno build\piano-host.wav 0.539 1e-4 0 1 0.25
    $env:PIECE = ''
    @('[modules]', 'device = c:\drv\kbdvirt.sys', 'device = c:\drv\mousevirt.sys', '[memory]', 'app.stack = only psram',
      'shell.stack = psram', 'console = psram', 'supervisor = psram', 'kernel.tables = psram') | Set-Content -Encoding ascii "$work\SYSTEM.CFG"
    & $py tools\mksysfs.py --board none --partitions partitions.csv --display panel --display-size 320x240 --out "$work\sysfs.bin" `
        --add "$work\SYSTEM.CFG=SYSTEM.CFG" --add 'build\apps\KBDVIRT.SYS=drv/kbdvirt.sys' --add 'build\apps\MOUSEVIRT.SYS=drv/mousevirt.sys' | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }
    Copy-Item build\apps\PIANO.AXE "$work\h\PIANO.AXE"
    $card = "$work\card.img"
    & $py tools\mkfatimg.py -o $card -s 64 "$work\h" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'mkfatimg failed' }
    $walk = @('~run a:\piano.axe pcmnull en log=5\x0d', '=ms ahead', "!& '$py' apps\piano\check.py shots $Qmp", '=slept well')
    $env:ARGON_QEMU_EXTRA = "-qmp tcp:127.0.0.1:$Qmp,server=on,wait=off"
    $boot = 0
    foreach ($run in 'sound', 'shots') {
        $say = if ($run -eq 'shots') { $walk } else { "run a:\piano.axe a:\s.wav sec=$Sec" }
        # the emulator itself falls now and then (an access violation of its own): only that is tried again, and said aloud
        for ($try = 1; ; $try++) {
            $since = Get-Date
            & .\tools\qemu-boot.ps1 -Gfx:($run -eq 'shots') -SysFs "$work\sysfs.bin" -Sd -SdImage $card -TimeoutSec 180 -BudgetSec 600 -LogPath "build\piano-$run.log" -Send $say | Out-Host
            $code = $LASTEXITCODE
            $fell = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error'; StartTime = $since } -ErrorAction SilentlyContinue | Where-Object { $_.Message -match 'qemu-system-xtensa' }
            if (-not $fell -or $try -ge 3) { break }
            Write-Host "the emulator fell by itself: $run once more"
        }
        $boot += $code
    }
    $env:ARGON_QEMU_EXTRA = ''
    & $py tools\fatget.py $card 'a:/s.wav' -o build\piano-s.wav | Out-Host
    & $py apps\piano\check.py sound
    $sound = $LASTEXITCODE
    & $py apps\piano\check.py log build\piano-shots.log
    $log = $LASTEXITCODE
    Write-Host "emulator $boot, sound $sound, log $log (0: as it should be)"
    exit $(if ($boot -or $sound -or $log) { 1 } else { 0 })
} finally { Pop-Location }
