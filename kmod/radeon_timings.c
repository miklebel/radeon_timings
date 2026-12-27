// SPDX-License-Identifier: GPL-2.0-only
/*
 * radeon_timings - choose the GDDR6 timing set of an RDNA 4 card.
 *
 * Runs beside an unmodified amdgpu. The timing sets are read from the card's own BIOS. A set is applied by AMD's signed
 * PowerPlay module on the PSP: it picks the lowest set at or above the clock it is told, so telling it the clock of a set
 * selects that set. SMU message 0x58 then makes the firmware reload it. All SMU and PSP traffic goes through amdgpu's own
 * functions and locks.
 *
 * Files in /sys/bus/pci/devices/<card>/radeon_timings/ :
 *   sets    (read)   every set the BIOS holds for the memory fitted to this card
 *   status  (read)   key=value lines
 *   select  (write)  default | normal | fast | <MHz of a set>
 * The card starts with the set for its stock memory clock. amdgpu never changes it, whatever the clock is raised to, and the
 * live timings cannot be read back, so until something is chosen here "status" names that set.
 *
 * The screen goes dark for a moment while a set is applied: a lit display keeps memory at its top clock, and the firmware
 * refuses to reload a set there.
 */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/pm_runtime.h>
#include <linux/rwsem.h>
#include <linux/suspend.h>
#include <crypto/sha2.h>
#include <drm/drm_atomic.h>
#include <drm/drm_crtc.h>
#include <drm/drm_device.h>
#include <drm/drm_modeset_lock.h>
#include "layout.h"

#ifdef HAVE_DRM_ATOMIC_COMMIT
#define drm_atomic_state drm_atomic_commit
#define drm_atomic_state_put drm_atomic_commit_put
#define drm_atomic_state_alloc drm_atomic_commit_alloc
#define drm_atomic_state_clear drm_atomic_commit_clear
#endif

#define TA_FW		"amdgpu/powerplay_ta.bin"
#define TA_SIZE		0x64bc
#define TA_NORMAL	1	/* set for the named clock */
#define TA_CAPS		2	/* names the memory controllers, returns limits derived from the set */
#define MSG_PRELOAD	0x58	/* PPSMC_MSG_PreloadSwPstateForUclkOverDrive */
#define CLK_UCLK	2
#define MAX_SETS	20
#define MAX_LEVELS	16

/* the names must stay as they are in amdgpu: kernel CFI hashes them */
struct amdgpu_device;
struct psp_context;
struct smu_context;
struct ta_context;
struct ta_mem_context;
enum smu_message_type { SMU_MSG_DUMMY };
enum amd_pp_sensors { AMDGPU_PP_SENSOR_DUMMY };

static int (*p_ta_init_buf)(struct psp_context *, struct ta_mem_context *);
static void (*p_ta_free_buf)(struct ta_mem_context *);
static int (*p_ta_load)(struct psp_context *, struct ta_context *);
static int (*p_ta_invoke)(struct psp_context *, uint32_t, struct ta_context *);
static int (*p_ta_unload)(struct psp_context *, struct ta_context *);
static int (*p_smu_send)(struct smu_context *, enum smu_message_type, uint32_t, uint32_t *);
static int (*p_sensor)(struct amdgpu_device *, enum amd_pp_sensors, void *, uint32_t *);

#define AT(type, base, off) (*(type *)((char *)(base) + (off)))

static const u8 ta_sha[SHA256_DIGEST_SIZE] = {
	0x4b, 0x1f, 0xd3, 0xa8, 0x58, 0xed, 0xba, 0xff, 0x2b, 0x3f, 0xfb, 0x90, 0xec, 0x41, 0x1e, 0x11,
	0xec, 0xd5, 0x68, 0xe7, 0x66, 0x39, 0xb8, 0x5d, 0x98, 0xf9, 0xe6, 0x2b, 0x9e, 0xeb, 0xd5, 0xfd };

struct card { u16 device; u8 umcs; const char *name; };
static const struct card cards[] = {
	{ 0x7590, 4, "Navi 44" },
	{ 0x7550, 8, "Navi 48" },
};

struct set { u16 mhz, cl, cwl, rcdrd, rcdwr, rp, ras, rc, wr, rfc, rfcpb, rrefd, rrds, rrdl, faw, wtrs, wtrl, ccdl, refi; };

static struct pci_dev *pdev;
static struct module *owner;
static const struct card *card;
static void *adev, *smu, *psp, *ta, *map;
static struct set sets[MAX_SETS];
static int n_sets, free_slot, default_set, want = -1;	/* indexes: the set the card starts with, the chosen one */
static u32 vendor, seen_resets;
static bool ta_ready, ta_dead, ta_buf;
static const char *state = "default";
static DEFINE_MUTEX(lock);

/* ---- card BIOS ---- */

static void rom_read(u32 off, void *buf, u32 len)
{
	void __iomem *mmio = AT(void __iomem *, adev, O_ADEV_RMMIO);
	u32 base = (&AT(u32 *, adev, O_ADEV_REG_OFFSET))[E_SMUIO_HWIP * (N_REG_OFFSET / E_MAX_HWIP)][0];
	u32 *p = buf, i, old;

	old = readl(mmio + (base + 0xe4) * 4);		/* ROM_INDEX, ROM_DATA: as amdgpu reads its own BIOS image */
	writel(off, mmio + (base + 0xe4) * 4);
	for (i = 0; i < len / 4; i++)
		p[i] = readl(mmio + (base + 0xe5) * 4);
	writel(old, mmio + (base + 0xe4) * 4);
}

static int read_sets(void)
{
	const u32 dir = 0x20000;
	u32 h[4], e[4], n, i, off = 0, size = 0, t = 0, count;
	u8 *b, *v;
	int r = -EINVAL;

	if (!(&AT(u32 *, adev, O_ADEV_REG_OFFSET))[E_SMUIO_HWIP * (N_REG_OFFSET / E_MAX_HWIP)] ||
	    AT(resource_size_t, adev, O_ADEV_RMMIO_SIZE) < 0x60000)
		return -ENXIO;
	rom_read(dir, h, sizeof(h));
	if (h[0] != 0x50535024)				/* "$PSP" */
		return -ENOENT;
	n = min(h[2], 128u);
	for (i = 0; i < n && !off; i++) {
		rom_read(dir + 16 + 16 * i, e, sizeof(e));
		if (e[0] == 0x147) {
			size = e[1];
			off = dir + e[2];
		}
	}
	if (!off || size < 0x400 || size > 0x10000 || off > 0x200000 - size)
		return -ENOENT;
	b = kvmalloc(size, GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	rom_read(off, b, size & ~3);
	v = b + 0x200;					/* atom vram_info 3.3 */
	size -= 0x200;
	if (memcmp(b + 0x10, "ATOM", 4) || v[2] != 3 || v[3] != 3 || v[4] > 8)
		goto out;
	for (i = 0; i < v[4]; i++) {			/* one record per memory maker */
		u8 *m = v + 0x2c + 0x44 * i;

		if (m[3] == vendor)
			t = m[4] | m[5] << 8;
	}
	if (!t || t + 0x18 > size)
		goto out;
	count = v[t + 4];
	if (!count || count > MAX_SETS || t + 0x18 + 0x40 * count > size)
		goto out;
	for (i = 0; i < count; i++) {
		u8 *s = v + t + 0x18 + 0x40 * i;
		u32 clk = (s[0] | s[1] << 8 | s[2] << 16) / 100;
		struct set x = {
			.mhz = clk, .cl = s[4], .cwl = s[5], .ras = s[6], .rc = s[7], .refi = s[8] | s[9] << 8,
			.rfc = s[10] | (s[0x37] & 1) << 8, .rfcpb = s[11], .rrefd = s[12], .rcdrd = s[13], .rcdwr = s[14],
			.rp = s[15], .rrds = s[16], .rrdl = s[17], .wr = s[18], .wtrs = s[19], .wtrl = s[20],
			.faw = s[21], .ccdl = s[23] };

		if (clk < 100 || clk > 4000 || !x.cl || !x.ras || (i && clk <= sets[i - 1].mhz))
			goto out;
		sets[i] = x;
	}
	n_sets = count;
	r = 0;
out:
	kvfree(b);
	return r;
}

/* ---- SMU ---- */

static int smu_msg(int msg, u32 param, u32 *res)
{
	u32 dummy;

	return p_smu_send(smu, (enum smu_message_type)msg, param, res ?: &dummy);
}

static int smu_preload(void)
{
	void **slot = &AT(void *, smu, O_SMU_MSG_MAP), *orig = *slot;
	int r;

	/* our copy differs only in an entry this chip leaves unmapped, so other senders see no change */
	WRITE_ONCE(*slot, map);
	r = smu_msg(free_slot, 0, NULL);
	WRITE_ONCE(*slot, orig);
	return r;
}

static int levels(u32 *l)
{
	u32 n, i;
	int r = smu_msg(E_SMU_MSG_GetDpmFreqByIndex, CLK_UCLK << 16 | 0xff, &n);

	n &= 0x7fffffff;
	if (r)
		return r;
	if (n < 3 || n > MAX_LEVELS)
		return -EPROTO;
	for (i = 0; i < n; i++) {
		r = smu_msg(E_SMU_MSG_GetDpmFreqByIndex, CLK_UCLK << 16 | i, &l[i]);
		l[i] &= 0x7fffffff;
		if (r)
			return r;
		if (!l[i] || l[i] > 2000 || (i && l[i] <= l[i - 1]))
			return -EPROTO;
	}
	return n;
}

static int uclk(void)
{
	u32 v = 0, size = sizeof(v);
	int r = p_sensor(adev, (enum amd_pp_sensors)E_AMDGPU_PP_SENSOR_GFX_MCLK, &v, &size);

	return r ?: v / 100;
}

static int set_min(u32 mhz) { return smu_msg(E_SMU_MSG_SetHardMinByFreq, CLK_UCLK << 16 | mhz, NULL); }
static int set_max(u32 mhz) { return smu_msg(E_SMU_MSG_SetHardMaxByFreq, CLK_UCLK << 16 | mhz, NULL); }

/* The firmware rounds clocks down: a limit of 1259 MHz is reported as 1258. Timing sets are named by twice the clock. */
static u32 effective(u32 level) { return 2 * (level + 1); }

/* index of the set AMD calls Normal at this clock */
static int normal_set(u32 mhz)
{
	int i;

	for (i = 0; i < n_sets - 1 && sets[i].mhz < mhz; i++)
		;
	return i;
}

/* amdgpu keeps the levels it found at start; overdrive does not change them */
static u32 stock_level(void)
{
	void *dpm = AT(void *, smu, O_SMU_DPM_CONTEXT);
	u32 n = dpm ? AT(u32, dpm, O_DPM_UCLK_COUNT) : 0;

	return n && n <= MAX_LEVELS ? AT(u32, dpm, O_DPM_UCLK_LEVELS + (n - 1) * SZ_DPM_LEVEL + O_DPM_LEVEL_VALUE) : 0;
}

/* ---- AMD's module ---- */

static int ta_start(void)
{
	const struct firmware *fw;
	u8 sha[SHA256_DIGEST_SIZE];
	int r;

	if (ta_dead)
		return -EIO;
	if (ta_ready)
		return 0;
	r = firmware_request_nowarn(&fw, TA_FW, &pdev->dev);
	if (r)
		return -ENOKEY;
	sha256(fw->data, fw->size, sha);
	if (fw->size != TA_SIZE || memcmp(sha, ta_sha, sizeof(sha))) {
		pr_err("radeon_timings: %s is not the module version this driver knows\n", TA_FW);
		r = -EKEYREJECTED;
		goto out;
	}
	if (!ta_buf) {
		AT(u32, ta, O_TA_BUF_SIZE) = 0x4000;
		r = p_ta_init_buf(psp, &AT(struct ta_mem_context, ta, O_TA_MEM));
		if (r)
			goto out;
		ta_buf = true;
	}
	memset(AT(void *, ta, O_TA_BUF), 0, 0x4000);
	AT(u32, ta, O_TA_LOAD_TYPE) = E_GFX_CMD_ID_LOAD_TA;
	AT(u32, ta, O_TA_BIN_SIZE) = fw->size;
	AT(const u8 *, ta, O_TA_BIN) = fw->data;
	r = p_ta_load(psp, ta);
	AT(const u8 *, ta, O_TA_BIN) = NULL;
	if (r || AT(u32, ta, O_TA_RESP)) {		/* psp_ta_load returns 0 even when the PSP refuses */
		pr_err("radeon_timings: the PSP refused AMD's module: %d, 0x%x\n", r, AT(u32, ta, O_TA_RESP));
		ta_dead = true;
		r = r ?: -EACCES;
	} else {
		AT(bool, ta, O_TA_INIT) = true;
		ta_ready = true;
	}
out:
	release_firmware(fw);
	return r;
}

static void ta_stop(void)
{
	if (!ta_ready || ta_dead)
		return;
	if (p_ta_unload(psp, ta) || AT(u32, ta, O_TA_RESP))
		ta_dead = true;
	AT(bool, ta, O_TA_INIT) = false;
	ta_ready = false;
}

static int ta_cmd(u32 cmd, int off1, u32 v1, int off2, u32 v2)
{
	u32 *b = AT(void *, ta, O_TA_BUF);
	int r;

	memset(b, 0, 0x100);
	b[0] = cmd;
	b[off1 / 4] = v1;
	if (off2)
		b[off2 / 4] = v2;
	mb();
	r = p_ta_invoke(psp, cmd, ta);
	mb();
	if (r || AT(u32, ta, O_TA_RESP)) {
		pr_err("radeon_timings: command %u failed: %d, 0x%x\n", cmd, r, AT(u32, ta, O_TA_RESP));
		ta_dead = true;				/* never keep talking to a session that failed */
		return r ?: -EIO;
	}
	return b[1] == (cmd | 0x80000000) && !b[2] ? 0 : -EPROTO;
}

/* Names the controllers and checks that AMD's module sees the set we mean: its limits are fifths of the timings. */
static int ta_check(const struct set *s, u32 key)
{
	s32 *b = AT(void *, ta, O_TA_BUF);
	u32 mask = 0, i;
	int r;

	for (i = 0; i < card->umcs; i++)
		mask |= 1 << 2 * i;
	r = ta_cmd(TA_CAPS, 0x10, key, 0x14, mask);
	if (r)
		return r;
	if (b[0x64 / 4] == -(s->ras / 5) && b[0x68 / 4] == -(s->rp / 5) && b[0x6c / 4] == -(s->rfc / 5) &&
	    b[0x70 / 4] == -(s->rfcpb / 5))
		return 0;
	pr_err("radeon_timings: AMD's module sees another set than the BIOS table at %u MHz, not applying\n", s->mhz);
	return -EBADMSG;
}

/* ---- display ---- */

/* Switches the given outputs off or on the way DPMS does; mode, planes and everything else stay as they are. */
static int set_active(struct drm_device *ddev, struct drm_modeset_acquire_ctx *ctx, u32 crtcs, bool on)
{
	struct drm_atomic_state *s = drm_atomic_state_alloc(ddev);
	struct drm_crtc_state *cs;
	struct drm_crtc *crtc;
	int r;

	if (!s)
		return -ENOMEM;
	s->acquire_ctx = ctx;
retry:
	r = 0;
	drm_for_each_crtc(crtc, ddev) {
		if (!(crtcs & drm_crtc_mask(crtc)))
			continue;
		cs = drm_atomic_get_crtc_state(s, crtc);
		r = PTR_ERR_OR_ZERO(cs);
		if (r)
			break;
		cs->active = on && cs->enable;
	}
	if (!r)
		r = drm_atomic_commit(s);
	if (r == -EDEADLK) {
		drm_atomic_state_clear(s);
		drm_modeset_backoff(ctx);
		goto retry;
	}
	drm_atomic_state_put(s);
	return r;
}

/* Turns every lit output off and keeps the modeset locks, so desktops simply wait. */
static int blank(struct drm_device *ddev, struct drm_modeset_acquire_ctx *ctx, u32 *crtcs)
{
	struct drm_crtc *crtc;
	int r;

	*crtcs = 0;
	drm_modeset_acquire_init(ctx, 0);
	while ((r = drm_modeset_lock_all_ctx(ddev, ctx)) == -EDEADLK)
		drm_modeset_backoff(ctx);
	if (r)
		return r;
	drm_for_each_crtc(crtc, ddev)
		if (crtc->state && crtc->state->active)
			*crtcs |= drm_crtc_mask(crtc);
	return *crtcs ? set_active(ddev, ctx, *crtcs, false) : 0;
}

static void unblank(struct drm_device *ddev, struct drm_modeset_acquire_ctx *ctx, u32 crtcs)
{
	int r = crtcs ? set_active(ddev, ctx, crtcs, true) : 0;

	if (r)
		pr_err("radeon_timings: the display could not be switched back on: %d\n", r);
	drm_modeset_drop_locks(ctx);
	drm_modeset_acquire_fini(ctx);
}

/* ---- the switch ---- */

static int switch_set(int idx, const u32 *l, int n)
{
	u32 key = sets[idx].mhz / 2 * 100, hold = l[n - 2] + 1, top = l[n - 1] + 1;
	int r, i, c = 0;

	r = ta_start();
	if (r)
		return r;
	r = ta_check(&sets[idx], key);
	if (r)
		return r;
	r = set_min(hold - 1) ?: set_max(hold);
	for (i = 0; !r && i < 40; i++) {		/* the firmware must leave the top level first */
		msleep(25);
		c = uclk();
		if (c < 0 || c <= hold)
			break;
	}
	if (!r)
		r = c < 0 ? c : c > hold ? -EBUSY : 0;
	if (!r) {
		state = "unknown";
		r = ta_cmd(TA_NORMAL, 0x28, key, 0, 0) ?: smu_preload();
	}
	/* on every path: back to the top level, which loads the set, then let the clock move freely */
	i = set_max(top) ?: set_min(top);
	msleep(50);
	i = set_min(l[0] + 1) ?: i;
	return r ?: i;
}

enum { PICK_NORMAL = -1, PICK_FAST = -2, PICK_DEFAULT = -3 };

/* idx: index of a set or one of the above */
static int apply(int idx)
{
	struct rw_semaphore *sem = &AT(struct rw_semaphore, AT(void *, adev, O_ADEV_RESET_DOMAIN), O_RESET_SEM);
	struct drm_device *ddev = &AT(struct drm_device, adev, O_ADEV_DDEV);
	struct drm_modeset_acquire_ctx ctx;
	u32 l[MAX_LEVELS], crtcs;
	bool def = idx == PICK_DEFAULT;
	int r, n;

	/* a reset puts the card back on its default set by itself */
	if (def && (!strcmp(state, "default") || !strcmp(state, "reset"))) {
		state = "default";
		return 0;
	}
	r = pm_runtime_resume_and_get(&pdev->dev);
	if (r)
		return r;
	n = levels(l);
	if (n < 0) {
		r = n;
		goto put;
	}
	if (def)
		idx = default_set;
	else if (idx < 0)
		idx = max(normal_set(effective(l[n - 1])) - (idx == PICK_FAST), 0);
	if (idx == want && !strcmp(state, "active"))	/* no need to blank the screen */
		goto put;
	r = blank(ddev, &ctx, &crtcs);
	if (r) {
		;
	} else if (!down_read_trylock(sem)) {
		r = -EBUSY;
	} else {
		r = AT(atomic_t, AT(void *, adev, O_ADEV_RESET_DOMAIN), O_RESET_ACTIVE).counter ||
		    AT(bool, adev, O_ADEV_NO_HW) ? -EBUSY : switch_set(idx, l, n);
		up_read(sem);
	}
	unblank(ddev, &ctx, crtcs);
	if (!r) {
		want = def ? -1 : idx;
		state = def ? "default" : "active";
		pr_info("radeon_timings: set %u applied, memory clock up to %u MHz\n", sets[idx].mhz, effective(l[n - 1]));
	}
put:
	pm_runtime_put_autosuspend(&pdev->dev);
	return r;
}

/*
 * A GPU reset wipes the timings and the PSP session. The set is not applied again: a reset may well be the work of timings
 * the memory could not take, so the card stays on AMD's defaults until somebody chooses.
 */
static void notice_reset(void)
{
	u32 n = atomic_read(&AT(atomic_t, adev, O_ADEV_RESET_COUNTER));

	if (n == seen_resets)
		return;
	seen_resets = n;
	ta_ready = ta_dead = false;
	AT(bool, ta, O_TA_INIT) = false;
	if (want >= 0)
		pr_warn("radeon_timings: the GPU was reset while set %u was active; it is back on set %u\n", sets[want].mhz,
			sets[default_set].mhz);
	want = -1;
	if (strcmp(state, "default"))
		state = "reset";
}

static int pm_event(struct notifier_block *nb, unsigned long ev, void *data)
{
	int r;

	if (ev == PM_SUSPEND_PREPARE || ev == PM_HIBERNATION_PREPARE) {
		mutex_lock(&lock);
		notice_reset();
		ta_stop();
		if (want >= 0)
			state = "lost";
		mutex_unlock(&lock);
	} else if (ev == PM_POST_SUSPEND || ev == PM_POST_HIBERNATION) {
		mutex_lock(&lock);
		notice_reset();
		if (want >= 0) {
			state = "lost";
			r = apply(want);
			pr_info("radeon_timings: reapplied after sleep: %d\n", r);
			if (r)
				want = -1;
		}
		mutex_unlock(&lock);
	}
	return NOTIFY_DONE;
}
static struct notifier_block pm_nb = { .notifier_call = pm_event };

/* ---- sysfs ---- */

static ssize_t sets_show(struct device *d, struct device_attribute *a, char *buf)
{
	int i, n = sysfs_emit(buf, "MHz tCL tCWL tRCDRD tRCDWR tRP tRAS tRC tWR tRFC tRFCpb tRREFD tRRDS tRRDL tFAW tWTRS tWTRL tCCDL tREFI\n");

	for (i = 0; i < n_sets; i++) {
		const struct set *s = &sets[i];

		n += sysfs_emit_at(buf, n, "%u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", s->mhz, s->cl, s->cwl,
				   s->rcdrd, s->rcdwr, s->rp, s->ras, s->rc, s->wr, s->rfc, s->rfcpb, s->rrefd, s->rrds,
				   s->rrdl, s->faw, s->wtrs, s->wtrl, s->ccdl, s->refi);
	}
	return n;
}
static DEVICE_ATTR_RO(sets);

static ssize_t status_show(struct device *d, struct device_attribute *a, char *buf)
{
	const char *maker = vendor == 1 ? "samsung" : vendor == 6 ? "hynix" : vendor == 15 ? "micron" : "unknown";
	u32 l[MAX_LEVELS];
	int n, i, len = 0;

	mutex_lock(&lock);
	notice_reset();
	len += sysfs_emit_at(buf, len, "card=%s\nmemory=%s\nstate=%s\nset=%u\ndefault=%u\n", card->name, maker, state,
			     strcmp(state, "unknown") ? sets[want >= 0 ? want : default_set].mhz : 0, sets[default_set].mhz);
	n = pm_runtime_resume_and_get(&pdev->dev);
	if (!n) {
		n = levels(l);
		if (n > 0) {
			i = normal_set(effective(l[n - 1]));
			len += sysfs_emit_at(buf, len, "ceiling_mhz=%u\nnormal=%u\nfast=%u\n", effective(l[n - 1]),
					     sets[i].mhz, sets[max(i - 1, 0)].mhz);
		}
		pm_runtime_put_autosuspend(&pdev->dev);
	}
	len += sysfs_emit_at(buf, len, "module=%s\n", ta_dead ? "failed" : ta_ready ? "loaded" : "not loaded");
	mutex_unlock(&lock);
	return len;
}
static DEVICE_ATTR_RO(status);

static ssize_t select_store(struct device *d, struct device_attribute *a, const char *buf, size_t len)
{
	unsigned int mhz;
	int i, r = -EINVAL;

	mutex_lock(&lock);
	notice_reset();
	if (sysfs_streq(buf, "default"))
		r = apply(PICK_DEFAULT);
	else if (sysfs_streq(buf, "normal"))
		r = apply(PICK_NORMAL);
	else if (sysfs_streq(buf, "fast"))
		r = apply(PICK_FAST);
	else if (!kstrtouint(buf, 10, &mhz))
		for (i = 0; i < n_sets; i++)
			if (sets[i].mhz == mhz)
				r = apply(i);
	mutex_unlock(&lock);
	return r ?: len;
}
static DEVICE_ATTR_WO(select);

static struct attribute *attrs[] = { &dev_attr_sets.attr, &dev_attr_status.attr, &dev_attr_select.attr, NULL };
static const struct attribute_group group = { .name = "radeon_timings", .attrs = attrs };

/* ---- start and stop ---- */

static int find_symbols(void)
{
	struct kprobe kp = { .symbol_name = "kallsyms_lookup_name" };
	unsigned long (*look)(const char *);
	int r = register_kprobe(&kp);

	if (r)
		return r;
	look = (void *)kp.addr;
	unregister_kprobe(&kp);
	p_ta_init_buf = (void *)look("psp_ta_init_shared_buf");
	p_ta_free_buf = (void *)look("psp_ta_free_shared_buf");
	p_ta_load = (void *)look("psp_ta_load");
	p_ta_invoke = (void *)look("psp_ta_invoke");
	p_ta_unload = (void *)look("psp_ta_unload");
	p_smu_send = (void *)look("smu_cmn_send_smc_msg_with_param");
	p_sensor = (void *)look("amdgpu_dpm_read_sensor");
	return p_ta_init_buf && p_ta_free_buf && p_ta_load && p_ta_invoke && p_ta_unload && p_smu_send && p_sensor ? 0 : -ENOENT;
}

static int msg_id(const void *m, int i)
{
	return AT(int, m, i * SZ_MSG_MAPPING + O_MAP_VALID) ? AT(int, m, i * SZ_MSG_MAPPING + O_MAP_TO) : -1;
}

static int __init gt_init(void)
{
	void *m;
	int i, r = find_symbols();

	if (r)
		return r;
	for (i = 0; i < ARRAY_SIZE(cards) && !pdev; i++) {
		pdev = pci_get_device(PCI_VENDOR_ID_ATI, cards[i].device, NULL);
		card = &cards[i];
	}
	if (!pdev)
		return -ENODEV;
	r = -ENODEV;
	if (!pdev->dev.driver || strcmp(pdev->dev.driver->name, "amdgpu") || !pci_get_drvdata(pdev))
		goto put;
	owner = pdev->dev.driver->owner;
	if (!try_module_get(owner))
		goto put;
	adev = (char *)pci_get_drvdata(pdev) - O_ADEV_DDEV;
	psp = &AT(char, adev, O_ADEV_PSP);
	r = -ENXIO;
	/* every one of these fails if the layout does not belong to the running amdgpu */
	if (AT(void *, adev, O_ADEV_PDEV) != pdev || AT(void *, psp, O_PSP_ADEV) != adev)
		goto layout;
	smu = AT(void *, adev, O_ADEV_SMU);
	if (!smu || AT(void *, smu, O_SMU_ADEV) != adev || !AT(void *, adev, O_ADEV_RESET_DOMAIN))
		goto layout;
	m = AT(void *, smu, O_SMU_MSG_MAP);
	if (!m || msg_id(m, E_SMU_MSG_SetHardMinByFreq) != 0x1b || msg_id(m, E_SMU_MSG_SetHardMaxByFreq) != 0x1c)
		goto layout;
	vendor = AT(u32, adev, O_ADEV_VRAM_VENDOR);
	seen_resets = atomic_read(&AT(atomic_t, adev, O_ADEV_RESET_COUNTER));
	r = read_sets();
	if (r) {
		pr_err("radeon_timings: no usable timing table in the card BIOS (memory maker %u): %d\n", vendor, r);
		goto mod;
	}
	if (!stock_level() || stock_level() > 2000) {
		r = -ENXIO;
		goto layout;
	}
	default_set = normal_set(effective(stock_level()));
	r = -ENOMEM;
	map = kmemdup(m, SZ_MSG_MAPPING * E_SMU_MSG_MAX_COUNT, GFP_KERNEL);
	ta = kzalloc(SZ_TA_CONTEXT, GFP_KERNEL);
	if (!map || !ta)
		goto mem;
	for (i = 1; i < E_SMU_MSG_MAX_COUNT && !free_slot; i++)
		if (msg_id(m, i) < 0)
			free_slot = i;
	r = -ENOSPC;
	if (!free_slot)
		goto mem;
	AT(int, map, free_slot * SZ_MSG_MAPPING + O_MAP_VALID) = 1;
	AT(int, map, free_slot * SZ_MSG_MAPPING + O_MAP_TO) = MSG_PRELOAD;
	AT(int, map, free_slot * SZ_MSG_MAPPING + O_MAP_FLAGS) = 0;
	r = sysfs_create_group(&pdev->dev.kobj, &group);
	if (r)
		goto mem;
	register_pm_notifier(&pm_nb);
	pr_info("radeon_timings: %s, %d timing sets in the card BIOS, started with set %u\n", card->name, n_sets,
		sets[default_set].mhz);
	return 0;
layout:
	pr_err("radeon_timings: amdgpu does not match this build, refusing to start\n");
	goto mod;
mem:
	kfree(ta);
	kfree(map);
mod:
	module_put(owner);
put:
	pci_dev_put(pdev);
	return r;
}

static void __exit gt_exit(void)
{
	sysfs_remove_group(&pdev->dev.kobj, &group);
	unregister_pm_notifier(&pm_nb);
	notice_reset();
	ta_stop();
	if (ta_buf && !ta_dead)
		p_ta_free_buf(&AT(struct ta_mem_context, ta, O_TA_MEM));	/* otherwise leak it: the PSP may still use it */
	kfree(ta);
	kfree(map);
	module_put(owner);
	pci_dev_put(pdev);
}
module_init(gt_init);
module_exit(gt_exit);
MODULE_DESCRIPTION("GDDR6 timing set selection for RDNA 4");
MODULE_VERSION("0.2.0");
MODULE_LICENSE("GPL");
MODULE_SOFTDEP("pre: amdgpu");
MODULE_FIRMWARE(TA_FW);
