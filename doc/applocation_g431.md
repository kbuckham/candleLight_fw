# AppLocation G431 build (`applocation_g431`)

candleLight firmware for STM32G431 USB-CAN FD adapters wired like the Makerbase MKS CANable V2.0. Two boards are known to match:
- Makerbase MKS CANable V2.0
- LC Technology LC_CANABLE_V2.1 (also sold under other brand names)

This is an AppLocation build. It is not made or supported by Makerbase, LC Technology or the CANable project. Those names only say which hardware it runs on.

**Status:** builds; **not yet tested on hardware.**

Two builds:

| Target / file | BOOT0 | Use when |
|---|---|---|
| `applocation_g431_fw.bin` | Sets the option bytes once, so PB8 no longer selects the bootloader | Quick replugs or resets landing in the ROM bootloader are a problem, and SWD recovery is acceptable |
| `applocation_g431_bootpin_fw.bin` | Leaves the option bytes alone; BOOT0 jumper/pads still work | Default for units you can't reach with an ST-Link |

## What's in it
Based on upstream candleLight `master` (3e0a95d, 2026-11-25). Compared with the `CANable2_MKS_fw.bin` build from PR #176, it adds:

| Change | Why |
|---|---|
| Upstream code since 2024, including the 2026-06-11 USB-reset fix (`6666d98`, `141ae17`) | PR #176 stops sending frames to the PC after a USB reset during a transfer, until unplugged |
| HSI48 trimmed to the USB start-of-frame (CRS) | The **USB** clock stays accurate over temperature. This does **not** affect the CAN clock (see Clocks) |
| CAN restarts after a USB suspend/resume | Before, CAN was switched off on suspend and never back on, while the host thought the channel was still open |
| `applocation_g431` only: BOOT0 taken from the option bytes, set once at first start | PB8 is both BOOT0 and CAN RX. A quick replug or a reset while powered could start the ROM bootloader |
| STM32G4 support: ST HAL v1.2.7, CMSIS device v1.2.6, clock setup and FDCAN pins taken from PR #176 | Upstream has no G4 support |

USB names:
- Manufacturer: "AppLocation"
- Product: "AppLocation G431 gs_usb"
- Configuration string: the git hash

The USB ID stays 1d50:606f, so Linux `gs_usb`, WinUSB and Nightrider see it as a normal candleLight device.

## Clocks
- SYSCLK is 160 MHz from HSI16 through the PLL. FDCAN runs at 80 MHz from PLL Q.
- **These boards have no crystal.** The CAN bit rate is only as accurate as HSI16 (about ±1%). With Linux-style bit timing a bus tolerates roughly ±0.3% per node at ≤500 kbit/s, so a unit at the edge of its range may fail to transmit. **This build does not fix that.** Trimming HSI16 against the USB start-of-frame is the planned fix; it needs a bench measurement first.

## BOOT0 option bytes (`applocation_g431` only): read before flashing
On its first start the firmware sets `nSWBOOT0 = 0` and `nBOOT0 = 1`, then resets once.

What changes after that:
- **Firmware updates still work.** The host's DFU detach request makes the firmware jump to the ROM bootloader in software (`dfu-util -e`, or the candleLight flashing tools). This path doesn't use the BOOT0 pin.
- **The BOOT0 jumper or pads no longer do anything.**
- **If an update fails and leaves no working firmware, you need SWD to recover.** The STM32G4 has no "empty flash" check.
  - MKS: SWD header J4.
  - LC board: SWD pads on the back.
- **To undo it:** set `nSWBOOT0 = 1` with STM32CubeProgrammer, over SWD or from the ROM bootloader.

The firmware tries this at most once per power-up, so it can't get stuck in a reset loop if programming fails.

Flashing `applocation_g431_bootpin` afterwards does **not** undo it; only CubeProgrammer does.

To get a build without it, use `applocation_g431_bootpin`.

## Build
```shell
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi-gcc.cmake
make -C build applocation_g431_fw applocation_g431_bootpin_fw
# results: build/applocation_g431_fw.bin, build/applocation_g431_bootpin_fw.bin
```

## Flash
1. **Back up first,** with the board in the ROM bootloader (BOOT0 jumper/pads fitted while plugging in). This only works if readout protection is off:
   ```shell
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:65536 -U backup.bin
   ```
2. Flash:
   ```shell
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D build/applocation_g431_fw.bin
   ```
3. Remove the BOOT0 jumper. Plug in again. The device should appear as "AppLocation G431 gs_usb".

## Known limits
- Not tested on hardware yet.
- No crystal, so the CAN clock tolerance is as described above.
- No watchdog. Upstream candleLight has none either; it's planned.
- USB suspend/resume:
  - On suspend, CAN goes off the bus (as upstream). Frames in flight are dropped without an echo.
  - On resume (same session), channels that were running restart with the same settings. The host isn't told; a bus-off state is cleared.
  - A USB reset cancels this, and stops a channel that was only restarted by a resume. After a reset the host has to reopen the channel.
- A USB reset on its own leaves running channels as they were (upstream behaviour).
- The USB OUT endpoint is single-buffered on the G4. PR #176 reported errors with double buffering, and that hasn't been retested.
- Other boards (F0/F4, bxCAN): the resume restart can hang the USB interrupt if the bus is stuck dominant, since bxCAN waits without a timeout to leave init mode. A normal host open has the same issue today.
