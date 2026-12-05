/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYSINFO_LINUX_STORAGE_H
#define SYSINFO_LINUX_STORAGE_H

#include <glib.h>

/* Returns the whole boot disk size, or NULL if it cannot be identified. */
char *sysinfo_linux_boot_disk (const char *sysfs, const char *mountinfo);

#endif
