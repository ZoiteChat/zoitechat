/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYSINFO_LINUX_STORAGE_H
#define SYSINFO_LINUX_STORAGE_H

#include <glib.h>

/* The returned strings are owned by the caller. */
gboolean sysinfo_linux_mountinfo_parse (const char *line, char **device,
	char **mountpoint, char **filesystem, char **source);

#endif
