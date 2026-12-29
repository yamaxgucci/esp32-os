# MORPH32.AXE on an emulated ESP32: the chip of the CYD, with no external memory.
#
#   .\argon.cmd target esp32-cyd          (in a tree of its own: it throws build\ away)
#   .\argon.cmd morphcyd [-Preset 1,1]                 sounds one after another: each is a start of the program
#   .\argon.cmd morphcyd -NoBuild -Preset 19 -Port 5571   another beside it, on a port of its own
#
# Worth trying: 1 (a table as long as it gets), 19 (two oscillators), 25 (a comb), 1,1 (does it start again).
# In sdkconfig the flash must be DIO, not QIO: the emulator knows no other.
# There is no panel and no sound there, so the program paints every page into
# nothing (`blind`) and plays into nothing.  What is learned is whether it loads,
# fits, reads what lies in flash, and gives everything back.  Speed is not.
[CmdletBinding()]
param([switch]$NoBuild, [string]$Preset = '1', [int]$Port = 5556)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Push-Location $root
try {
    . .\tools\idf-env.ps1
    $tag = "cyd$Port"
    $runs = @($Preset -split ',')
    $cfg = Get-Content sdkconfig -Raw
    if ($cfg -notmatch 'CONFIG_IDF_TARGET="esp32"') { throw 'this tree is not set to esp32-cyd' }
    if ($cfg -notmatch '(?m)^CONFIG_ESPTOOLPY_FLASHMODE_DIO=y') { throw 'the emulator needs CONFIG_ESPTOOLPY_FLASHMODE_DIO=y' }
    if (-not $NoBuild) {
        & idf.py build | Select-Object -Last 3 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'the system does not build' }
        & .\argon.cmd apps --only MORPH32.AXE | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'building the image failed' }
    }
    $py = (Get-ChildItem (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Filter python.exe -Recurse | Select-Object -First 1).FullName
    # one speed from the start: to change it a core waits for the other to answer,
    # and on a busy computer an emulated one does not in time - ESP-IDF then stops
    # with `failed to update CCOMPARE`, and nothing more is ever said
    @('[power]', 'cruise_mhz = 0', '[console]', 'cols = auto', 'rows = auto', '[stacks]', 'supervisor = 4K', 'console    = 2560', 'shell      = 8K') | Set-Content -Encoding ascii build\$tag.cfg
    & $py tools\mksysfs.py --board none --partitions partitions_4mb.csv --display none --out build\$tag-sys.bin --add "build\$tag.cfg=SYSTEM.CFG" --add 'build\apps\MORPH32.AXE=MORPH.AXE' | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }
    # not at 0: an ESP32 looks for its bootloader at 0x1000
    & $py -m esptool --chip esp32 merge_bin --fill-flash-size 4MB -o build\$tag-flash.bin --flash_mode dio --flash_size 4MB `
        0x1000 build\bootloader\bootloader.bin 0x8000 build\partition_table\partition-table.bin 0x10000 build\argonos.bin 0x200000 build\$tag-sys.bin | Select-Object -Last 1 | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'merge failed' }
    $send = $runs | ForEach-Object { "run c:\morph.axe pcmnull en demo blind log=3 quit=7 preset=$_" }
    # an emulated second is several of ours, and loading takes many
    & .\tools\qemu-boot.ps1 -Chip esp32 -FlashAsIs -Flash "build\$tag-flash.bin" -NoNet -KeepOtherEmulators -Port $Port -Tag $tag -TimeoutSec 240 -BudgetSec (280 * $runs.Count) -LogPath "build\morph-$tag.log" -Send (@('mem') + $send + @('mem')) | Out-Host
    $log = [IO.File]::ReadAllText("$root\build\morph-$tag.log")
    if ($log -match 'Guru Meditation|abort\(\)|not enough memory|out of memory|morph: needs|faulted') { throw "it broke: build\morph-$tag.log" }
    # whose end it is, too: a card that is not there says `returned 0x107`
    $bare = $log -replace "\x1b\[[0-9;?]*[A-Za-z]", '' -replace '\s+', ''
    if (([regex]::Matches($bare, 'MORPH\(pid\d+\)returned0')).Count -lt $runs.Count) { throw "not every run came to its end: build\morph-$tag.log" }
    $said = [regex]::Matches(($log -replace "\x1b\[[0-9;?]*[A-Za-z]", ' ' -replace '\s+', ''), 'gave(\d+)%ofthetime.*?voices(\d+)of')
    $heard = @($said | Where-Object { [int]$_.Groups[1].Value -ge 10 -and [int]$_.Groups[2].Value -ge 1 })
    if ($heard.Count -lt $runs.Count) { throw "it did not play: build\morph-$tag.log" }
    Write-Host 'cyd: ok'
}
finally { Pop-Location }
