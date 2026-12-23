/* Just enough kernel to run bcm4908_cpuclock.c on a computer against a model of the chip */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;
#define U64_MAX UINT64_MAX
#define __iomem
#define __init
#define __exit
#define BIT(n) (1u << (n))
#define EPROTO 71
#define min(a, b) ((a) < (b) ? (a) : (b))
#define DEFINE_MUTEX(x) int x
#define mutex_lock(x) ((void)(x))
#define mutex_unlock(x) ((void)(x))
#define pr_err(...) printf("  kernel: " __VA_ARGS__)
#define pr_info(...) printf("  kernel: " __VA_ARGS__)
#define div64_u64(a, b) ((a) / (b))
#define module_init(f) int run_init(void) { return f(); }
#define module_exit(f)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#define module_param_cb(n, ops, a, p) const struct kernel_param_ops *par_##n = ops
struct kernel_param { int x; };
struct kernel_param_ops { int (*set)(const char *, const struct kernel_param *); int (*get)(char *, const struct kernel_param *); };
#define kstrtouint(v, b, p) (sscanf(v, "%u", p) == 1 ? 0 : -EINVAL)
#define sysfs_emit(b, ...) sprintf(b, __VA_ARGS__)
#define sysfs_emit_at(b, n, ...) sprintf((b) + (n), __VA_ARGS__)
#define of_machine_is_compatible(s) (!strcmp(s, "brcm,bcm4906"))
#define ioremap(a, n) ((void *)(uintptr_t)(a))
#define iounmap(p)
u32 readl(const void *a); void writel(u32 v, void *a);
int bpcm_rd(void *m, unsigned dev, u32 off, u32 *v); int bpcm_wr(void *m, unsigned dev, u32 off, u32 v);
void udelay(unsigned us);
extern bool sim_stopped;
static inline int stop_machine(int (*f)(void *), void *d, void *c) { int r; sim_stopped = 1; r = f(d); sim_stopped = 0; return r; }
#define readl_poll_timeout(a, v, cond, s, t) ({ int i_, r_ = -ETIMEDOUT; for (i_ = 0; i_ < 100; i_++) { v = readl(a); if (cond) { r_ = 0; break; } } r_; })
unsigned sim_mhz(void);
#define arch_timer_get_cntfrq() 50000000u
/* measure_mhz(): two readings of the counter around ten million cycles */
extern u64 sim_ticks; u64 get_cycles(void);
