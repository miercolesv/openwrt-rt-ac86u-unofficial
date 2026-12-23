/* The driver's own source against a model of the CPU's PLL and the power controller, with the
 * register values read on the router and the meaning Broadcom's BPCM.h gives them. It stops with
 * CRASH where the chip could hang: PLL reset or powered through software, multiplier or divider
 * written or the lock missing while the CPU runs from the PLL, more than one step at once, any
 * other register written, anything outside stop_machine(). */
#define asm /* the counting loop is left out */
#define volatile(...)
#define cntvct(n) (sim_ticks = (n) * 200ull * 50 / sim_mhz())
#define preempt_enable() cntvct(rounds)
#define preempt_disable() cntvct(rounds)
#include "bcm4908_cpuclock.c"
#undef volatile
#undef asm
bool sim_stopped; u64 sim_ticks;
static const u32 start[16] = { 0x20009, 0x10000, 0xdeaddead, 0xdeaddead, 0x20000014, 0xa6000000, 1, 0x48, 1, 0x3200, 0, 0x70002, 0x1ff0003, 0x1ff01ff, 0xdeaddead, 0x80000a5a };
static u32 r[16], box[4], reply[4]; static unsigned eff, relock, pending, writes;
static unsigned no_bypass, no_override, max, failwr;	/* character */
static void crash(const char *w) { printf("CRASH: %s\n", w); exit(2); }
static bool bypass(void) { return r[4] >> 20 & 1 && !no_bypass; }
unsigned sim_mhz(void) { return bypass() ? 400 : 50 * eff / 2; }
u64 get_cycles(void) { static u64 t; static int n; if (n++ & 1) t += sim_ticks; return t; }
static void check(void) { if (!bypass() && !(r[15] >> 31)) crash("CPU on a PLL that is not locked"); }
void udelay(unsigned us) { if (relock) { relock = relock > us ? relock - us : 0; if (!relock && eff <= max) r[15] |= 1u << 31; } }
u32 readl(const void *p) { uintptr_t a = (uintptr_t)p;
	if (a == 0x81062090) return 0x2120;
	if (a == 0xff802600) return 1 << 11;
	if (a == 0x80201820) return pending ? 2 : 0;
	if (a >= 0x80201c10 && a < 0x80201c20) { u32 v = reply[(a - 0x80201c10) / 4]; if (a == 0x80201c1c) pending = 0; return v; }
	crash("read of an unknown register"); return 0; }
void writel(u32 v, void *p) { uintptr_t a = (uintptr_t)p;
	if (a >= 0x80201c00 && a < 0x80201c10) { box[(a - 0x80201c00) / 4] = v; if (a == 0x80201c0c) { reply[0] = box[0] & 0xff00ff; reply[2] = 1050 + box[2]; pending = 1; } return; }
	crash("write to an unknown register"); }
int bpcm_rd(void *m, unsigned dev, u32 off, u32 *v) { if ((uintptr_t)m != 0x802800c0 || (dev != 9 && dev != 8)) crash("other device"); *v = dev == 9 ? r[off / 4] : 0x88; return 0; }
int bpcm_wr(void *m, unsigned dev, u32 off, u32 v) { unsigned i = off / 4, n;
	if ((uintptr_t)m != 0x802800c0 || dev != 9 || (i != 4 && i != 7 && i != 8)) crash("write to another register");
	if (!sim_stopped) crash("PLL written with the other CPU running");
	if (i == 4 && (v & ~(1u << 20)) != 0x20000014) crash("PLL reset or power through software");
	if (i != 4 && !bypass()) crash("PLL changed while the CPU runs from it");
	if (i == 7 && (v & 0x7ffffc00)) crash("fraction or reserved bit set");
	if (i == 8 && (v & 0x7fffffff) != 1) crash("divider changed");
	writes++; if (failwr && --failwr == 0) return -ETIMEDOUT;
	r[i] = v; n = r[7] >> 31 && r[8] >> 31 && !no_override ? r[7] & 0x3ff : 72;
	if (n > eff + 1 || n + 1 < eff) crash("multiplier jumps");
	if (n != eff) { eff = n; r[15] &= ~(1u << 31); relock = 100; }
	check(); return 0; }
static void fresh(void) { memcpy(r, start, sizeof(r)); eff = 72; relock = no_bypass = no_override = failwr = 0; max = 99; works = 0; }
static bool original(void) { return !memcmp(r, start, sizeof(r)) && sim_mhz() == 1800; }
static int step(int n) { char s[4], b[256]; int e; sprintf(s, "%d", n); e = probe_ops.set(s, NULL); probe_ops.get(b, NULL); printf("%d: (%d) %s", n, e, b); check(); return e; }
static int set(const char *s) { int e; writes = 0; e = mhz_ops.set(s, NULL); check(); printf("mhz=%s: %d, runs at %u MHz\n", s, e, sim_mhz()); return e; }
#define want(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) { static char b[4096]; int k, n;
	fresh(); want(!run_init()); info_get(b, NULL); want(strlen(b) > 300); want(!writes);
	want(set("1900") == -EPERM && !writes);
	puts("== as documented"); for (k = 1; k <= 3; k++) { want(!step(k)); want(original()); } want(works);
	want(!set("1900") && sim_mhz() == 1900); want(!set("2000") && sim_mhz() == 2000); want(!set("1850") && sim_mhz() == 1850); want(!set("1800") && sim_mhz() == 1800);
	want(!set("2300") && sim_mhz() == 2300); want(set("2350") == -ERANGE); want(!set("1800")); want(set("1910") == -EINVAL); want(!margin_set("125,100", NULL)); want(margin_set("300,1", NULL) == -ERANGE);
	puts("== a new driver takes over at another speed"); want(!set("1900")); works = 0; for (k = 1; k <= 3; k++) want(!step(k) && sim_mhz() == 1900); want(!set("1800") && sim_mhz() == 1800);
	puts("== no lock above 1925"); max = 77; want(set("2000") == -ETIMEDOUT && sim_mhz() == 1925); max = 99; want(!set("1800"));
	puts("== the override has no effect"); fresh(); no_override = 1; want(!step(1)); want(!step(2)); want(step(3) == -EOPNOTSUPP); want(original()); want(set("1900") == -EPERM);
	puts("== no bypass"); fresh(); no_bypass = 1; for (k = 1; k <= 3; k++) want(step(k) == -EPERM); want(original()); want(set("1900") == -EPERM);
	puts("== the power controller fails once, at every possible write");
	freopen("/dev/null", "w", stdout);
	for (n = 1; n < 60; n++) for (k = 1; k <= 3; k++) { fresh(); failwr = n; step(k); failwr = 0; if (sim_mhz() != 1800 && sim_mhz() != 1825 && !(sim_mhz() == 400 && r[15] >> 31)) { fprintf(stderr, "FAILED write %d step %d: %u MHz\n", n, k, sim_mhz()); return 1; } }
	freopen("/dev/stderr", "w", stdout);
	puts("== registers not as on the router"); fresh(); r[4] = 3; writes = 0; want(probe(1) == -ENODEV && !writes);
	puts("ALL PASSED"); return 0; }
