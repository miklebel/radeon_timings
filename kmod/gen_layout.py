#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""gen_layout.py <kernel version> <kernel build dir> <output header>

amdgpu's private structures are not part of the kernel headers package. Their exact layout is described by the BTF type
information of the amdgpu module itself, so the few offsets this module needs are taken from there. Standard library only."""
import os, struct, subprocess, sys

# macro, struct, member path (names in different kernels are separated by '|')
FIELDS = [
    ('ADEV_DDEV', 'amdgpu_device', 'ddev'), ('ADEV_PDEV', 'amdgpu_device', 'pdev'), ('ADEV_PSP', 'amdgpu_device', 'psp'),
    ('ADEV_SMU', 'amdgpu_device', 'powerplay.pp_handle'), ('ADEV_RESET_DOMAIN', 'amdgpu_device', 'reset_domain'),
    ('ADEV_RESET_COUNTER', 'amdgpu_device', 'gpu_reset_counter'), ('ADEV_NO_HW', 'amdgpu_device', 'no_hw_access'),
    ('ADEV_VRAM_VENDOR', 'amdgpu_device', 'gmc.vram_vendor'), ('ADEV_RMMIO', 'amdgpu_device', 'rmmio'),
    ('ADEV_RMMIO_SIZE', 'amdgpu_device', 'rmmio_size'), ('ADEV_REG_OFFSET', 'amdgpu_device', 'reg_offset'),
    ('RESET_SEM', 'amdgpu_reset_domain', 'sem'), ('RESET_ACTIVE', 'amdgpu_reset_domain', 'in_gpu_reset'),
    ('PSP_ADEV', 'psp_context', 'adev'), ('SMU_ADEV', 'smu_context', 'adev'),
    ('SMU_MSG_MAP', 'smu_context', 'msg_ctl.message_map|message_map'),
    ('SMU_DPM_CONTEXT', 'smu_context', 'smu_dpm.dpm_context'),
    ('DPM_UCLK_COUNT', 'smu_14_0_dpm_context', 'dpm_tables.uclk_table.count'),
    ('DPM_UCLK_LEVELS', 'smu_14_0_dpm_context', 'dpm_tables.uclk_table.dpm_levels'),
    ('DPM_LEVEL_VALUE', 'smu_dpm_clk_level|smu_14_0_dpm_clk_level', 'value'),
    ('MAP_VALID', 'cmn2asic_msg_mapping', 'valid_mapping'), ('MAP_TO', 'cmn2asic_msg_mapping', 'map_to'),
    ('MAP_FLAGS', 'cmn2asic_msg_mapping', 'flags'),
    ('TA_SESSION', 'ta_context', 'session_id'), ('TA_RESP', 'ta_context', 'resp_status'),
    ('TA_INIT', 'ta_context', 'initialized'), ('TA_MEM', 'ta_context', 'mem_context'),
    ('TA_BUF', 'ta_context', 'mem_context.shared_buf'), ('TA_BUF_SIZE', 'ta_context', 'mem_context.shared_mem_size'),
    ('TA_BIN_SIZE', 'ta_context', 'bin_desc.size_bytes'), ('TA_BIN', 'ta_context', 'bin_desc.start_addr'),
    ('TA_LOAD_TYPE', 'ta_context', 'ta_load_type'),
]
SIZES = [('TA_CONTEXT', 'ta_context'), ('DPM_LEVEL', 'smu_dpm_clk_level|smu_14_0_dpm_clk_level'), ('MSG_MAPPING', 'cmn2asic_msg_mapping')]
ENUMS = ['SMU_MSG_SetHardMinByFreq', 'SMU_MSG_SetHardMaxByFreq', 'SMU_MSG_GetDpmFreqByIndex', 'SMU_MSG_MAX_COUNT',
         'SMUIO_HWIP', 'MAX_HWIP', 'AMDGPU_PP_SENSOR_GFX_MCLK', 'GFX_CMD_ID_LOAD_TA']


def elf_btf(d):
    if d[:4] != b'\x7fELF': return d                                   # /sys/kernel/btf files are raw BTF
    off, (sz, n, si) = struct.unpack_from('<Q', d, 0x28)[0], struct.unpack_from('<3H', d, 0x3a)
    sh = [struct.unpack_from('<IIQQQQ', d, off + i * sz) for i in range(n)]
    for name, _, _, _, o, s in sh:
        p = sh[si][4] + name
        if d[p:d.index(b'\0', p)] == b'.BTF': return d[o:o + s]
    sys.exit('gen_layout: no BTF section (the kernel needs CONFIG_DEBUG_INFO_BTF and CONFIG_DEBUG_INFO_BTF_MODULES)')


class Btf:
    def __init__(self, d, base=None):
        magic, _, _, hl, to, tl, so, sl = struct.unpack_from('<HBBIIIII', d)
        if magic != 0xeb9f: sys.exit('gen_layout: bad BTF data')
        self.s, self.s0 = d[hl + so:hl + so + sl], base.s0 + len(base.s) if base else 0
        self.base, self.first = base, base.first + len(base.t) if base else 1
        self.t, p, end = [], hl + to, hl + to + tl
        extra = {1: lambda v: 4, 3: lambda v: 12, 4: lambda v: 12 * v, 5: lambda v: 12 * v, 6: lambda v: 8 * v,
                 13: lambda v: 8 * v, 14: lambda v: 4, 15: lambda v: 12 * v, 17: lambda v: 4, 19: lambda v: 12 * v}
        while p < end:
            name, info, size = struct.unpack_from('<3I', d, p); kind, v = info >> 24 & 31, info & 0xffff
            n = extra.get(kind, lambda v: 0)(v)
            self.t.append((name, kind, info >> 31, v, size, d[p + 12:p + 12 + n])); p += 12 + n

    def str(self, o):
        if o < self.s0: return self.base.str(o)
        o -= self.s0; return self.s[o:self.s.index(b'\0', o)].decode()

    def type(self, i): return self.base.type(i) if i < self.first else self.t[i - self.first]

    def all(self):
        if self.base: yield from self.base.all()
        yield from self.t

    def strip(self, t):
        while t[1] in (8, 9, 10, 11, 18): t = self.type(t[4])           # typedef, volatile, const, restrict, type tag
        return t

    def find(self, name):
        for n in name.split('|'):
            c = [t for t in self.all() if t[1] in (4, 5) and t[0] and self.str(t[0]) == n]
            if c: break
        if not c: sys.exit(f'gen_layout: struct {name} not found')
        if len({t[4] for t in c}) > 1: sys.exit(f'gen_layout: struct {name} has conflicting definitions')
        return c[-1]

    def member(self, t, name):
        """-> (byte offset, type) of a direct or anonymous-nested member"""
        for i in range(t[3]):
            n, ty, o = struct.unpack_from('<3I', t[5], 12 * i); o = (o & 0xffffff if t[2] else o) // 8
            if n and self.str(n) == name: return o, self.strip(self.type(ty))
            if not n:
                r = self.member(self.strip(self.type(ty)), name)
                if r: return o + r[0], r[1]

    def offset(self, name, paths):
        for path in paths.split('|'):
            t, off = self.find(name), 0
            for part in path.split('.'):
                r = self.member(t, part) if t[1] in (4, 5) else None
                if not r: break
                off, t = off + r[0], r[1]
            else: return off, t
        sys.exit(f'gen_layout: {name}.{paths} not found; this kernel is not supported')


def run(tool, d):
    if tool == 'zstd':
        try: from compression import zstd; return zstd.decompress(d)    # Python 3.14
        except ImportError: pass
    r = subprocess.run([tool, '-dc'], input=d, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if not r.stdout: sys.exit(f"gen_layout: {tool} failed: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout


def unpack(d):
    for magic, tool in ((b'\x28\xb5\x2f\xfd', 'zstd'), (b'\xfd7zXZ', 'xz'), (b'\x1f\x8b', 'gzip'), (b'\x02\x21\x4c\x18', 'lz4')):
        if d.startswith(magic): return run(tool, d if tool == 'gzip' else d[:-4])   # all but gzip have the unpacked size appended
    return d


def kernel_btf(kver, build):
    """BTF of the kernel itself: from vmlinux, or out of the installed boot image when the headers package has no vmlinux"""
    for p in (f'{build}/vmlinux', f'/usr/lib/debug/boot/vmlinux-{kver}'):
        if os.path.exists(p): return Btf(elf_btf(open(p, 'rb').read()))
    for p in (f'/boot/vmlinuz-{kver}', f'/usr/lib/modules/{kver}/vmlinuz', f'/lib/modules/{kver}/vmlinuz'):
        if not os.path.exists(p): continue
        d = open(p, 'rb').read()
        if d[0x202:0x206] != b'HdrS': continue                         # x86 boot protocol
        off, size = struct.unpack_from('<II', d, 0x248); start = ((d[0x1f1] or 4) + 1) * 512 + off
        v = unpack(d[start:start + size])
        if v[:4] == b'\x7fELF': return Btf(elf_btf(v))
    sys.exit(f'gen_layout: no type information for kernel {kver}: neither {build}/vmlinux nor a readable boot image')


def load(kver, build):
    live = '/sys/kernel/btf/'
    if kver == os.uname().release and os.path.exists(live + 'amdgpu'):
        return Btf(open(live + 'amdgpu', 'rb').read(), Btf(open(live + 'vmlinux', 'rb').read()))
    base = kernel_btf(kver, build)
    for root in (f'/usr/lib/modules/{kver}', f'/lib/modules/{kver}'):
        for sub in ('updates', 'extramodules', 'kernel/drivers/gpu/drm/amd/amdgpu'):
            for ext, cmd in (('', None), ('.zst', 'zstd'), ('.xz', 'xz'), ('.gz', 'gzip')):
                p = f'{root}/{sub}/amdgpu.ko{ext}'
                if os.path.exists(p):
                    d = open(p, 'rb').read(); d = run(cmd, d) if cmd else d
                    return Btf(elf_btf(d), base)
    return base                                                        # amdgpu built into the kernel


def main():
    kver, build, out = sys.argv[1:4]
    b = load(kver, build)
    L = [f'/* generated by gen_layout.py from the BTF of amdgpu, kernel {kver} */']
    for m, s, p in FIELDS: L.append(f'#define O_{m} {b.offset(s, p)[0]:#x}')
    for m, s in SIZES: L.append(f'#define SZ_{m} {b.find(s)[4]:#x}')
    ev = {}
    for t in b.all():
        if t[1] == 6:
            for i in range(t[3]):
                n, v = struct.unpack_from('<Ii', t[5], 8 * i); ev.setdefault(b.str(n), set()).add(v)
    for e in ENUMS:
        if len(ev.get(e, ())) != 1: sys.exit(f'gen_layout: enum value {e} missing or ambiguous')
        L.append(f'#define E_{e} {ev[e].pop()}')
    t = b.offset('amdgpu_device', 'reg_offset')[1]; n = 1               # dimensions may be flattened: count all pointers
    while t[1] == 3: n *= struct.unpack('<3I', t[5])[2]; t = b.strip(b.type(struct.unpack('<3I', t[5])[0]))
    L.append(f'#define N_REG_OFFSET {n}')
    new = '\n'.join(L) + '\n'
    if not os.path.exists(out) or open(out).read() != new: open(out, 'w').write(new)


main()
