# AppLocation G431 build (`applocation_g431`)

candleLight firmware for STM32G431 USB-CAN FD adapters wired like the Makerbase MKS CANable V2.0. These boards are known to match:
- Makerbase MKS CANable V2.0
- Makerbase MKS CANable V2.0 Pro. Makerbase publishes no schematic for it; the match is taken from Elmue's CANable 2.5 "Multiboard" firmware, which runs on it with the same pins (FDCAN1 on PB8/PB9, no crystal, LEDs on PA0/PA15).
- LC Technology LC_CANABLE_V2.1 (also sold under other brand names)

This is an AppLocation build. It is not made or supported by Makerbase, LC Technology or the CANable project. Those names only say which hardware it runs on.

**Status:** pre-release `v0.1.0-rc1` flashed on an LC_CANABLE_V2.1 and an MKS CANable V2.0 Pro (2026-12-02). On both it enumerates as "AppLocation G431 gs_usb", binds Linux `gs_usb`, and sets the option bytes at first start.

Bench results on the Pro, against a second gs_usb adapter on a two-node bus (Linux 7.0):
- Classic 500 kbit/s: no loss, duplicates or reordering, in both directions at once at about 50% load, and in bursts near full bus load (about 4,000 frames/s). The RX overflow counter stayed at 0.
- Forced bus-off (both nodes sending the same ID with different data): reported in order as bit errors, warning, passive, bus-off, then "restarted" once, about 133 ms later. No bus-error reports while bus-off. A second bus-off 250 ms later was reported and recovered too.
- CAN-FD 500k/2M, 64-byte frames, with and without BRS: no loss in bursts or with both sides sending.
  - The first FD run had errors for about 115 ms on both nodes, then none. It didn't happen again in five further tries (restarting either node, switching from classic to FD, after a bus-off). The other adapter's FD support was itself untested, so the cause is open.
- One-hour load test: 30 min classic 500k (8-byte frames), then 30 min FD 500k/2M (64-byte frames, BRS). Both nodes sent about 950 frames/s at the same time. Result: about 1.7 million frames each way per phase, with no loss and no gaps in the frame counter. No bus errors or error-state changes on either node, no RX overflow and no reset.
- USB reset during traffic (`usbreset`, then the interface reopened): 200 resets, half while receiving a flood and half while sending one, with no failure. After each reset the adapter stayed off the bus (no ACKs) until reopened. Then it received again, and a fresh frame was echoed and reached the other node. For comparison, the CANable2-MKS firmware from candleLight PR #176 stopped delivering anything to the PC after the first reset, on two LC boards: the customer's file and the build a new board shipped with. Another reset or reopen didn't recover it; only a replug did.
- HSI16 error, measured over USB: +0.04% to +0.1%.

**Not yet tested:** Windows; CAN traffic on the LC board; recovery from a bus held dominant.

One build, `applocation_g431_fw.bin`. At first start it sets the option bytes so that PB8 (BOOT0, shared with CAN RX) no longer selects the ROM bootloader; see "BOOT0 option bytes" below. After that every reset boots this firmware, so a watchdog or fault reset brings the adapter back by itself.

The watchdog and fault reset are turned on at run time, **only** if the option bytes this boot runs with make a reset boot the firmware. If setting them was refused or failed, a reset while powered would land in the ROM bootloader, which is no better than a hang, so they stay off.

## What's in it
Based on upstream candleLight `master` (3e0a95d, 2026-11-25). Compared with the `CANable2_MKS_fw.bin` build from PR #176, it adds:

| Change | Why |
|---|---|
| Upstream code since 2024, including the 2026-06-11 USB-reset fix (`6666d98`, `141ae17`) | PR #176 stops sending frames to the PC after a USB reset during a transfer, until unplugged |
| HSI48 trimmed to the USB start-of-frame (CRS) | The **USB** clock stays accurate over temperature. This does **not** affect the CAN clock (see Clocks) |
| USB suspend pauses CAN, and resume continues it, with queued frames and TX echoes kept | Before, CAN was switched off on suspend and never back on, while the host thought the channel was still open; dropped echoes also left a host like Nightrider waiting for TX slots |
| A USB reset stops CAN until the host opens it again | After a host reboot with USB power kept, the adapter no longer stays on the bus with nobody using it |
| The host clearing an endpoint halt (e.g. WinUSB `WinUsb_ResetPipe`, `libusb_clear_halt`) no longer leaves the IN path dead | The HAL silently abandoned the frame in flight, so nothing reached the host again until replugged: the field symptom, inherited from upstream and PR #176 |
| USB data path made safe against resets: frames to the host are taken and submitted atomically; the OUT endpoint is only armed with a buffer we own; frame buffers hold whole USB packets, and over-long transfers are dropped | Fixes ways the adapter could stop delivering frames until replugged, or corrupt memory, around USB resets and early configuration (some inherited from upstream) |
| BOOT0 taken from the option bytes, set once at first start | PB8 is both BOOT0 and CAN RX. A quick replug or a reset while powered could start the ROM bootloader |
| STM32G4 support: ST HAL v1.2.7, CMSIS device v1.2.6, clock setup and FDCAN pins taken from PR #176 | Upstream has no G4 support |
| HSI16 (the CAN clock) trimmed against the USB start-of-frame | No crystal: untrimmed HSI16 is about ±1% off, too much for some buses |
| Watchdog (about 1 s) and a reset instead of a hang on a fault, when a reset is safe (see above) | Any lock-up recovers by itself |
| Smaller fixes: vector table set after a ROM "leave DFU" jump; TSEG1 of 256 no longer truncated; AHB clock settles 1 µs at /2 before going to 160 MHz; frames from the host with a DLC above 15 are dropped | From the reviews |
| Bus-off and error state can't be committed, or a recovery restart the controller, after the host closed the channel or USB suspended it; a status frame that found no free buffer is sent later instead of lost, and the recovery doesn't wait for it | A stale bus-off recovery could put a closed channel back on the bus (ACKing) before the host reopened it |
| Bus-off recovery follows the controller: only a controller halted in bus-off is restarted, "restarted" is reported when it actually leaves bus-off, leaving bus-off cancels a pending restart, and a second bus-off after a restart is reported again (so a host doing its own recovery asks again). Bus errors aren't reported while bus-off: the M_CAN marks each step of its recovery as a bit error. Host test: `tests/can_recovery/run.sh` | A restart timer could restart a healthy channel (e.g. after a resume from bus-off), dropping frames already echoed; "restarted" could reach the host while still bus-off (slow bus, or held dominant) |
| RX error-passive reported as such in the state frame | The 7-bit RX error counter never reaches 128; the separate RX-passive bit is now used |
| RX FIFO overflow reported to the host (`GS_CAN_FLAG_OVERFLOW`) | Lost frames are visible: Linux counts them, Nightrider warns |
| Diagnostics string (USB string index 0xE1) | Reset cause, clock trim and error, overflows, uptime for bench tests |

USB names:
- Manufacturer: "AppLocation"
- Product: "AppLocation G431 gs_usb"
- Configuration string: the git hash

The USB ID stays 1d50:606f, so Linux `gs_usb`, WinUSB and Nightrider see it as a normal candleLight device.

## Clocks
- SYSCLK is 160 MHz from HSI16 through the PLL. FDCAN runs at 80 MHz from PLL Q.
- **These boards have no crystal.** Untrimmed, the CAN bit rate is only as accurate as HSI16 (about ±1%). With Linux-style bit timing a bus tolerates roughly ±0.3% per node at ≤500 kbit/s.
- **HSI16 trim** (`src/device/hsi_trim_g4.c`, details in the comment at the top):
  - It measures HSI16 against the host's 1 ms USB start-of-frame and adjusts `HSITRIM` one step at a time.
  - It needs two measurement windows in a row to agree before it changes anything.
  - It learns the size of a trim step from what each change did, using two agreeing windows. It reverses its step direction only when two steps in a row say so.
  - It stays within ±8 steps of the start value.
  - **Calibration discontinuity:** the datasheet's trim step is 0.2–0.4%, except where the calibration code (`HSICAL`, factory value plus trim) is a multiple of 64. There, one step moves HSI16 4–8% the other way. The trim never leaves the block of 64 codes it started in: it doesn't take a step that would cross (`HSICAL` follows the trim one for one, RM0440).
  - **Readback check:** after each step it reads `HSICAL` back. If it isn't exactly the expected value, the boundary prediction can't be trusted: it undoes the step and stops adjusting until the next boot (`lock=hold` in the diagnostics). This is not expected on real chips; if the bench shows it, `HSICAL` doesn't behave as RM0440 says.
  - As fallbacks, it undoes any step whose measured effect is implausibly large, and returns to the start trim if it ever measures more than ±3% after moving the trim.
  - A unit whose factory code sits near a boundary may only be partly corrected; the diagnostics then show `lock=0` and `bnd` above 0.
  - Errors beyond ±3% are treated as bad measurements and never acted on.
  - **Baseline build without the trim:** `cmake ... -DAPPLOCATION_HSI_TRIM=OFF`. HSI16 stays at the factory trim; the diagnostics show `trim=off`. Use it to test USB behaviour separately from the clock.
  - After a gap in USB frames it measures afresh with short windows before claiming lock again.
  - It settles within a few seconds of enumeration. After that it re-checks every second, which tracks temperature drift.
  - The remaining error is at most half a trim step plus 0.03%, plus the host's own SOF error. That's about 0.18% if a step is 0.3%. Until it has measured a step (`step=~` in the diagnostics) it uses the assumed 0.3%, so the remaining error can be up to 0.18% even if the real step is smaller. If the real step is 0.5% or more, the margin to the bus's ±0.31% is too thin. The step size isn't confirmed on hardware yet; the diagnostics string shows the learned value.
  - The trim stays within ±8 steps of the start value. A unit further off than that stays off; the diagnostics then show `lock=0`.
  - It only works while USB is active and configured. When suspended, it keeps the last trim.
  - The host simulation `tests/hsi_trim/run.sh` (exits 1 on failure) covers several cases: wrong guesses of the step direction and size, jitter and outliers, bursts where the USB interrupt is busy, drift, a host SOF that is off, slow main-loop polling, the ±8-step limit, calibration boundaries near the factory code, `HSICAL` not following the trim, and SOF gaps (also that the diagnostics drop `lock` during a gap).
  - It does not model trim steps that are uneven or don't increase steadily with the trim value, PLL settling, CAN frames in flight during a change, or USB suspend/replug. Those need the bench.

## BOOT0 option bytes: read before flashing
On its first start the firmware sets `nSWBOOT0 = 0` and `nBOOT0 = 1`, then resets once.

What changes after that:
- **Firmware updates still work.** The host's DFU detach request makes the firmware jump to the ROM bootloader in software (`dfu-util -e`, or the candleLight flashing tools). This path doesn't use the BOOT0 pin.
- **The BOOT0 jumper or pads no longer do anything.**
- **If an update fails and leaves no working firmware, you need SWD to recover.** The STM32G4 has no "empty flash" check.
  - MKS: SWD header J4.
  - LC board: SWD pads on the back.
- **To undo it:** set `nSWBOOT0 = 1` with STM32CubeProgrammer, over SWD or from the ROM bootloader.

The firmware never retries straight after its own option-byte reload, so it can't get stuck in a reset loop if programming fails.

It doesn't touch option bytes that aren't in a known good state:
- an option-byte validity error (`OPTVERR`, for example after a power cut during an earlier write);
- read protection other than level 0.

**A power cut during the write itself can leave invalid option bytes (and RDP level 1).** That's why the board test does it only on a unit with SWD attached.

Flashing other firmware afterwards does **not** undo it; only CubeProgrammer does.

There is no build that leaves the BOOT0 pin active: without the option bytes, the watchdog would reset into the ROM bootloader, and quick replugs would too.

## Download
Released builds are on the [Releases page](https://github.com/kbuckham/candleLight_fw/releases): `applocation_g431_fw.bin` plus `SHA256SUMS`. Check the file with `sha256sum -c SHA256SUMS`, then flash it as below. A release marked **pre-release** is for testing only.

Every push to this branch is also built by GitHub Actions (workflow "AppLocation G431", which also runs the host tests). The build is attached to the run, under Actions; downloading it needs a GitHub login, and it expires after 90 days.

To publish a release, push a tag `vX.Y.Z` (or `vX.Y.Z-rcN` for a pre-release) on this branch; the workflow builds it and creates the release.

## Build
```shell
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi-gcc.cmake
make -C build applocation_g431_fw
# result: build/applocation_g431_fw.bin
```
Options (add to the `cmake` line):
- `-DAPPLOCATION_HSI_TRIM=OFF`: factory HSI16 trim, for a baseline.
- `-DAPPLOCATION_BENCH_80MHZ=ON`: **bench only.** SYSCLK 80 MHz and no trim, for sweeping `HSITRIM` by hand. Across a calibration boundary HSI16 can run 4–8% fast, which at the normal 160 MHz would take the core past its 170 MHz rating. CAN bit rates are unchanged (FDCAN still runs at 80 MHz); CAN timestamps are unaffected.
- `-DAPPLOCATION_BENCH_OB=error|noreload|mark`: **bench only**, option-byte fault injection for the board tests (`src/device/device_g4.c`):
  - `error`: programming fails after `OPTR` was written; nothing is stored.
  - `noreload`: the option bytes are stored, but the reload is skipped, so that boot runs on the old values.
  - `mark`: normal, but the Work LED turns on just before programming starts, as a scope trigger for the power-cut test.

Only the release build is called `applocation_g431_fw.bin`. With any option above, the file is named after it, e.g. `applocation_g431_fw-trimoff.bin`, `-bench80mhz.bin`, `-benchob-error.bin`. Options stay in the CMake cache, so use a separate build directory for each variant (`-B build-trimoff`, ...).

## Flash
1. **Back up first,** with the board in the ROM bootloader (BOOT0 jumper/pads fitted while plugging in). This only works if readout protection is off:
   ```shell
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:65536 -U backup.bin
   ```
   Use the board's real flash size: `dfu-util -l` shows it, e.g. `/0x08000000/32*02Kg` is 64 KB (`:65536`), `64*02Kg` is 128 KB (`:131072`). Boards sold as the same model differ: an LC_CANABLE_V2.1 here has 128 KB.
2. Flash:
   ```shell
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D build/applocation_g431_fw.bin
   ```
3. Remove the BOOT0 jumper. Plug in again. The device should appear as "AppLocation G431 gs_usb".

**A board running other candleLight firmware with a DFU interface** (e.g. Elmue's CANable 2.5) may need no jumper: `dfu-util -d 1d50:606f -e` puts it in the ROM bootloader, then back up and flash as above. **Not every build can do this on a G431:** some jump to the bootloader only on the chips they were written for, and just restart instead. One example is the CANable2-MKS build from candleLight PR #176. On those, use the jumper. **Don't put such firmware on a board that has run this one.** That board then ignores the jumper (see "BOOT0 option bytes"), so only SWD can recover it. Set `nSWBOOT0 = 1` from the ROM bootloader first. If several adapters are plugged in, pick one with `-p <usb path>` or `-S <serial>` (`dfu-util -l` lists them).

**Updating a board that already runs this firmware:** the BOOT0 jumper no longer works (see above). Detach to the ROM bootloader over USB instead, then flash as in step 2:
```shell
dfu-util -d 1d50:606f -e
dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D applocation_g431_fw.bin
```

## Known limits
- Hardware testing so far: see Status.
- No crystal: the CAN clock depends on the HSI16 trim, which is not yet verified on hardware.
- If the option bytes couldn't be set (read protection on, an option-byte error, or the write failed), the board has no watchdog and no fault reset. With the BOOT0 pin active, a reset while powered would probably land in the ROM bootloader, because the transceiver holds PB8/BOOT0 high, so a lock-up there still needs a replug.
- After a debugger has been attached, the fault handler may stop at a breakpoint instead of resetting until the next power-off. This only affects bench units.
- USB suspend/resume:
  - On suspend, CAN goes off the bus and the queues are kept. On resume (same session), channels that were running restart with the same settings, queued frames are sent and echoes delivered. The host isn't told about the pause. Status frames still owed are kept. A channel that was bus-off is started again and reports "restarted" once the controller is out of bus-off; if the controller is still in its recovery sequence it isn't restarted a second time.
  - Frames already handed to the CAN controller (and echoed, as candleLight always does) when the suspend came may not reach the bus.
- **TX echo means "handed to the controller", not "sent"** (as in upstream candleLight). A frame still waiting in the controller when the channel goes bus-off is dropped by the restart, although the host already has its echo. Seen on the bench.
- A USB reset stops all channels and drops their queues. The host has to open them again.
- Host clears ENDPOINT_HALT:
  - on the IN endpoint while an FD frame is half sent: the whole frame is sent again. That is right for a host that cancelled its pending transfers first (as libusb and WinUSB usage expects); otherwise one frame is misaligned. A completion arriving more than 100 µs after the request can give one duplicate frame. A frame from a channel the host closed since is dropped, not sent again.
  - on the OUT endpoint: a frame the host finished writing is kept and sent; the first half of an FD frame whose second half the host cancelled is dropped. A host that clears the halt *without* cancelling a write it started loses that one frame (and its echo).
- A frame already handed to the USB hardware when the host closes a channel (no clear-halt) is still delivered when the host reads again, possibly after reopening. Linux `gs_usb` drops such a stray echo with a warning. The USB FS hardware can't take a submitted transfer back.
- If no frame buffer is free when the CAN state changes, the status frame is sent later. Bus-off and "restarted" are reported in that order, and the last frame always matches the controller; if the channel goes bus-off again before the earlier frames could be sent, only the latest bus-off is reported. For other changes (warning, passive, active) the host gets the state at the time the frame is sent, so it can miss a short-lived one. If received frames were waiting when an automatic bus-off recovery restarts the controller, they are lost and the next received frame carries the overflow flag.
- G431 (M_CAN): after a restart from bus-off, "restarted" comes only when the controller has finished its recovery sequence (129 × 11 recessive bits: about 140 ms at 10 kbit/s). With the bus held dominant it stays bus-off, and the host gets no "restarted".
- The USB OUT endpoint is single-buffered on the G4. PR #176 reported errors with double buffering, and that hasn't been retested.
- Other boards (F0/F4, bxCAN): bus-off recovery is not protected against a host closing the channel at the same moment (the M_CAN boards are); masking USB there would let a stuck bus hang USB, because bxCAN start waits without a timeout. Their restart resets the whole CAN peripheral, so "restarted" is reported on the next read; with the bus held dominant the restart itself waits, as above.
- Other boards (F0/F4, bxCAN) keep upstream's suspend behaviour (CAN off and queues purged, no restart), since bxCAN start waits without a timeout and would hang the USB interrupt on a stuck bus.

## Diagnostics
Read USB string 0xE1, for example with pyusb:
```shell
python3 -c "import usb.core,usb.util; d=usb.core.find(idVendor=0x1d50,idProduct=0x606f); print(usb.util.get_string(d, 0xE1))"
```
Example:
```
ovf=0 up=1234s trim=66/64 cal=98 err=+812@0s step=3100 lock=1 adj=2 bnd=0 rst=PIN,SFT
```
| Field | Meaning |
|---|---|
| `rst` | Reset cause of this boot. IWDG = watchdog; BOR = power-on; OBL = option-byte reload. SFT alone is a fault reset *or* a reset requested over USB (DFU detach also resets) |
| `up` | Seconds since boot |
| `trim` | HSITRIM now / at start (`off` in the trim-off and bench builds) |
| `cal` | HSICAL: factory calibration plus trim. The discontinuity is where this crosses a multiple of 64 |
| `err` | Last measured HSI16 error in ppm (+ = fast), and how many seconds ago |
| `step` | Learned ppm per trim step. With `~` in front: not learned yet, this is the starting guess |
| `lock` | 1 = error within the dead band. `hold` = adjusting stopped because `HSICAL` didn't follow a trim write |
| `adj` | Number of trim changes since boot |
| `bnd` | Steps refused or undone at a calibration boundary (multiple of 64), or undone because their measured effect was implausible. Above 0 usually means the factory code is near a boundary |
| `ovf` | CAN RX FIFO overflows since boot |
