/* ZoiteChat
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* Helpers for the channel switcher's optional saved ordering. */
#ifndef ZOITECHAT_CHANNEL_ORDER_H
#define ZOITECHAT_CHANNEL_ORDER_H

#include <glib.h>
#include <string.h>

typedef int (*ChannelOrderCompare) (const char *, const char *);

static inline int
channel_order_compare_names (const char *a, const char *b, const char *prefixes)
{
	const char *original_a = a, *original_b = b;
	int result;

	if (prefixes)
	{
		while (*a && strchr (prefixes, *a))
			a++;
		while (*b && strchr (prefixes, *b))
			b++;
	}

	result = g_ascii_strcasecmp (a, b);
	/* Distinct channels with the same bare name still have a stable order. */
	return result ? result : g_ascii_strcasecmp (original_a, original_b);
}

static inline int
channel_order_rank (const char *const *order, const char *name, ChannelOrderCompare compare)
{
	int i;

	if (order)
		for (i = 0; order[i]; i++)
			if (compare (order[i], name) == 0)
				return i;

	return G_MAXINT;
}

static inline GStrv
channel_order_merge (const char *const *saved, const char *const *visible,
                     ChannelOrderCompare compare)
{
	GPtrArray *merged = g_ptr_array_new ();
	int i, next = 0;

	/* Replace the visible channels' slots in display order. Keep channels
	 * that are currently closed so a partial join cannot erase their order. */
	if (saved)
		for (i = 0; saved[i]; i++)
		{
			const char *name = saved[i];

			if (channel_order_rank (visible, name, compare) != G_MAXINT)
			{
				if (!visible[next])
					continue;
				name = visible[next++];
			}
			g_ptr_array_add (merged, g_strdup (name));
		}

	while (visible[next])
		g_ptr_array_add (merged, g_strdup (visible[next++]));

	g_ptr_array_add (merged, NULL);
	return (GStrv) g_ptr_array_free (merged, FALSE);
}

#endif
