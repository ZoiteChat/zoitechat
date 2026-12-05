/*
 * SysInfo - sysinfo plugin for ZoiteChat
 * Copyright (c) 2012 Berke Viktor.
 *
 * xsys.c - main functions for X-Sys 2
 * by mikeshoup
 * Copyright (C) 2003, 2004, 2005 Michael Shoup
 * Copyright (C) 2005, 2006, 2007 Tony Vroon
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <glib.h>

#include "zoitechat-plugin.h"
#include "sysinfo-backend.h"
#include "sysinfo.h"

#define _(x) zoitechat_gettext(ph,x)
#define DEFAULT_ANNOUNCE TRUE

static zoitechat_plugin *ph;

static char name[] = "Sysinfo";
static char desc[] = "Display info about your hardware and OS";
static char version[] = "2.0";
static char sysinfo_help[] = "SysInfo Usage:\n  /SYSINFO [-e|-o] [CLIENT|UI|OS|CPU|RAM|MEMORY|STORAGE|DISK|GPU|VGA|CHIPSET|SOUND|NETWORK|ETHERNET|UPTIME], print various details about your system or print a summary without arguments\n  /SYSINFO SET <variable>\n  /SYSINFO REFRESH - clear cached hardware information\n";

typedef struct
{
	const char *name; /* Lower case name used for prefs */
	const char *title; /* Used for the end formatting */
	char *(*callback) (void);
	gboolean def; /* Hide by default? */
} hwinfo;

static char *
get_client (void)
{
		const char *ver = zoitechat_get_info(ph, "version");
	char *out;

		out = g_strdup_printf ("ZoiteChat %s", ver);

	return out;
}

static hwinfo hwinfos[] = {
	{"client", "Client", get_client},
	{"ui", "UI", sysinfo_backend_get_ui},
	{"os", "OS", sysinfo_backend_get_os},
	{"cpu", "CPU", sysinfo_backend_get_cpu},
	{"memory", "Memory", sysinfo_backend_get_memory},
	{"storage", "Storage", sysinfo_backend_get_disk, TRUE},
	{"gpu", "GPU", sysinfo_backend_get_gpu},
	{"chipset", "Chipset", sysinfo_backend_get_chipset, TRUE},
	{"sound", "Sound", sysinfo_backend_get_sound, TRUE},
	{"ethernet", "Network", sysinfo_backend_get_network, TRUE},
	{"uptime", "Uptime", sysinfo_backend_get_uptime},
	{NULL, NULL},
};

static gboolean sysinfo_get_bool_pref (const char *pref, gboolean def);

static gboolean
should_show_info (hwinfo info)
{
	char hide_pref[32];

	g_snprintf (hide_pref, sizeof(hide_pref), "hide_%s", info.name);
	return !sysinfo_get_bool_pref (hide_pref, info.def);
}

static void
print_summary (gboolean announce)
{
	char **strings = g_new0 (char*, G_N_ELEMENTS(hwinfos));
	int i, x;
	char *output;

	for (i = 0, x = 0; hwinfos[i].name != NULL; i++)
	{
		if (should_show_info (hwinfos[i]))
		{
			char *str = hwinfos[i].callback();
			if (str)
			{
				strings[x++] = g_strdup_printf ("\002%s\002: %s", hwinfos[i].title, str);
				g_free (str);
			}
		}
	}

	output = g_strjoinv (" \002\342\200\242\002 ", strings);
	zoitechat_commandf (ph, "%s %s", announce ? "SAY" : "ECHO", output);

	g_strfreev (strings);
	g_free (output);
}

static const char *
normalize_info_name (const char *info)
{
	if (!g_ascii_strcasecmp (info, "ram"))
		return "memory";
	if (!g_ascii_strcasecmp (info, "disk"))
		return "storage";
	if (!g_ascii_strcasecmp (info, "vga"))
		return "gpu";
	if (!g_ascii_strcasecmp (info, "network"))
		return "ethernet";

	return info;
}

static void
print_info (char *info, gboolean announce)
{
	const char *normalized = normalize_info_name (info);
	int i;

	for (i = 0; hwinfos[i].name != NULL; i++)
	{
		if (!g_ascii_strcasecmp (normalized, hwinfos[i].name))
		{
			char *str = hwinfos[i].callback();
			if (str)
			{
				zoitechat_commandf (ph, "%s \002%s\002: %s", announce ? "SAY" : "ECHO",
									hwinfos[i].title, str);
				g_free (str);
			}
			else
				zoitechat_print (ph, _("Sysinfo: Failed to get info. Either not supported or error."));
			return;
		}
	}

	zoitechat_print (ph, _("Sysinfo: No info by that name\n"));
}

static gboolean
sysinfo_get_bool_pref (const char *pref, gboolean def)
{
	int value = zoitechat_pluginpref_get_int (ph, pref);

	if (value != -1)
		return value;

	return def;
}

static void
sysinfo_set_pref_real (const char *pref, char *value, gboolean def)
{
	if (value && value[0])
	{
		guint64 i = g_ascii_strtoull (value, NULL, 0);
		zoitechat_pluginpref_set_int (ph, pref, i != 0);
		zoitechat_printf (ph, _("Sysinfo: %s is set to: %d\n"), pref, i != 0);
	}
	else
	{
		zoitechat_printf (ph, _("Sysinfo: %s is set to: %d\n"), pref,
						sysinfo_get_bool_pref(pref, def));
	}
}

static void
sysinfo_set_pref (char *key, char *value)
{
	if (!key || !key[0])
	{
		zoitechat_print (ph, _("Sysinfo: Valid settings are: announce and hide_* for each piece of information. e.g. hide_os. Without a value it will show current (or default) setting.\n"));
		return;
	}

	if (!g_ascii_strcasecmp (key, "announce"))
	{
		sysinfo_set_pref_real ("announce", value, DEFAULT_ANNOUNCE);
		return;
	}
	else if (!g_ascii_strncasecmp (key, "hide_", 5))
	{
		const char *normalized = normalize_info_name (key + 5);
		int i;

		for (i = 0; hwinfos[i].name != NULL; i++)
		{
			if (!g_ascii_strcasecmp (normalized, hwinfos[i].name))
			{
				char canonical[32];

				g_snprintf (canonical, sizeof (canonical), "hide_%s", hwinfos[i].name);
				sysinfo_set_pref_real (canonical, value, hwinfos[i].def);
				return;
			}
		}
	}

	zoitechat_print (ph, _("Sysinfo: Invalid variable name\n"));
}

static int
sysinfo_cb (char *word[], char *word_eol[], void *userdata)
{
	gboolean announce = sysinfo_get_bool_pref("announce", DEFAULT_ANNOUNCE);
	int offset = 0, channel_type;
	char *cmd;

	if (!strcmp ("-e", word[2]))
	{
		announce = FALSE;
		offset++;
	}
	else if (!strcmp ("-o", word[2]))
	{
		announce = TRUE;
		offset++;
	}

	channel_type = zoitechat_list_int (ph, NULL, "type");
	if (channel_type != 2 /* SESS_CHANNEL */ && channel_type != 3 /* SESS_DIALOG */)
		announce = FALSE;

	cmd = word[2+offset];
	if (!cmd || !cmd[0])
		print_summary (announce);
	else if (!g_ascii_strcasecmp ("REFRESH", cmd))
	{
		sysinfo_backend_reset_cache ();
		zoitechat_print (ph, _("Sysinfo: Hardware cache cleared."));
	}
	else if (!g_ascii_strcasecmp ("SET", cmd))
		sysinfo_set_pref (word[3+offset], word_eol[4+offset]);
	else
		print_info (cmd, announce);

	return ZOITECHAT_EAT_ALL;
}

int
zoitechat_plugin_init (zoitechat_plugin *plugin_handle, char **plugin_name, char **plugin_desc, char **plugin_version, char *arg)
{
	ph = plugin_handle;
	*plugin_name = name;
	*plugin_desc = desc;
	*plugin_version = version;

	zoitechat_hook_command (ph, "SYSINFO", ZOITECHAT_PRI_NORM, sysinfo_cb, sysinfo_help, NULL);

	zoitechat_command (ph, "MENU ADD \"Window/Display System Info\" \"SYSINFO\"");
	zoitechat_printf (ph, _("%s plugin loaded\n"), name);
	return 1;
}

int
zoitechat_plugin_deinit (void)
{
	sysinfo_backend_reset_cache ();
	zoitechat_command (ph, "MENU DEL \"Window/Send System Info\"");
	zoitechat_command (ph, "MENU DEL \"Window/Display System Info\"");
	zoitechat_printf (ph, _("%s plugin unloaded\n"), name);
	return 1;
}
