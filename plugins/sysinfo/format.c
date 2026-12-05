/*
 * SysInfo - sysinfo plugin for ZoiteChat
 * Copyright (c) 2015 Patrick Griffis.
 *
 * This program is free software you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <glib.h>

char *
sysinfo_format_uptime (gint64 uptime)
{
	char buffer[128];

	gint64 weeks = uptime / 604800;
	int days     = (uptime / 86400) % 7;
	int hours    = (uptime / 3600) % 24;
	int minutes  = (uptime / 60) % 60;
	int seconds  = uptime % 60;

	if (weeks != 0)
	{
		g_snprintf (buffer, sizeof(buffer), "%" G_GINT64_FORMAT "w %dd %dh %dm %ds", weeks, days, hours, minutes, seconds);
	}
	else if (days != 0)
	{
		g_snprintf (buffer, sizeof(buffer), "%dd %dh %dm %ds", days, hours, minutes, seconds);
	}
	else if (hours != 0)
	{
		g_snprintf (buffer, sizeof(buffer), "%dh %dm %ds", hours, minutes, seconds);
	}
	else if (minutes != 0)
	{
		g_snprintf (buffer, sizeof(buffer), "%dm %ds", minutes, seconds);
	}
	else
	{
		g_snprintf (buffer, sizeof(buffer), "%ds", seconds);
	}

	return g_strdup (buffer);
}

char *
sysinfo_format_memory (guint64 totalmem, guint64 freemem)
{
	char *total_fmt, *free_fmt, *ret;

	total_fmt = g_format_size_full (totalmem, G_FORMAT_SIZE_IEC_UNITS);
	free_fmt = g_format_size_full (freemem, G_FORMAT_SIZE_IEC_UNITS);
	ret = g_strdup_printf ("%s Total (%s Free)", total_fmt, free_fmt);

	g_free (total_fmt);
	g_free (free_fmt);
	return ret;
}

char *
sysinfo_format_disk (guint64 total, guint64 free)
{
	char *total_fmt, *free_fmt, *used_fmt, *ret;
	GFormatSizeFlags format_flags = G_FORMAT_SIZE_DEFAULT;

#ifdef WIN32 /* Windows uses IEC size (with SI format) */
	format_flags = G_FORMAT_SIZE_IEC_UNITS;
#endif

	total_fmt = g_format_size_full (total, format_flags);
	free_fmt = g_format_size_full (free, format_flags);
	used_fmt = g_format_size_full (total - free, format_flags);
	ret = g_strdup_printf ("%s / %s (%s Free)", used_fmt, total_fmt, free_fmt);

	g_free (total_fmt);
	g_free (free_fmt);
	g_free (used_fmt);
	return ret;
}

char *
sysinfo_format_usage (guint64 total, guint64 available)
{
	guint64 used;
	char *used_fmt;
	char *total_fmt;
	char *result;
	double percent;

	if (total == 0)
	{
		return NULL;
	}

	if (available > total)
	{
		available = total;
	}
	used = total - available;
	percent = ((double) used / (double) total) * 100.0;

	used_fmt = g_format_size_full (used, G_FORMAT_SIZE_IEC_UNITS);
	total_fmt = g_format_size_full (total, G_FORMAT_SIZE_IEC_UNITS);
	result = g_strdup_printf ("%s / %s used (%.0f%%)", used_fmt, total_fmt, percent);
	g_free (used_fmt);
	g_free (total_fmt);
	return result;
}

char *
sysinfo_join_ptr_array (GPtrArray *items, const char *separator)
{
	GString *joined;
	guint i;

	if (!items || items->len == 0)
	{
		return NULL;
	}

	joined = g_string_new (NULL);
	for (i = 0; i < items->len; i++)
	{
		const char *item = g_ptr_array_index (items, i);

		if (i != 0)
		{
			g_string_append (joined, separator);
		}
		g_string_append (joined, item);
	}

	return g_string_free (joined, FALSE);
}

void
sysinfo_ptr_array_add_unique (GPtrArray *items, const char *value, gboolean ignore_case)
{
	guint i;

	if (!value || value[0] == '\0')
	{
		return;
	}

	for (i = 0; i < items->len; i++)
	{
		const char *existing = g_ptr_array_index (items, i);
		if (ignore_case ? g_ascii_strcasecmp (existing, value) == 0 :
			g_strcmp0 (existing, value) == 0)
		{
			return;
		}
	}

	g_ptr_array_add (items, g_strdup (value));
}
