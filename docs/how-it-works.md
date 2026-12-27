# How it works

A set is named here by the memory clock AMD made it for, for example 2446. The command line tool numbers the same sets from the stock one: on a
card that starts with 2575, set 2446 is -1 and set 2704 is 1.

## Who writes the timings

Neither `amdgpu` nor the SMU firmware. AMD's signed "PowerPlay TA" runs on the card's security processor (PSP) and writes them to the
memory controllers. The kernel module loads it with amdgpu's own PSP functions and sends it two commands:

| Command | Input in the shared buffer | What it does |
| --- | --- | --- |
| 2 | clock at +0x10, controller mask at +0x14 | names the memory controllers, returns limits derived from the set for that clock |
| 1 | clock at +0x28 | writes the set for that clock |

The clock is half the effective one, times 100: 125900 for 2518 MHz. AMD's module picks the lowest set at or above it and does not check
that memory really runs there. So naming the clock of a set selects that set.

Windows gets Fast through command 0, which takes a step at +0x2C and goes that many sets down. It is not needed here.

## The switch

1. Command 2 for the wanted set. The limits it returns must match the BIOS table, otherwise nothing is applied.
2. Turn the lit outputs off through DRM. A lit display holds memory at its top clock.
3. SMU: hard minimum and maximum of the memory clock one level below the top, and wait until it is there.
4. Command 1.
5. SMU message 0x58 (`PreloadSwPstateForUclkOverDrive`): the firmware drops its cached copy of the set. At the top clock it refuses.
6. Limits back to normal, which loads the set, and outputs on.

A set stays through changes of the memory clock, idle included. A GPU reset or a reboot removes it.

## Where the sets come from

The card BIOS, read through the same ROM registers `amdgpu` uses: PSP directory at 0x20000, entry 0x147, ATOM `vram_info` 3.3, one table per
memory maker. The set the card starts with is computed, not read: the lowest one at or above the stock clock, which `amdgpu` keeps
unchanged when overdrive raises the limit.

## What is not possible

- **Reading the live timings.** The memory controller's timing registers return 0xFFFFFFFF to the host.
- **Changing a single timing.** The RDNA 4 build of AMD's module has no such command.

## Living beside amdgpu

`amdgpu` exports nothing for this. The module looks up seven of its functions by name and takes the layout of its private structures from the
BTF type information of your own `amdgpu` at build time (`kmod/gen_layout.py`). At start it checks several values and refuses to run if
anything does not match. SMU and PSP traffic goes through amdgpu's functions and locks. An `amdgpu` update needs a rebuild, which DKMS does.

A mainline version would need AMD to publish the module file in linux-firmware.
