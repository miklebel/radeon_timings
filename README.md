# radeon_timings

[![Release](https://img.shields.io/github/v/release/miklebel/radeon_timings?label=Release&style=flat-square)](https://github.com/miklebel/radeon_timings/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/miklebel/radeon_timings/total?label=Downloads&style=flat-square)](https://github.com/miklebel/radeon_timings/releases)
[![Latest release downloads](https://img.shields.io/github/downloads/miklebel/radeon_timings/latest/total?label=Downloads%20of%20latest&style=flat-square)](https://github.com/miklebel/radeon_timings/releases/latest)
[![Stars](https://img.shields.io/github/stars/miklebel/radeon_timings?label=Stars&style=flat-square)](https://github.com/miklebel/radeon_timings/stargazers)
[![Open issues](https://img.shields.io/github/issues/miklebel/radeon_timings?label=Issues&style=flat-square)](https://github.com/miklebel/radeon_timings/issues)
[![Build](https://img.shields.io/github/actions/workflow/status/miklebel/radeon_timings/build.yml?branch=main&label=Build&style=flat-square)](https://github.com/miklebel/radeon_timings/actions/workflows/build.yml)

Tighter or looser memory timings for RDNA 4 graphics cards (RX 9060 and 9070 series) on Linux.

```
$ radeon_timings
card       Navi 44, samsung memory
clock      up to 2574 MHz
timings    -1
autostart  timings -1, clock 2574 MHz

 no.    tCL tRCDRD    tRP   tRAS    tRC   tRFC
  -3     35     34     34     64     98    270
  -2     37     34     34     68    102    270
  -1     39     36     36     71    107    285  <- now
   0     40     38     38     75    113    300  stock
   1     42     40     40     79    119    315
   2     44     42     42     82    124    330
   3     46     44     44     86    130    345
```

**0 is what your card starts with. Lower is tighter: faster and less stable. Higher is looser.** The timings are AMD's own, stored in your
card's BIOS. No reboot is needed to change them.

> **Wrong timings can hang the card and lose unsaved work.** The tool lets you choose any set, including ones your memory cannot take. On the
> test card -1 passed its tests and -3 crashed at once (2574 MHz). Go one step at a time. Nothing permanent is written: a reboot brings stock back.

## Quick start

1. **Install the package** for your distribution from [Releases](https://github.com/miklebel/radeon_timings/releases) ([details](#install)).
2. **Get AMD's module file**, once. This also starts everything, no reboot:
   ```sh
   sudo radeon_timings download
   ```
3. **Go one step tighter.** The screen blinks:
   ```sh
   sudo radeon_timings set -1
   ```
4. **Check it.** Run [memtest_vulkan](https://github.com/GpuZelenograd/memtest_vulkan) for at least 5 minutes, then play something.
5. **Keep it:**
   ```sh
   sudo radeon_timings autostart on
   ```

**Errors, artifacts or a crash?** `sudo radeon_timings reset`, or just reboot. If you overclock the memory, read
[this](#overclocked-memory-and-windows) first: at a high clock even 0 may be too tight.

## What it gives

RX 9060 XT 16 GB, Samsung memory, synthetic tests. Games were not measured.

| Timings | Memory clock | Random writes, G/s | Read, GB/s |
| --- | --- | --- | --- |
| 0 (stock) | 2518 MHz (stock) | 2.165 | 319.4 |
| -1 | 2518 MHz | 2.254 (+4 %) | 319.4 |
| -2 | 2518 MHz | 2.319 (+7 %) | 319.4 |
| -1 | 2574 MHz | 2.303 (+6 %) | 326.5 (+2 %) |

Sequential reads depend on the clock only.

## Install

Download the package from [Releases](https://github.com/miklebel/radeon_timings/releases) and install it:

| Distribution | Command |
| --- | --- |
| Arch, CachyOS, Manjaro | `sudo pacman -U radeon_timings-dkms-*.pkg.tar.zst` |
| Ubuntu, Debian, Mint | `sudo apt install ./radeon-timings-dkms_*_amd64.deb` |
| Fedora | `sudo dnf install ./radeon_timings-dkms-*.x86_64.rpm` |
| Others | install `dkms`, `python3`, `zstd`, then `sudo make install` in the source folder |

You also need the headers of your kernel, for example `linux-headers`, `linux-cachyos-headers`, `linux-headers-generic` or `kernel-devel`. Then
run `sudo radeon_timings download`.

DKMS builds the kernel module on your computer, now and after every kernel update.

- **Secure Boot:** the DKMS key has to be enrolled once, which takes a reboot. Ubuntu asks for it during installation.
- **`radeon_timings clock`** needs overdrive, for example `amdgpu.ppfeaturemask=0xffffffff` on the kernel command line. LACT can turn it on too.
- The kernel needs BTF type information (`CONFIG_DEBUG_INFO_BTF_MODULES`), which the distributions above have.
- Systems with a read-only root, such as Bazzite and SteamOS, are not supported.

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
radeon_timings                         # what is active and what there is; --all for every set and timing
sudo radeon_timings set -1             # choose timings
sudo radeon_timings clock 2574         # change the memory clock, the same setting as in LACT
sudo radeon_timings test --minutes 10  # speed, then memory verification; an error goes back to looser timings
sudo radeon_timings autostart on       # apply what is active now at every boot
sudo radeon_timings autostart off
sudo radeon_timings reset              # stock timings and the clock from before
```

`set`, `clock` and `reset` act now and last until a reboot. `autostart` acts at the next boots and changes nothing now.

The screen goes dark for about 0.3 s when timings change: a lit display keeps memory at its top clock, and the firmware does not load
timings there.

**Test before you turn autostart on.** A short benchmark shows speed, not stability. The easy way is
[memtest_vulkan](https://github.com/GpuZelenograd/memtest_vulkan). The built-in test needs ROCm and is not in the packages: in the source
folder run `make bench` (`GFX=gfx1201` for the RX 9070 series), then `sudo cli/radeon_timings test`.

**With LACT:** set the memory clock in LACT, not with `radeon_timings clock`. LACT applies its own settings again whenever the display goes off or
on, and if it has no memory clock of its own, it puts back the stock one. **After changing the clock in LACT, run `sudo radeon_timings set` again**,
even with the same number: until then memory stays at the clock it had when the timings were chosen, while every tool shows the new one.
`autostart` saves the clock only if it was changed with `radeon_timings clock`.

### If the card hangs

Reboot. The card itself always starts with its default timings.

Autostart does not repeat a bad run: if the computer went down without a clean shutdown, or the GPU was reset, autostart pauses until you
turn it on again. A power cut looks the same and pauses it too. One case gets through: the screen hangs without a GPU reset and you then
shut down with the power button. For that, add `systemd.mask=radeon_timings.service` to the kernel command line in the boot menu for one
boot, and run `sudo radeon_timings autostart off`.

## Overclocked memory, and Windows

**The same number gets riskier as the clock goes up.** Linux keeps the card on 0 whatever clock you choose. AMD's Windows driver does not: it
moves to looser timings as the clock rises, and its "Fast" switch means one step tighter than that. In our numbers:

| Memory clock, MHz | Windows, Default | Windows, Fast | Linux |
| --- | --- | --- | --- |
| up to 2574 | 0 | -1 | 0 |
| 2576-2704 | 1 | 0 | 0 |
| 2706-2832 | 2 | 1 | 0 |
| 2834-2960 | 3 | 2 | 0 |

(Samsung memory, 2518 MHz stock.) So an overclocked card on Linux already runs tighter timings than Windows would allow. If a high clock is
not stable, try 1 or 2: slower at the same clock, but it may let the clock hold. The tool tells you when your choice is tighter than Windows
ever uses at your clock. `radeon_timings --all` shows the clock each set was made for.

## How it knows what is active

Live timings cannot be read back from these cards, so the tool remembers its last choice. What the card starts with is worked out: AMD's
rule for the stock clock, which `amdgpu` knows. On the RX 9060 XT that was confirmed by speed. To check it on yours, compare a benchmark right
after boot with one after `sudo radeon_timings set 0`: both should give the same.

If you unload the module and load it again, it no longer knows what was chosen and shows 0, although the chosen timings stay in effect. Run
`reset` before unloading it. After a GPU reset the card is back on stock timings, and nothing is applied again by itself.

## Tested on

| Card | State |
| --- | --- |
| RX 9060 XT 16 GB, Samsung, kernel 7.3.7 | everything above |
| RX 9070 XT 16 GB, Samsung | switching timings, reported by [fpsflow](https://www.overclock.net/members/fpsflow.740920/) with an earlier version |

Not tested: Hynix memory, suspend and resume (the module is written to apply the timings again), several monitors.

The packages are built and installed automatically on Arch, Ubuntu 24.04 and 26.04, Debian 13 and Fedora, kernels 6.12 to 7.3. That shows that the
module compiles there. Nobody has run it on a card on those systems yet. [Reports](https://github.com/miklebel/radeon_timings/issues/new/choose) are
welcome, good and bad.

## For other software

Files in `/sys/bus/pci/devices/<card>/radeon_timings/`:

| File | Access | Content |
| --- | --- | --- |
| `sets` | everyone, read | a header line, then one line per set: the MHz it was made for and its timings in memory command clocks |
| `status` | everyone, read | `key=value` lines: `state`, `set`, `default`, `normal`, `fast`, `ceiling_mhz` and others |
| `select` | root, write | `default`, `normal`, `fast` or the MHz of a set. Writing the active one does nothing |

`state` is `default` (nothing chosen, or `default` written), `active`, `reset` (after a GPU reset), `lost` (during sleep) or `unknown` (a
switch failed half way). Writing `select` returns `EINVAL` for a set the BIOS lacks, `EBUSY` if memory did not leave its top clock, `ENOKEY`
if AMD's file is missing, `EIO` after a failure of the security processor.

Here a set is named by its MHz; the numbers exist only in the tool. `radeon_timings --json` prints everything, numbers included. How it works inside: [docs/how-it-works.md](docs/how-it-works.md).

## Remove

`sudo radeon_timings reset`, then remove the package, or run `sudo make uninstall` if you installed from source.

## Thanks

**[fpsflow](https://www.overclock.net/members/fpsflow.740920/)**:

- for the idea to download AMD's module file straight from AMD, so nobody needs a Windows installation;
- for testing on the RX 9070 XT;
- for the benchmarks that showed how tight stock timings are on overclocked memory under Linux.

## Support

radeon_timings is made on pure enthusiasm. If it is useful to you, you can **[buy me a coffee](https://www.buymeacoffee.com/miklebel)**.
On Windows, see [Adrenalift](https://github.com/miklebel/adrenalift).

---

Licence: GPL-2.0-only. Not affiliated with AMD.
