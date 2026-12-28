# Insomniac patches for the Galaxy S7 / S7 edge (Exynos 8890)

Patches for [HeroGrace-kernel](https://github.com/boloaimer/HeroGrace-kernel), made on branch `stable`, commit `ec7b697b`. Private for now.

**State, 28 December 2026**

- The same code runs on a real S7 edge: it boots, all GPU steps and voltages read back right, HeatGuard runs.
- RAM at 1820, 1846 and 1872 MHz ran a 20 second memory test without an error (264 to 295 GB each) at the voltages below. The GPU steps above 806 are not tested under load yet.
- At a GPU clock of 650 MHz the faster RAM changes nothing in 3DMark Slingshot: the GPU's own cores are the limit there. Higher GPU clocks are next.
- With 0005 on the phone and Android's cap lifted by hand (what 0006 does), the GPU goes to 806 MHz under load. Before, it never left 650.
- **Open:** in the first 3DMark run at 806 MHz and 750 mV the picture froze for a moment and came back. Probably too little voltage: 806 had never really run before. Being checked.
- The public source with these patches compiles completely (GCC 13). In an emulator it writes the same clock registers as the tested phone kernel, in all 144 GPU and 528 RAM speed changes that were compared.

| Patch | What it does | Needs |
|---|---|---|
| 0001 | The GPU no longer holds the RAM at 1539 MHz | nothing, one line. Skip it if you already fixed this |
| 0002 | `volt_table` of devfreq: a lock was never released after an unknown speed | nothing |
| 0003 | GPU steps 858, 910 and 962 MHz | nothing |
| 0004 | RAM overclock up to 1872 MHz, and HeatGuard at 98 °C | nothing, but the RAM is only useful with 0001 |
| 0005 | The GPU no longer gets stuck at 650 MHz when `max_clock` is higher | 0003 for the new steps, the rest works without it |
| 0006 | Android can no longer hold the GPU at 650 MHz through `/sys/kernel/gpu/gpu_max_clock` | nothing, one line |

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

## 0004: RAM overclock

The top level (1794 MHz) can run at 1820, 1846 or 1872. It keeps its name 1794000 everywhere, so everything that asks for the top speed goes on working.

| MHz | PLL M (P 3) | SMC clock | First voltage to try |
|---|---|---|---|
| 1794 (stock) | 207 | 897 | 831.25 mV |
| 1820 | 210 | 910 | 837.5 mV |
| 1846 | 213 | 923 | 856.25 mV |
| 1872 | 216 | 936 | 875 mV |

How a change works: the RAM goes to 1539 MHz, then PLL, timings, bus ratio and voltage of the top level are rewritten, then it goes back up. It can be undone at any time.

- The timings are in `insomniac8890_rows.h`. They were calculated from the way Samsung's own rows grow with the speed.
- The kernel first compares the stock row with the known one, for the S7 edge's RAM (type `0x01052201`). Another RAM type is refused with "unknown RAM table", and the phone stays stock.
- 1872 is the sensible end: the bus above the RAM controller runs at 936 MHz.
- The PHY has its own number for the speed. It stays at 1794 on purpose: on the Exynos 9611, changing that number alone froze the tablet.
- `INSOMNIAC_RAM_DELAY` in `insomniac8890.c` is 0: the RAM changes only by hand. With 60, for example, it applies `INSOMNIAC_RAM_MHZ` and `INSOMNIAC_RAM_UV` 60 seconds after the boot. Don't switch it on before the speed is proven.

## 0004: HeatGuard

Samsung's steps start at 81 °C on the big cores and at 91 °C on the GPU in this kernel, and they are large. HeatGuard looks at the sensors up to 50 times per second and takes away one speed step at a time at 98 °C. It gives them back at 95 °C.

Samsung's own steps stay as a second line, at 101 °C and more. The hardware stop at 115 °C and the camera's sensor are not touched.

## Files in /sys/kernel/insomniac

| File | Read | Write |
|---|---|---|
| `version` | version | |
| `ram` | speed, voltage and PLL read back | `1820 837500` (MHz, µV) or `stock` |
| `heat` | temperatures, highest values, limits | anything: starts a new measurement |
| `heat_limit` | limit in °C | 60 to 100 |

`tools/s7oc.sh` shows all of it on the phone, tests one RAM speed at a time with `ramcheck`, and measures the gain of several speeds in one run with `ramcmp` (both: `aarch64-linux-gnu-gcc -O2 -static -pthread x.c -o x`). `ramcmp` pauses AutoSMP while it measures: with AutoSMP on, only 2 of the 8 cores were awake at the start of a run, which made the bandwidth numbers useless. A clean result is only the first half. On our other phones, only a 3D load like 3DMark Slingshot found the last errors.

## Also seen in this kernel, not patched here

- `set_gpu_custom_max_clock()` accepts any number up to the limit, for example 900. `gpu_dvfs_get_level()` then returns -1, because there is no such step. A check for a real step would be safer.
- `adb reboot recovery` needs a `/misc` line in the ROM's fstab. LineageOS and TWRP use the partition `OTA` for it on this phone, not `PARAM`.

## License

GPL-2.0, like the kernel.
