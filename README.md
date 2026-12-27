# radeon_timings

Choose the GDDR6 timing set of an RDNA 4 graphics card on Linux.

AMD's Windows driver has a memory timing switch, Default and Fast. Linux has none. This project shows every timing set stored in your
card's BIOS and lets you pick any of them, without a reboot. It is a small kernel module that runs beside an unmodified `amdgpu`, plus a
command line tool.

```
$ radeon_timings
card       Navi 44, samsung memory
clock      up to 2574 MHz
timings    2446
autostart  set 2446 at 2574 MHz

  MHz    tCL tRCDRD tRCDWR    tRP   tRAS    tRC    tWR   tRFC
 2318     37     34     34     34     68    102     36    270
 2446     39     36     36     36     71    107     36    285  fast ACTIVE
 2575     40     38     38     38     75    113     37    300  normal default
 2704     42     40     40     40     79    119     42    315
 ...
```

> **Wrong timings can hang the card and lose unsaved work.** The tool lets you choose any set, including ones your memory cannot take.
> Nothing permanent is written: a reboot brings the defaults back.

## How sets work

**A set** is a full group of timings that AMD tuned for one memory clock. Its name is that clock: set 2446 is meant for memory running at up
to 2446 MHz. A lower set is tighter, so faster and less stable.

**Normal and Fast depend on the clock.** Normal is the lowest set at or above your memory clock, Fast is the next one down.

**Linux never changes the set.** The card starts with the one for its stock clock and keeps it, whatever clock you choose in LACT or
through `amdgpu`. So the higher you overclock, the tighter that set becomes next to AMD's own choice:

| Memory clock, MHz | Normal | Fast | Linux, only the clock raised |
| --- | --- | --- | --- |
| up to 2574 | 2575 | 2446 | 2575 = Normal |
| 2576-2704 | 2704 | 2575 | 2575 = Fast |
| 2706-2832 | 2833 | 2704 | 2575, one tighter than Fast |
| 2834-2960 | 2961 | 2833 | 2575, two tighter than Fast |

(Samsung memory, 2518 MHz stock.) Two things follow:

- On an overclocked card `set normal` and `set fast` may make it **slower** than doing nothing, because they choose a looser set. That can
  also be what makes a higher clock stable.
- The best clocks sit at the top of a range. At 2574 MHz Fast still means set 2446.

## What it gives

RX 9060 XT 16 GB, Samsung memory, synthetic tests. Games were not measured.

| Memory clock, set | Random writes, G/s | Read, GB/s |
| --- | --- | --- |
| 2518 MHz, 2575 (stock) | 2.165 | 319.4 |
| 2518 MHz, 2446 (Fast) | 2.254 (+4 %) | 319.4 |
| 2518 MHz, 2318 | 2.319 (+7 %) | 319.4 |
| 2574 MHz, 2446 (Fast) | 2.303 (+6 %) | 326.5 (+2 %) |

Sequential bandwidth depends on the clock only.

## Install

You need an RX 9060 or 9070 series card, `dkms`, `python3`, `zstd`, kernel headers, and a kernel built with BTF
(`CONFIG_DEBUG_INFO_BTF_MODULES`, as in most distributions).

```sh
sudo make install                 # DKMS module, command line tool, boot service (not enabled)
sudo radeon_timings download      # get AMD's module file, see below
sudo modprobe radeon_timings
```

No reboot is needed. On Arch there is a package recipe in `packaging/aur`.

- If your headers package has no `vmlinux` file, the module can only be built for the running kernel: after a kernel update, reboot and
  run `sudo dkms autoinstall`.
- `--clock` needs overdrive, for example `amdgpu.ppfeaturemask=0xffffffff` on the kernel command line.
- With Secure Boot the DKMS key has to be enrolled, as for any DKMS module.

### AMD's module file

The timings are written by AMD's own signed module, which runs on the card's security processor. It belongs to AMD and is not in
linux-firmware, so it is not shipped here. `download` fetches the 13 MB piece of AMD's Windows driver that holds it, straight from AMD, and
saves the 25 KB file unmodified. To use a driver you already have:

```sh
sudo radeon_timings download <amdkmdag.sys, a folder with it, or a driver installer>
```

The file is checked against a known SHA-256, and the card verifies AMD's signature.

## Use

```sh
radeon_timings                            # what is active and which sets there are; --all for every set and timing
sudo radeon_timings set fast              # or normal, or the MHz of a set, for example 2446
sudo radeon_timings set fast --clock 2574 # memory clock and set together, in the safe order
sudo radeon_timings test --minutes 10     # speed, then memory verification; an error goes back to Normal
sudo radeon_timings autostart on          # apply what is active now at every boot
sudo radeon_timings autostart off
sudo radeon_timings reset                 # the card's default set and the clock from before
```

`set` and `reset` act now and last until a reboot. `autostart` acts at the next boots and changes nothing now.

The screen goes dark for about 0.3 s when a set is applied: a lit display keeps memory at its top clock, and the firmware does not load a
set there.

**Test before you turn autostart on.** `radeon_timings test` needs a small ROCm program: run `make bench` before `sudo make install`
(`GFX=gfx1201` for the RX 9070 series). Without ROCm use [memtest_vulkan](https://github.com/GpuZelenograd/memtest_vulkan). A short benchmark
shows speed, not stability.

**With LACT:** set the clock in LACT and the set here. The set stays when the clock changes. `autostart` saves the clock only if it was
changed with `--clock`, so the two do not fight over it.

### If the card hangs

Reboot. The card itself always starts with its default timings.

Autostart does not repeat a bad run: if the computer went down without a clean shutdown, or the GPU was reset, autostart pauses until you
turn it on again. A power cut looks the same and pauses it too. One case gets through: the screen hangs without a GPU reset and you then
shut down with the power button. For that, add `systemd.mask=radeon_timings.service` to the kernel command line in the boot menu for one
boot, and run `sudo radeon_timings autostart off`.

## What "ACTIVE" means

Live timings cannot be read back from these cards. `ACTIVE` is the last set applied by this module. Before that it is the card's default:
the set for the stock clock, by AMD's rule. That was confirmed by speed on the card above. If you unload the module and load it again, it
no longer knows what was chosen and shows the default, although the chosen set stays in effect. Run `reset` before unloading it.

After a GPU reset the card is back on the default set, and nothing is applied again by itself.

## Tested on

| Card | State |
| --- | --- |
| RX 9060 XT 16 GB, Samsung, kernel 7.3.7 | everything above |
| RX 9070 XT 16 GB, Samsung | switching sets, reported by another owner |

Not tested: Hynix memory, suspend and resume (the module is written to apply the set again), several monitors. It builds for kernel 6.18 but
was not run there. Reports are welcome.

## For other software

Files in `/sys/bus/pci/devices/<card>/radeon_timings/`:

| File | Access | Content |
| --- | --- | --- |
| `sets` | everyone, read | a header line, then one line per set: MHz and timings in memory command clocks |
| `status` | everyone, read | `key=value` lines: `state`, `set`, `default`, `normal`, `fast`, `ceiling_mhz` and others |
| `select` | root, write | `default`, `normal`, `fast` or the MHz of a set. Writing the active one does nothing |

`state` is `default` (nothing chosen, or `default` written), `active`, `reset` (after a GPU reset), `lost` (during sleep) or `unknown` (a
switch failed half way). Writing `select` returns `EINVAL` for a set the BIOS lacks, `EBUSY` if memory did not leave its top clock, `ENOKEY`
if AMD's file is missing, `EIO` after a failure of the security processor.

`radeon_timings --json` prints all of it. How it works inside: [docs/how-it-works.md](docs/how-it-works.md).

Remove with `sudo radeon_timings reset; sudo make uninstall`. Licence: GPL-2.0-only. Not affiliated with AMD.
