# Insomniac patches for the Galaxy S7 / S7 edge (Exynos 8890)

Patches for [HeroGrace-kernel](https://github.com/boloaimer/HeroGrace-kernel), made on branch `stable`, commit `ec7b697b`. Private for now.

**State, 28 December 2026**

- The same code runs on a real S7 edge: it boots, all GPU steps and voltages read back right, HeatGuard runs.
- **The RAM overclock is real.** At the stock 831.25 mV every step up to 1976 MHz ran a 20 second memory test clean (240 GB or more each), and 2002 MHz gave 24 errors. At 875 mV 2002 is clean too.
- **What it gives:** the GPU copies 5 to 6 % faster at 1950 and 2002 MHz. 3DMark Slingshot does not notice the RAM: even 1539 MHz costs only 2.5 % in graphics test 1.
- With 0005 and 0006 the GPU really goes to 806 MHz. Slingshot, 806 against 650: test 1 +9 %, test 2 +19 %.
- **Open:** in the first 3DMark run at 806 MHz and 750 mV the picture froze for a moment and came back. Probably too little voltage, 806 had never really run before. It runs at 775 mV now. The steps above 806 are not tested under load yet.
- **Found: what holds the GPU's reads at 16.2 GB/s.** It is the clock of the crossbar between the GPU and the RAM (`ACLK_CCORE_528`), not the RAM. 0009 can change it. At 624 MHz instead of 528 the reads rise to 18.6 GB/s (+15.5 %) with no wrong data. 3DMark Slingshot does not notice it: 22.31 and 11.96 fps with the crossbar at 659 and the RAM at 1950 MHz, 22.08 and 11.85 at stock, GPU at 806 both times.
- The public source with these patches compiles completely (GCC 13). In an emulator it writes the same clock registers as the tested phone kernel, in all 144 GPU and about 4100 RAM, INT, bus and crossbar changes that were compared.

| Patch | What it does | Needs |
|---|---|---|
| 0001 | The GPU no longer holds the RAM at 1539 MHz | nothing, one line. Skip it if you already fixed this |
| 0002 | `volt_table` of devfreq: a lock was never released after an unknown speed | nothing |
| 0003 | GPU steps 858, 910 and 962 MHz | nothing |
| 0004 | RAM overclock up to 1872 MHz, and HeatGuard at 98 °C | nothing, but the RAM is only useful with 0001 |
| 0005 | The GPU no longer gets stuck at 650 MHz when `max_clock` is higher | 0003 for the new steps, the rest works without it |
| 0006 | Android can no longer hold the GPU at 650 MHz through `/sys/kernel/gpu/gpu_max_clock` | nothing, one line |
| 0007 | RAM steps up to 2080 MHz, and a faster bus to the RAM | 0004 |
| 0008 | How many requests to the RAM the GPU may have open, adjustable | 0004 |
| 0009 | The clock of the crossbar between GPU and RAM, adjustable. Also keeps the camera's clocks right with a faster bus | 0007 |

## Apply

```
git am patches/*.patch
```

Your current source is newer than the public one, so 0003 will probably not fit into `gpu_exynos8890.c` by itself. By hand it is:

1. Put the three new rows on top of `gpu_dvfs_table_default`, above 806.
2. `GPU_MAX_CLOCK_LIMIT` to 962.
3. `GPU_MAX_CLOCK` and `GPU_TEMP_THROTTLING1` to 650, if they are at 702. 650 is Samsung's stock speed. THROTTLING1 must never be above `GPU_MAX_CLOCK`: the way back from that heat step then fails and the GPU stays slow.
4. Remove the rows 754 and 728, if they are still there. The ECT has no clocks and no GPU memory voltage for them.
5. The check in `gpu_dvfs_decide_max_clock()` and the `#include`.

The GPU files are the ones of Mali r30p0, `drivers/gpu/arm/t8xx/r30p0`. HeatGuard needs `CONFIG_SEC_BSP=y`, which your configuration has.

## 0001: the 1539 MHz limit

`GPU_PMQOS_MIF_MAX_CLOCK` limits the RAM to 1539 MHz as soon as the GPU runs at 650 MHz or more. The RAM loses 14 % of its clock exactly when a game needs it. With 0 the driver never asks for the limit. Samsung did the same on the Exynos 7420 and 7890.

## 0003: GPU steps

The boot loader's table (ECT) has 12 GPU levels, but the driver never uses 683, 572 and 455 MHz. `S5E8890-insomniac.c` removes those three, moves the other nine down and writes the new ones on top. The PLL settings go into rows of rates that no level uses.

| MHz | PLL (26 MHz × M / 4) | Core | GPU memory |
|---|---|---|---|
| 962 | M 148 | 900 mV | 925 mV |
| 910 | M 140 | 850 mV | 887.5 mV |
| 858 | M 132 | 800 mV | 862.5 mV |

- The phone still boots at 650. The user picks more through `max_clock` or an app like hKtweaks.
- If the ECT looks different from what the code expects, nothing is changed and the limit goes back to 806.
- The power controller (CL-DVFS) fine tunes the voltage by level number and has no values for the new steps. `apm-exynos.c` corrects the number and leaves the fine tuning off for the three new steps.

## 0005: the GPU stuck at 650 MHz

The table's fifth column is the load above which the governor goes one step up. It was 100 for every step from 650 MHz on, and the load never gets above 100. So with `max_clock` at 702 or 806 the GPU stayed at 650. `highspeed_clock` helps only from a low step: the first moment below 98 % load brings the GPU back to 650, for good.

By hand, in `gpu_dvfs_table_default`: on all rows from 650 MHz up, `max_threshold` 100 becomes 98, and `down_staycount` 1 becomes 5, the value 650 already has. While `max_clock` is 650, nothing changes.

## 0006: Android's own cap

The second reason for 650 MHz. Android writes 650 into `/sys/kernel/gpu/gpu_max_clock`, and that lock beats `max_clock`. On the phone `dvfs_max_lock_status` showed `[1:650]` while `max_clock` said 806. You already ignore `dvfs_max_lock` for Game Launcher, this is the newer file for the same lock.

By hand, in `gpu_custom_interface.c`: `return count;` at the start of `set_kernel_sysfs_max_lock_dvfs()`. Heat limits have a lock of their own and still work.

## 0004 and 0007: RAM overclock

The top level (1794 MHz) can run at 1820 to 2080 MHz in steps of 26 (0004 alone: up to 1872). It keeps its name 1794000 everywhere, so everything that asks for the top speed goes on working.

| MHz | PLL M (P 3) | SMC clock | Bus | Tested on one phone |
|---|---|---|---|---|
| 1794 (stock) | 207 | 897 | 936 | 831.25 mV |
| 1872 | 216 | 936 | 936 | clean at 831.25 mV |
| 1950 | 225 | 975 | 988 | clean at 831.25 mV |
| 1976 | 228 | 988 | 988 | clean at 831.25 mV, the last one |
| 2002 | 231 | 1001 | 1014 | errors at 831.25 mV, clean at 875 mV |
| 2028 to 2080 | 234 to 240 | 1014 to 1040 | 1014 to 1040 | not tested |

These are short memory tests. For every day stay two steps below the first step with errors, or give it more voltage.

How a change works: the RAM goes to 1539 MHz, then PLL, timings, bus ratio and voltage of the top level are rewritten, then it goes back up. It can be undone at any time.

- The timings are calculated from the way Samsung's own rows grow with the speed (`ram_times[]`). The formulas give the stock rows for 1716 and 1794 MHz back bit by bit.
- The kernel first compares the stock row with the known one, for the S7 edge's RAM (type `0x01052201`). Another RAM type is refused with "unknown RAM table", and the phone stays stock.
- The bus above the RAM controller must not be slower than half the RAM's speed. It runs at 936 MHz, so above 1872 it rises by itself. Its PLL (BUS3_PLL) is rated up to 2000 MHz, which is 1000 for the bus.
- With 0007 alone, a bus above 936 also makes some camera and scaler clocks faster. 0009 fixes that. Take both or don't use the camera then.
- The PHY has its own number for the speed. It stays at 1794 on purpose: on the Exynos 9611, changing that number alone froze the tablet.
- `INSOMNIAC_RAM_DELAY` in `insomniac8890.c` is 0: the RAM changes only by hand. With 60, for example, it applies `INSOMNIAC_RAM_MHZ` and `INSOMNIAC_RAM_UV` 60 seconds after the boot. Don't switch it on before the speed is proven.

## 0008: the GPU's open requests

Samsung's bus traffic shaper (`bts-exynos8890.c`) lets each of the GPU's two ports have 32 requests to the RAM open at a time, and 16 below 419 MHz. The video decoder gets 1024 when it is busy.

This is how fast the GPU moves data, measured on the phone with `tools/gpubw.c`. The speeds took turns, so heat was the same for all of them, and there was no wrong data in any run:

| GPU 806 MHz | 1539 | 1794 (stock) | 1950 | 2002 | What limits it |
|---|---|---|---|---|---|
| Copy | -7 % | 7.2 to 7.5 GB/s | +5 to 6 % | +6 % | the RAM |
| Write | -1 to -2 % | 15.7 to 16.2 GB/s | 0 to +1 % | 0 % | the GPU's clock, at 650 MHz it is 19 % slower |
| Read | 0 % | 16.2 GB/s | 0 % | 0 % | neither of them |

Reads also stay the same when the GPU's own way to the RAM runs at 936 or 988 instead of 800 MHz, and lose only 6 % with the GPU at 650.

The limit on open requests was the first suspect, and it is **not** the reason. On the phone, 64, 128 and 1024 changed nothing, and 16 made the reads 25 % slower. So 32 is enough, and `gpu_requests` is only useful for tests (`s7oc.sh traffic`).

## 0009: the crossbar

Everything the GPU reads goes through the crossbar in the middle of the chip (TREX_CCORE, clock `ACLK_CCORE_528`). Samsung changes its clock together with the RAM level. That is why the reads looked as if they followed the RAM, but only below 1539 MHz:

| RAM | Crossbar | Reads | Bytes per crossbar clock |
|---|---|---|---|
| 1794 | 528 | 16.20 GB/s | 30.7 |
| 1539 | 528 | 16.20 GB/s | 30.7 |
| 1352 | 400 | 12.23 GB/s | 30.6 |
| 1144 | 336 | 10.36 GB/s | 30.8 |

The most it could move is 32 bytes per clock. The proof, with the RAM at 1794 MHz and 831.25 mV the whole time, and no wrong data:

| Crossbar | Clock | Reads | Write | Copy |
|---|---|---|---|---|
| 528 (stock) | | 16.13 GB/s | 16.10 GB/s | 7.37 GB/s |
| 468 | -11.4 % | -11.3 % | -0.7 % | +1.2 % |
| 400 | -24.2 % | -24.1 % | -1.7 % | +1.1 % |
| **624** | **+18.2 %** | **+15.5 %** (18.6 GB/s) | +0.3 % | -3.6 % |

Copy moves by several percent from run to run, so its numbers here mean "no clear change".

Together with the RAM overclock, against stock, again without wrong data:

| Crossbar | RAM | Reads | Copy |
|---|---|---|---|
| 624 | 1794, 831.25 mV | +15.3 % | +2.3 % |
| 624 | 1872, 850 mV | +15.6 % | +5.8 % |
| 659 | 1950, 875 mV | +16.2 % (18.7 GB/s) | +7.5 % |

So above 624 MHz the reads meet the next limit. It is not the RAM. It fits the GPU's own clock: 23 bytes per GPU clock, at 806 and at 650 MHz. Not proven yet, 858 MHz would show it.

`crossbar` accepts 400, 468, 528 and 624 MHz, and applies to the RAM's top level only. 624 is clean in one short test on one phone. It has not seen a 3D load yet.

Where the clocks come from:

- 528 comes from BUS0_PLL and 400 from BUS1_PLL. Samsung uses both already, at different RAM levels.
- 468 and 624 come from BUS3_PLL (1872 MHz). `TOP_MUX_SCLK_BUS3_PLL` normally passes only a quarter of it. The driver switches it to the full clock, and the crossbar's own divider makes 624 (1/3) or 468 (1/4).
- With a bus of 962, 988, 1014 or 1040 MHz the BUS3_PLL is faster, and the 624 step becomes 641, 659, 676 or 693 MHz. The RAM steps above 1872 raise the bus, so they do this too (1950: 659 MHz).

**The camera.** The INT levels 650 to 670 (camera, scalers) use the same quarter of BUS3_PLL. So before the driver touches that source, it moves these levels to 528 MHz from BUS0_PLL. That is what Samsung's own next level up uses, and the INT voltage is the same on all chip groups. Then it looks at every mux in the chip that could be using the source, and gives up with "busy" if one does. In the emulator no camera or scaler clock changes its speed at any crossbar setting. A real recording with 624 MHz still has to be tested.

The crossbar has no voltage of its own in the tables. Most likely it runs on the RAM's voltage (MIF), so if 624 MHz makes errors, more RAM voltage is the first thing to try.

The CPU does not use this crossbar for its RAM traffic as far as we can tell. It has its own junction (SCI, `ACLK_CCORE_800`), which is the `bus` file. At 988 MHz the CPU writes 5 % and reads 1.6 % faster.

## 0004: HeatGuard

Samsung's steps start at 81 °C on the big cores and at 91 °C on the GPU in this kernel, and they are large. HeatGuard looks at the sensors up to 50 times per second and takes away one speed step at a time at 98 °C. It gives them back at 95 °C.

Samsung's own steps stay as a second line, at 101 °C and more. The hardware stop at 115 °C and the camera's sensor are not touched.

## Files in /sys/kernel/insomniac

| File | Read | Write |
|---|---|---|
| `version` | version | |
| `ram` | speed, voltage and PLL read back | `1820 837500` (MHz, µV) or `stock` |
| `bus` | like `ram` | `936 1`: bus in MHz (936 to 1040 in steps of 26), and 1 if the GPU's own way should run like it instead of at 800 MHz. Stock is `936 0` |
| `crossbar` | like `ram`: crossbar speed and source, and who uses the shared source | `400`, `468`, `528` (stock) or `624` |
| `gpu_requests` | the limit, and what the hardware holds at both ports | 8 to 1024, stock is 32 |
| `heat` | temperatures, highest values, limits | anything: starts a new measurement |
| `heat_limit` | limit in °C | 60 to 100 |

`tools/s7oc.sh` shows all of it on the phone, tests one RAM speed at a time with `ramcheck`, and measures the gain of several speeds in one run with `ramcmp` (both: `aarch64-linux-gnu-gcc -O2 -static -pthread x.c -o x`). `ramcmp` pauses AutoSMP while it measures: with AutoSMP on, only 2 of the 8 cores were awake at the start of a run, which made the bandwidth numbers useless. `gpubw` does the same with the GPU doing the work, it needs the Android NDK. A clean result is only the first half. On our other phones, only a 3D load like 3DMark Slingshot found the last errors.

## Also seen in this kernel, not patched here

- `set_gpu_custom_max_clock()` accepts any number up to the limit, for example 900. `gpu_dvfs_get_level()` then returns -1, because there is no such step. A check for a real step would be safer.
- `adb reboot recovery` needs a `/misc` line in the ROM's fstab. LineageOS and TWRP use the partition `OTA` for it on this phone, not `PARAM`.

## License

GPL-2.0, like the kernel.
