# Drive QUILT.AXE in QEMU with nobody at the desk.
#
#   .\argon.cmd quilttest                  everything, one after another
#   .\argon.cmd quilttest -Only files      songs written and read back, the mix into a WAV
#   .\argon.cmd quilttest -Only play       an example with all four kinds of tracks, gaps counted
#   .\argon.cmd quilttest -Only midi       a MIDI track into another program, both sounding
#   .\argon.cmd quilttest -Only shots      every page photographed, the mouse walking through them
#
# -NoBuild takes what build\ has.  Each part is an emulator of its own with its
# own ports and flash, so the parts may run side by side; only `shots` needs the
# virtual mouse and its ports.  The other program is MORPH.AXE when build\apps
# has it, else `midi listen` of the system.
[CmdletBinding()]
param([switch]$NoBuild, [ValidateSet('', 'files', 'play', 'midi', 'shots')][string]$Only = '')

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Push-Location $root
try {
    . .\tools\idf-env.ps1
    if (-not $NoBuild) {
        & idf.py build | Select-Object -Last 3 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'the system does not build' }
        & .\argon.cmd apps --only QUILT.AXE KBDVIRT.SYS MOUSEVIRT.SYS | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'building the images failed' }
    }
    $py = (Get-ChildItem -Path (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Filter 'python.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
    if (-not $py) { throw 'no IDF python for mksysfs (needs littlefs-python)' }
    $other = Test-Path build\apps\MORPH.AXE
    $bad = 0
    foreach ($run in $(if ($Only) { @($Only) } else { 'files', 'play', 'midi', 'shots' })) {
        $n = @{ files = 0; play = 1; midi = 2; shots = 3 }[$run]
        $work = "build\quilt-$run"
        if (Test-Path $work) { Remove-Item -Recurse -Force $work }
        New-Item -ItemType Directory -Force "$work\a\QUILT" | Out-Null
        # The emulated board has little internal memory to spare: see apps\morph\check.ps1
        $cfg = @('[memory]', 'app.stack = only psram', 'shell.stack = psram', 'console = psram', 'supervisor = psram', 'kernel.tables = psram')
        $more = @()
        if ($run -eq 'shots') {
            $cfg = @('[modules]', 'device = c:\drv\kbdvirt.sys', 'device = c:\drv\mousevirt.sys') + $cfg
            $more = '--add', 'build\apps\KBDVIRT.SYS=drv/kbdvirt.sys', '--add', 'build\apps\MOUSEVIRT.SYS=drv/mousevirt.sys'
        }
        $cfg | Set-Content -Encoding ascii "$work\SYSTEM.CFG"
        & $py tools\mksysfs.py --board none --partitions partitions.csv --display panel --display-size 320x240 --out "$work\sysfs.bin" --add "$work\SYSTEM.CFG=SYSTEM.CFG" @more | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }
        Copy-Item build\apps\QUILT.AXE "$work\a\"
        if ($other) { Copy-Item build\apps\MORPH.AXE "$work\a\" }
        $card = "$work\card.img"
        & $py tools\mkfatimg.py -o $card -s 64 "$work\a" | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'mkfatimg failed' }
        $q = 'run a:\quilt.axe'
        $say = switch ($run) {
            'files' { "$q check", "$q a:\mix.wav demo=3 rate=22050" }
            'play' { "$q pcmnull rate=22050 demo=1 play blind en log=5 quit=45", 'mem' }
            'midi' {
                if ($other) { 'run /b a:\morph.axe pcmmix en rate=22050 log=3 blind quit=80', '~\x0d', '=>', "~$q pcmmix demo=1 from=3 rate=22050 blind en log=5 quit=25\x0d", '=longest write', '~\x1b3', '=(3)', 'midi', '~\x1b2', '=loudest', '~\x1b1', '=returned' }
                else { 'run /b a:\quilt.axe pcmnull all demo=1 from=3 rate=22050 blind en log=5 quit=40', 'midi listen 20', 'midi' }
            }
            'shots' { "~$q pcmnull rate=22050 en log=5\x0d", '=MIDI in', "!& '$py' apps\quilt\check.py shots 45580", '=slept well', "$q check a:\quilt\test7.qlt", "$q check a:\quilt\_last.qlt", 'copy a:\quilt\test7.mid a:\test7.mid' }
        }
        $env:ARGON_QEMU_EXTRA = if ($run -eq 'shots') { '-qmp tcp:127.0.0.1:45580,server=on,wait=off' } else { '' }
        $a = @{ SysFs = "$work\sysfs.bin"; Sd = $true; SdImage = $card; TimeoutSec = 150; BudgetSec = 420; LogPath = "build\quilt-$run.log"; Port = 5590 + $n; Tag = "quilt-$run"; Flash = "$work\flash.bin"; Send = $say }
        if ($run -ne 'shots') { $a.NoNet = $true }
        for ($try = 1; ; $try++) { # the emulator itself falls now and then while a program is loaded; that alone is tried again, aloud
            $since = Get-Date
            & .\tools\qemu-boot.ps1 -Gfx:($run -eq 'shots') @a | Out-File -Encoding utf8 "build\quilt-$run-host.txt"
            $code = $LASTEXITCODE
            $fell = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'Application Error'; StartTime = $since } -ErrorAction SilentlyContinue | Where-Object { $_.Message -match 'qemu-system-xtensa' }
            if (-not $fell -or $try -ge 3) { break }
            Write-Host "the emulator fell by itself: $run once more"
        }
        $env:ARGON_QEMU_EXTRA = ''
        foreach ($f in @{ files = @('mix.wav'); shots = @('test7.mid') }[$run]) { if ($f) { & $py tools\fatget.py $card "a:/$f" -o ("$work\" + (Split-Path $f -Leaf)) | Out-Host } }
        Select-String -Path "build\quilt-$run-host.txt" -Pattern '^  (ok|FAIL)|^shots:' | ForEach-Object { $_.Line } | Out-Host
        & $py apps\quilt\check.py $run "build\quilt-$run.log" $work $(if ($other) { 'morph' } else { 'system' })
        if ($LASTEXITCODE -ne 0) { $bad++ }
        Write-Host "$run`: emulator $code"
        Remove-Item "$work\flash.bin", "$work\flash_efuse.bin", "$work\sysfs.bin" -ErrorAction SilentlyContinue
    }
    exit $(if ($bad) { 1 } else { 0 })
} finally { Pop-Location }
