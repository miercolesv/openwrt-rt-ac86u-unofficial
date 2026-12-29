// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/partitions.h>
#include <linux/of.h>
#include <linux/sizes.h>
#define LABEL "ac86usel"
#define BASE (247ULL * SZ_1M)
static struct mtd_info *data_part;
static int child = -1;
static bool select_mode;
module_param(select_mode, bool, 0400);
static int __init selector_init(void)
{
    struct mtd_info *chip, *view;
    int err = -EINVAL;
    if (!of_machine_is_compatible("asus,rt-ac86u"))
        return -ENODEV;
    data_part = get_mtd_device_nm("data");
    if (IS_ERR(data_part))
        return PTR_ERR(data_part);
    chip = mtd_get_master(data_part);
    if (data_part->index != 12 || data_part->parent != chip ||
        data_part->size != SZ_8M || mtd_get_master_ofs(data_part, 0) != BASE ||
        data_part->flags & MTD_WRITEABLE || chip->size != SZ_256M ||
        chip->erasesize != SZ_128K || chip->writesize != SZ_2K ||
        chip->type != MTD_NANDFLASH || !(chip->flags & MTD_WRITEABLE))
        goto fail;
    if (!select_mode)
        return 0;
    view = get_mtd_device_nm(LABEL);
    if (!IS_ERR(view)) {
        put_mtd_device(view);
        err = -EEXIST;
        goto fail;
    }
    err = mtd_add_partition(chip, LABEL, BASE, SZ_8M);
    if (err)
        goto fail;
    view = get_mtd_device_nm(LABEL);
    if (IS_ERR(view)) {
        pr_err("ac86u: cannot resolve new partition, inspect /proc/mtd\n");
        err = PTR_ERR(view);
        goto fail;
    }
    child = view->index;
    put_mtd_device(view);
    return 0;
fail:
    put_mtd_device(data_part);
    return err;
}
static void __exit selector_exit(void)
{
    if (child >= 0 && mtd_del_partition(mtd_get_master(data_part), child))
        pr_err("ac86u: selector alias still registered\n");
    put_mtd_device(data_part);
}
module_init(selector_init);
module_exit(selector_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Temporary RT-AC86U boot selector view");

