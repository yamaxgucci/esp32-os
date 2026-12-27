#!/usr/bin/env python3
"""This Windows PC as a BLE-MIDI keyboard, to try `midi connect` against.

  python tools/blemidikbd.py                 plays a scale to whoever subscribes
  python tools/blemidikbd.py --test          the packets a real one may send:
                                             running status, SysEx over three
                                             packets, clocks, damaged ones - and
                                             says what `midi listen` must show
  python tools/blemidikbd.py --test --hold   then holds a chord and vanishes
  python tools/blemidikbd.py --pair          refuses anyone who has not paired

Windows advertises the computer's name and a private address that changes, so
it is found by `midi scan` like any other.  Needs winrt-* (bleak 3 brings them).

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
"""
import argparse
import asyncio
import time
import uuid

from winrt.windows.devices.bluetooth.genericattributeprofile import (
    GattCharacteristicProperties as Props,
    GattLocalCharacteristicParameters,
    GattProtectionLevel,
    GattServiceProvider,
    GattServiceProviderAdvertisingParameters,
)
from winrt.windows.storage.streams import DataWriter

SERVICE = uuid.UUID("03B80E5A-EDE8-4B33-A751-6CE34EC4C700")
NOTES = uuid.UUID("7772E5DB-3868-4112-A1A9-F2669D106BF3")


def buffer(data: bytes):
    w = DataWriter()
    w.write_bytes(data)
    return w.detach_buffer()


def head() -> tuple[int, int]:
    t = int(time.monotonic() * 1000) & 0x1FFF
    return 0x80 | t >> 7, 0x80 | t & 0x7F


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pair", action="store_true")
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--hold", action="store_true")
    ap.add_argument("--rate", type=int, default=0, help="this many notes, as fast as the air takes them")
    ap.add_argument("--per-second", type=int, default=0, help="no faster than this, with --rate")
    ap.add_argument("--stay", type=float, default=0, help="seconds to stay after the test")
    a = ap.parse_args()

    made = await GattServiceProvider.create_async(SERVICE)
    provider = made.service_provider
    p = GattLocalCharacteristicParameters()
    p.characteristic_properties = Props.READ | Props.WRITE_WITHOUT_RESPONSE | Props.NOTIFY
    level = GattProtectionLevel.ENCRYPTION_REQUIRED if a.pair else GattProtectionLevel.PLAIN
    p.read_protection_level = level
    p.write_protection_level = level
    ch = (await provider.service.create_characteristic_async(NOTES, p)).characteristic

    loop = asyncio.get_running_loop()
    changed = asyncio.Event()
    ch.add_subscribed_clients_changed(lambda *_: loop.call_soon_threadsafe(changed.set))

    async def answer(args) -> None:
        d = args.get_deferral()
        r = await args.get_request_async()
        if r is not None:
            r.respond_with_value(buffer(b""))
        d.complete()

    ch.add_read_requested(lambda _s, args: asyncio.run_coroutine_threadsafe(answer(args), loop))

    adv = GattServiceProviderAdvertisingParameters()
    adv.is_connectable = True
    adv.is_discoverable = True
    provider.start_advertising_with_parameters(adv)
    print("advertising as a BLE-MIDI keyboard", flush=True)

    refused = 0

    async def send(*data: int) -> None:
        nonlocal refused
        for r in await ch.notify_value_async(buffer(bytes(data))):
            refused += int(r.status) != 0 or r.bytes_sent != len(data)

    async def message(*m: int) -> None:
        await send(*head(), *m)

    try:
        while True:
            while len(ch.subscribed_clients) == 0:
                changed.clear()
                await changed.wait()
            print(f"{time.strftime('%H:%M:%S')} subscribed", flush=True)
            await asyncio.sleep(2)
            if a.rate:
                t0 = time.monotonic()
                for i in range(a.rate):
                    await message(0x90 if i % 2 == 0 else 0x80, 36 + i // 2 % 48, 100)
                    if a.per_second:
                        await asyncio.sleep(max(0.0, t0 + (i + 1) / a.per_second - time.monotonic()))
                print(f"{a.rate} events in {time.monotonic() - t0:.2f} s, Windows did not send {refused}", flush=True)
                await asyncio.sleep(a.stay)
                return
            elif a.test:
                await message(0x90, 60, 100)
                await message(0x80, 60, 0)
                h, t = head()
                await send(h, t, 0x91, 62, 1, 64, 2, t, 62, 0, t, 0xF8, t, 64, 0)
                await send(h, t, 0xF0, 0x7D, 1, 2, 3)
                await send(h, 90, 60, 100, 4, 5, t, 0xF8, 6)
                await send(h, 7, 8, t, 0xF7, t, 0x92, 65, 9)
                await send(h, t, 0x82, 65)          # cut short
                await send(h)                       # empty
                await send(h, 60, 100)              # the tail of nothing
                await message(0x82, 65, 0)
                await message(0xE0, 0, 96)
                await message(0xC0, 5)
                print("midi listen must show 10: 60+ 60-, 62+ 64+ 62- 64- (ch 2), 65+ 65- (ch 3), "
                      "bend 4096, program 5", flush=True)
                if a.hold:
                    await message(0x90, 48, 80)
                    await message(0x90, 52, 80)
                    await message(0xB0, 64, 127)
                    await asyncio.sleep(1)
                    print(f"{time.strftime('%H:%M:%S')} gone, holding 48, 52, the pedal and the bend", flush=True)
                    return
                await asyncio.sleep(a.stay)
                return
            else:
                for n in (60, 62, 64, 65, 67, 69, 71, 72):
                    await message(0x90, n, 100)
                    await asyncio.sleep(0.2)
                    await message(0x80, n, 0)
            changed.clear()
            if len(ch.subscribed_clients):
                await changed.wait()
            print(f"{time.strftime('%H:%M:%S')} {len(ch.subscribed_clients)} subscribed", flush=True)
    finally:
        provider.stop_advertising()


asyncio.run(main())
