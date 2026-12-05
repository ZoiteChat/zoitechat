/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYSINFO_LINUX_MEMORY_H
#define SYSINFO_LINUX_MEMORY_H

/* Parse a /proc/meminfo snapshot; the caller owns the returned string. */
char *sysinfo_linux_format_meminfo (const char *contents);

#endif
