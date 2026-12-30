# Musical keyboards, end to end, in the emulator.
#
#   .\argon.cmd miditest
#
# Boots the firmware in QEMU and plays into it: tools\miditest.py is the
# keyboard, over MIDIVIRT.SYS, and says whether /dev/midi gave the notes out as
# they were played, let go of what was held when the keyboard went away, and
# whether DX7, GRAIN, SYNTH, MORPH and PIANO take the keyboard by themselves.
#
# What it cannot check is the two radios and wires a real keyboard uses: QEMU
# has neither USB host nor Bluetooth.  Those have their own host tests
# (host-tests\test_midi.c, test_usbmidi.c) and tools\blemidikbd.py for a board.
#
# Exit code 0 means every check passed.
[CmdletBinding()]
param(
    # Not 5559 and 5557: an adb server on this machine talks to those by itself.
    [int]$Midi = 45559,
    [int]$ConsolePort = 5556
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'idf-env.ps1')

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

foreach ($img in @('MIDIVIRT.SYS', 'PCMVIRT.SYS', 'DX7.AXE', 'GRAIN.AXE', 'SYNTH.AXE', 'MORPH.AXE', 'PIANO.AXE')) {
    if (-not (Test-Path "build\sd_card\$img")) {
        Write-Error "build\sd_card\$img is missing - run: argon apps"
    }
}
# The programs come on a card: HostFS is a serial port, slow, and loses a file of MORPH's size
$card = 'build\miditest'
New-Item -ItemType Directory -Force "$card\h" | Out-Null
foreach ($app in 'DX7', 'GRAIN', 'SYNTH', 'MORPH', 'PIANO') { Copy-Item "build\sd_card\$app.AXE" "$card\h\" }
foreach ($drv in 'MIDIVIRT', 'PCMVIRT') { Copy-Item "build\sd_card\$drv.SYS" "$card\h\" } # and it lost these too, 29 Dec 2026
$python = if ($env:ARGON_PYTHON) { $env:ARGON_PYTHON } else {
    (Get-Command python -ErrorAction Stop).Source
}

& $python tools\mkfatimg.py -o "$card\card.img" -s 64 "$card\h" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'mkfatimg failed' }
# The keyboard comes over the emulator's network, and its driver, when there is no internal memory for a packet, asks
# again for ever above every program (esp_eth_mac_openeth.c).  A real board has no such driver; stacks go to PSRAM here.
$idfPython = (Get-ChildItem -Path (Join-Path $env:IDF_TOOLS_PATH 'python_env') -Filter 'python.exe' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
if (-not $idfPython) { throw 'no IDF python for mksysfs (needs littlefs-python)' }
@('[memory]', 'app.stack = only psram', 'shell.stack = psram', 'console = psram', 'supervisor = psram', 'kernel.tables = psram') |
    Set-Content -Encoding ascii "$card\SYSTEM.CFG"
& $idfPython tools\mksysfs.py --board none --partitions partitions.csv --out "$card\sysfs.bin" --add "$card\SYSTEM.CFG=SYSTEM.CFG" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'mksysfs failed' }

# Two boots.  MORPH and PIANO both run partly from flash, and from the same place in it, one after the other;
# QEMU keeps the code it has translated though the flash under it was written anew, and PIANO would run into a
# loop of MORPH's (seen with gdb, 29 Dec 2026: LBEG and LEND were those of `num` in morph_ui.c).
$code = 0
foreach ($more in @(@(), @('--piano'))) {
    # Only what this run started is stopped at the end.
    $before = @(Get-Process qemu-system-xtensa -ErrorAction SilentlyContinue |
                Select-Object -ExpandProperty Id)
    Write-Host 'booting the emulator...'
    $qemu = Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden `
        -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command',
            ". '$PSScriptRoot\idf-env.ps1'; & '$PSScriptRoot\qemu-run.ps1' -Tcp " +
            "-Port $ConsolePort -NoBuild -HostFsPort 45557 -MidiPort $Midi -HostFs 'build\sd_card' -Sd -SdImage '$card\card.img' -SysFs '$card\sysfs.bin'")
    try {
        & $python (Join-Path $PSScriptRoot 'miditest.py') '--midi' $Midi '--console' $ConsolePort @more
        if ($LASTEXITCODE -ne 0) { $code = 1 }
    } finally {
        Get-Process qemu-system-xtensa -ErrorAction SilentlyContinue |
            Where-Object { $before -notcontains $_.Id } |
            Stop-Process -Force -ErrorAction SilentlyContinue
        if ($qemu -and -not $qemu.HasExited) {
            Stop-Process -Id $qemu.Id -Force -ErrorAction SilentlyContinue
        }
        # qemu-run stops its hostfsd itself, unless it is stopped first - and then
        # that one holds build\hostfsd.out.log and the next `argon target` fails.
        Get-NetTCPConnection -LocalPort 45557 -State Listen -ErrorAction SilentlyContinue |
            ForEach-Object { Stop-Process -Id $_.OwningProcess -Force -ErrorAction SilentlyContinue }
    }
}
exit $code
