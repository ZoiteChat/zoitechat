/* ZoiteChat
 * Copyright (C) 1998-2010 Peter Zelezny.
 * Copyright (C) 2009-2013 Berke Viktor.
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

/* abstract channel view: tabs or tree or anything you like */

#include <stdlib.h>
#include <string.h>

#include "../common/zoitechat.h"
#include "../common/zoitechatc.h"
#include "../common/modes.h"
#include "fe-gtk.h"
#include "maingui.h"
#include "gtkutil.h"
#include "chanview.h"
#include "theme/theme-manager.h"
#include "theme/theme-access.h"

/* treeStore columns */
#define COL_NAME 0		/* (char *) */
#define COL_CHAN 1		/* (chan *) */
#define COL_ATTR 2		/* (PangoAttrList *) */
#define COL_PIXBUF 3		/* (GdkPixbuf *) */
#define COL_UNDERLINE 4		/* (PangoUnderline) */

struct _chanview
{
	/* impl scratch area */
	char implscratch[sizeof (void *) * 8];

	GtkTreeStore *store;
	int size;			/* number of channels in view */

	GtkWidget *box;	/* the box we destroy when changing implementations */
	PangoFontDescription *font_desc;	/* font used for tree */
	chan *focused;		/* currently focused channel */
	int trunc_len;

	/* callbacks */
	void (*cb_focus) (chanview *, chan *, int tag, void *userdata);
	void (*cb_xbutton) (chanview *, chan *, int tag, void *userdata);
	gboolean (*cb_contextmenu) (chanview *, chan *, int tag, void *userdata, GdkEventButton *);
	int (*cb_compare) (void *a, void *b);

	/* impl */
	void (*func_init) (chanview *);
	void (*func_postinit) (chanview *);
	void *(*func_add) (chanview *, chan *, char *, GtkTreeIter *);
	void (*func_move_focus) (chanview *, gboolean, int);
	void (*func_change_orientation) (chanview *);
	void (*func_remove) (chan *);
	void (*func_move) (chan *, int delta);
	void (*func_move_family) (chan *, int delta);
	void (*func_focus) (chan *);
	void (*func_set_color) (chan *, PangoAttrList *);
	void (*func_rename) (chan *, char *);
	gboolean (*func_is_collapsed) (chan *);
	chan *(*func_get_parent) (chan *);
	void (*func_cleanup) (chanview *);

	unsigned int sorted:1;
	unsigned int vertical:1;
	unsigned int use_icons:1;
	guint theme_listener_id;
};

static void chanview_set_font_desc (chanview *cv, const PangoFontDescription *font_desc);

struct _chan
{
	chanview *cv;	/* our owner */
	GtkTreeIter iter;
	void *userdata;	/* session * */
	void *family;		/* server * or null */
	void *impl;	/* togglebutton or null */
	GdkPixbuf *icon;
	short allow_closure;	/* allow it to be closed when it still has children? */
	short tag;
};

static chan *cv_find_chan_by_number (chanview *cv, int num);
static int cv_find_number_of_chan (chanview *cv, chan *find_ch);
static void cv_find_neighbors_for_removal (chanview *cv, chan *find_ch, chan **left_ch, chan **first_ch);

static void
cv_add_scroll_events (GtkWidget *widget)
{
	gtk_widget_add_events (widget, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
}

static int
cv_scroll_direction (GdkEventScroll *event)
{
	gdouble dx;
	gdouble dy;

	if (event->direction == GDK_SCROLL_SMOOTH && gdk_event_get_scroll_deltas ((GdkEvent *) event, &dx, &dy))
	{
		if (dy > 0)
			return 1;
		if (dy < 0)
			return -1;
	}

	switch (event->direction)
	{
	case GDK_SCROLL_DOWN:
		return 1;
	case GDK_SCROLL_UP:
		return -1;
	default:
		return 0;
	}
}

static int
cv_scroll_step_count (void)
{
	int speed = prefs.hex_gui_mouse_scroll_speed;
	if (speed < 1)
		speed = 1;
	return (speed + 9) / 10;
}


/* ======= TABS ======= */

#include "chanview-tabs.c"


/* ======= TREE ======= */

#include "chanview-tree.c"


/* ==== ABSTRACT CHANVIEW ==== */

void
chanview_apply_theme (chanview *cv)
{
	GtkWidget *w;
	treeview *tv;
	const PangoFontDescription *font = NULL;

	if (cv == NULL)
		return;

	/* Only the tree implementation has a GtkTreeView we can explicitly style. */
	if (cv->func_init != cv_tree_init)
		return;

	tv = (treeview *) cv;
	if (tv->tree == NULL)
		return;

	w = GTK_WIDGET (tv->tree);
	if (input_style)
		font = input_style->font_desc;
	chanview_set_font_desc (cv, font);

	theme_manager_apply_channel_tree_style (w,
			theme_manager_get_channel_tree_palette_behavior (cv->font_desc));
}

static void
chanview_theme_changed (const ThemeChangedEvent *event, gpointer userdata)
{
	chanview *cv = userdata;

	(void) event;
	chanview_apply_theme (cv);
}

static char *
truncate_tab_name (char *name, int max)
{
	char *buf;

	if (max > 2 && g_utf8_strlen (name, -1) > max)
	{
		/* truncate long channel names */
		buf = g_malloc (strlen (name) + 4);
		g_utf8_strncpy (buf, name, max);
		strcat (buf, "..");
		return buf;
	}

	return name;
}

/* iterate through a model, into 1 depth of children */

static void
model_foreach_1 (GtkTreeModel *model, void (*func)(void *, GtkTreeIter *),
					  void *userdata)
{
	GtkTreeIter iter, inner;

	if (gtk_tree_model_get_iter_first (model, &iter))
	{
		do
		{
			func (userdata, &iter);
			if (gtk_tree_model_iter_children (model, &inner, &iter))
			{
				do
					func (userdata, &inner);
				while (gtk_tree_model_iter_next (model, &inner));
			}
		}
		while (gtk_tree_model_iter_next (model, &iter));
	}
}

static void
chanview_pop_cb (chanview *cv, GtkTreeIter *iter)
{
	chan *ch;
	char *name;
	PangoAttrList *attr;

	gtk_tree_model_get (GTK_TREE_MODEL (cv->store), iter,
							  COL_NAME, &name, COL_CHAN, &ch, COL_ATTR, &attr, -1);
	ch->impl = cv->func_add (cv, ch, name, NULL);
	if (attr)
	{
		cv->func_set_color (ch, attr);
		pango_attr_list_unref (attr);
	}
	g_free (name);
}

static void
chanview_populate (chanview *cv)
{
	model_foreach_1 (GTK_TREE_MODEL (cv->store), (void *)chanview_pop_cb, cv);
}

void
chanview_set_impl (chanview *cv, int type)
{
	if (prefs.hex_gui_tab_remember_order)
		chanview_resort (cv);

	/* cleanup the old one */
	if (cv->func_cleanup)
		cv->func_cleanup (cv);

	switch (type)
	{
	case 0:
		cv->func_init = cv_tabs_init;
		cv->func_postinit = cv_tabs_postinit;
		cv->func_add = cv_tabs_add;
		cv->func_move_focus = cv_tabs_move_focus;
		cv->func_change_orientation = cv_tabs_change_orientation;
		cv->func_remove = cv_tabs_remove;
		cv->func_move = cv_tabs_move;
		cv->func_move_family = cv_tabs_move_family;
		cv->func_focus = cv_tabs_focus;
		cv->func_set_color = cv_tabs_set_color;
		cv->func_rename = cv_tabs_rename;
		cv->func_is_collapsed = cv_tabs_is_collapsed;
		cv->func_get_parent = cv_tabs_get_parent;
		cv->func_cleanup = cv_tabs_cleanup;
		break;

	default:
		cv->func_init = cv_tree_init;
		cv->func_postinit = cv_tree_postinit;
		cv->func_add = cv_tree_add;
		cv->func_move_focus = cv_tree_move_focus;
		cv->func_change_orientation = cv_tree_change_orientation;
		cv->func_remove = cv_tree_remove;
		cv->func_move = cv_tree_move;
		cv->func_move_family = cv_tree_move_family;
		cv->func_focus = cv_tree_focus;
		cv->func_set_color = cv_tree_set_color;
		cv->func_rename = cv_tree_rename;
		cv->func_is_collapsed = cv_tree_is_collapsed;
		cv->func_get_parent = cv_tree_get_parent;
		cv->func_cleanup = cv_tree_cleanup;
		break;
	}

	/* now rebuild a new tabbar or tree */
	cv->func_init (cv);

	chanview_populate (cv);

	cv->func_postinit (cv);

	/* force re-focus */
	if (cv->focused)
		cv->func_focus (cv->focused);
}

void
chanview_set_sorted (chanview *cv, gboolean sorted)
{
	cv->sorted = sorted ? 1 : 0;
}

void
chanview_set_use_icons (chanview *cv, gboolean use_icons)
{
	cv->use_icons = use_icons ? 1 : 0;
}

void
chanview_set_trunc_len (chanview *cv, int trunc_len)
{
	cv->trunc_len = trunc_len;
}

typedef struct
{
	chan *ch;
	int old_pos;
} chanview_sort_entry;

/* re-sort the session rows below one parent with cb_compare, leaving
 * utility rows (tag != 0) in place; mirrors chanview_insert_sorted() */
static void
chanview_resort_children (chanview *cv, GtkTreeIter *parent)
{
	GtkTreeModel *model = GTK_TREE_MODEL (cv->store);
	GtkTreeIter iter;
	chanview_sort_entry *entries;
	int *positions;
	gint *new_order;
	chan *ch;
	int n, i, j, count;

	n = gtk_tree_model_iter_n_children (model, parent);
	if (n < 2)
		return;

	entries = g_new0 (chanview_sort_entry, n);
	positions = g_new0 (int, n);
	new_order = g_new0 (gint, n);

	count = 0;
	for (i = 0; i < n; i++)
	{
		new_order[i] = i;
		if (!gtk_tree_model_iter_nth_child (model, &iter, parent, i))
			continue;
		gtk_tree_model_get (model, &iter, COL_CHAN, &ch, -1);
		if (ch && ch->tag == 0 && ch->userdata)
		{
			entries[count].ch = ch;
			entries[count].old_pos = i;
			positions[count] = i;
			count++;
		}
	}

	/* stable insertion sort; tab groups stay small so this is cheap */
	for (i = 1; i < count; i++)
	{
		chanview_sort_entry key = entries[i];

		j = i - 1;
		while (j >= 0 && cv->cb_compare (entries[j].ch->userdata, key.ch->userdata) > 0)
		{
			entries[j + 1] = entries[j];
			j--;
		}
		entries[j + 1] = key;
	}

	for (i = 0; i < count; i++)
		new_order[positions[i]] = entries[i].old_pos;

	gtk_tree_store_reorder (cv->store, parent, new_order);

	g_free (entries);
	g_free (positions);
	g_free (new_order);
}

/* top-level rows keep their order (insertion never sorts them either);
 * only the children within each family are sorted */
void
chanview_resort (chanview *cv)
{
	GtkTreeIter iter;

	if (!cv->cb_compare)
		return;

	if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (cv->store), &iter))
	{
		do
			chanview_resort_children (cv, &iter);
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &iter));
	}
}

static void
append_channel_name (GPtrArray *order, chan *ch)
{
	session *sess = ch->userdata;

	if (ch->tag == 0 && sess->type == SESS_CHANNEL &&
		sess->channel[0] && is_channel (sess->server, sess->channel))
		g_ptr_array_add (order, sess->channel);
}

/* Return the real channel names in display order, not truncated labels.
 * The caller owns the NULL-terminated array, not its strings. */
GPtrArray *
chan_get_family_order (chan *ch)
{
	GPtrArray *order = g_ptr_array_new ();
	chan *entry;

	if (ch->cv->func_init == cv_tabs_init)
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER
			(gtk_widget_get_parent (GTK_WIDGET (ch->impl))));
		GList *item;

		for (item = children; item; item = item->next)
		{
			entry = g_object_get_data (G_OBJECT (item->data), "c");
			if (entry)
				append_channel_name (order, entry);
		}
		g_list_free (children);
	}
	else
	{
		GtkTreeModel *model = GTK_TREE_MODEL (ch->cv->store);
		GtkTreeIter parent, iter;

		if (!gtk_tree_model_iter_parent (model, &parent, &ch->iter))
			parent = ch->iter;
		gtk_tree_model_get (model, &parent, COL_CHAN, &entry, -1);
		append_channel_name (order, entry);

		if (gtk_tree_model_iter_children (model, &iter, &parent))
			do
			{
				gtk_tree_model_get (model, &iter, COL_CHAN, &entry, -1);
				append_channel_name (order, entry);
			}
			while (gtk_tree_model_iter_next (model, &iter));
	}
	g_ptr_array_add (order, NULL);
	return order;
}

static void
chanview_free_ch (chanview *cv, GtkTreeIter *iter)
{
	chan *ch;

	gtk_tree_model_get (GTK_TREE_MODEL (cv->store), iter, COL_CHAN, &ch, -1);
	g_free (ch);
}

static void
chanview_set_font_desc (chanview *cv, const PangoFontDescription *font_desc)
{
	if (cv->font_desc)
		pango_font_description_free (cv->font_desc);
	cv->font_desc = font_desc ? pango_font_description_copy (font_desc) : NULL;
}

static void
chanview_destroy_store (chanview *cv)	/* free every (chan *) in the store */
{
	model_foreach_1 (GTK_TREE_MODEL (cv->store), (void *)chanview_free_ch, cv);
	g_object_unref (cv->store);
}

static void
chanview_destroy (chanview *cv)
{
	if (cv->theme_listener_id)
	{
		theme_listener_unregister (cv->theme_listener_id);
		cv->theme_listener_id = 0;
	}

	if (cv->func_cleanup)
		cv->func_cleanup (cv);

	if (cv->box)
		gtk_widget_destroy (cv->box);

	if (cv->font_desc)
		pango_font_description_free (cv->font_desc);

	chanview_destroy_store (cv);
	g_free (cv);
}

static void
chanview_box_destroy_cb (GtkWidget *box, chanview *cv)
{
	cv->box = NULL;
	chanview_destroy (cv);
}

chanview *
chanview_new (int type, int trunc_len, gboolean sort, gboolean use_icons,
				  PangoFontDescription *font_desc
)
{
	chanview *cv;

	cv = g_new0 (chanview, 1);
	cv->store = gtk_tree_store_new (5, G_TYPE_STRING, G_TYPE_POINTER,
							  PANGO_TYPE_ATTR_LIST, GDK_TYPE_PIXBUF, G_TYPE_INT);
	cv->font_desc = font_desc ? pango_font_description_copy (font_desc) : NULL;
	cv->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
	cv->trunc_len = trunc_len;
	cv->sorted = sort;
	cv->use_icons = use_icons;
	gtk_widget_show (cv->box);
	chanview_set_impl (cv, type);
	cv->theme_listener_id = theme_listener_register ("chanview", chanview_theme_changed, cv);

	g_signal_connect (G_OBJECT (cv->box), "destroy",
							G_CALLBACK (chanview_box_destroy_cb), cv);

	return cv;
}

/* too lazy for signals */

void
chanview_set_callbacks (chanview *cv,
	void (*cb_focus) (chanview *, chan *, int tag, void *userdata),
	void (*cb_xbutton) (chanview *, chan *, int tag, void *userdata),
	gboolean (*cb_contextmenu) (chanview *, chan *, int tag, void *userdata, GdkEventButton *),
	int (*cb_compare) (void *a, void *b))
{
	cv->cb_focus = cb_focus;
	cv->cb_xbutton = cb_xbutton;
	cv->cb_contextmenu = cb_contextmenu;
	cv->cb_compare = cb_compare;
}

/* Find the first sibling that sorts after this session. */
static gboolean
chanview_find_insert_pos (chanview *cv, GtkTreeIter *iter, GtkTreeIter *parent,
                         void *ud, chan *skip)
{
	chan *ch;

	if (cv->sorted && gtk_tree_model_iter_children (GTK_TREE_MODEL (cv->store), iter, parent))
	{
		do
		{
			gtk_tree_model_get (GTK_TREE_MODEL (cv->store), iter, COL_CHAN, &ch, -1);
			if (ch != skip && ch->tag == 0 && cv->cb_compare (ch->userdata, ud) > 0)
				return TRUE;
		}
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), iter));
	}
	return FALSE;
}

static void
chanview_insert_sorted (chanview *cv, GtkTreeIter *add_iter, GtkTreeIter *parent, void *ud)
{
	GtkTreeIter iter;

	if (chanview_find_insert_pos (cv, &iter, parent, ud, NULL))
		gtk_tree_store_insert_before (cv->store, add_iter, parent, &iter);
	else
		gtk_tree_store_append (cv->store, add_iter, parent);
}

/* Reposition only a pending tab that has just acquired its channel name. */
void
chan_resort (chan *ch)
{
	chanview *cv = ch->cv;
	GtkTreeIter parent, iter;

	if (!cv->sorted || ch->tag != 0)
		return;

	if (gtk_tree_model_iter_parent (GTK_TREE_MODEL (cv->store), &parent, &ch->iter))
		gtk_tree_store_move_before (cv->store, &ch->iter,
			chanview_find_insert_pos (cv, &iter, &parent, ch->userdata, ch) ? &iter : NULL);

	if (cv->func_init == cv_tabs_init)
		tab_add_sorted (cv, gtk_widget_get_parent (GTK_WIDGET (ch->impl)), ch->impl, ch);
}

/* find a parent node with the same "family" pointer (i.e. the Server tab) */

static int
chanview_find_parent (chanview *cv, void *family, GtkTreeIter *search_iter, chan *avoid)
{
	chan *search_ch;

	/* find this new row's parent, if any */
	if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (cv->store), search_iter))
	{
		do
		{
			gtk_tree_model_get (GTK_TREE_MODEL (cv->store), search_iter, 
									  COL_CHAN, &search_ch, -1);
			if (family == search_ch->family && search_ch != avoid /*&&
				 gtk_tree_store_iter_depth (cv->store, search_iter) == 0*/)
				return TRUE;
		}
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), search_iter));
	}

	return FALSE;
}

static chan *
chanview_add_real (chanview *cv, char *name, void *family, void *userdata,
						 gboolean allow_closure, int tag, GdkPixbuf *icon,
						 chan *ch, chan *avoid)
{
	GtkTreeIter parent_iter;
	GtkTreeIter iter;
	gboolean has_parent = FALSE;

	if (chanview_find_parent (cv, family, &parent_iter, avoid))
	{
		chanview_insert_sorted (cv, &iter, &parent_iter, userdata);
		has_parent = TRUE;
	} else
	{
		gtk_tree_store_append (cv->store, &iter, NULL);
	}

	if (!ch)
	{
		ch = g_new0 (chan, 1);
		ch->userdata = userdata;
		ch->family = family;
		ch->cv = cv;
		ch->allow_closure = allow_closure;
		ch->tag = tag;
		ch->icon = icon;
	}
	memcpy (&(ch->iter), &iter, sizeof (iter));

	gtk_tree_store_set (cv->store, &iter, COL_NAME, name, COL_CHAN, ch,
							  COL_PIXBUF, icon,
							  COL_UNDERLINE, PANGO_UNDERLINE_NONE,
							  -1);

	cv->size++;
	if (!has_parent)
		ch->impl = cv->func_add (cv, ch, name, NULL);
	else
		ch->impl = cv->func_add (cv, ch, name, &parent_iter);

	return ch;
}

chan *
chanview_add (chanview *cv, char *name, void *family, void *userdata, gboolean allow_closure, int tag, GdkPixbuf *icon)
{
	char *new_name;
	chan *ret;

	new_name = truncate_tab_name (name, cv->trunc_len);

	ret = chanview_add_real (cv, new_name, family, userdata, allow_closure, tag, icon, NULL, NULL);

	if (new_name != name)
		g_free (new_name);

	return ret;
}

int
chanview_get_size (chanview *cv)
{
	return cv->size;
}

GtkWidget *
chanview_get_box (chanview *cv)
{
	return cv->box;
}

void
chanview_move_focus (chanview *cv, gboolean relative, int num)
{
	cv->func_move_focus (cv, relative, num);
}

GtkOrientation
chanview_get_orientation (chanview *cv)
{
	return (cv->vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
}

void
chanview_set_orientation (chanview *cv, gboolean vertical)
{
	if (vertical != cv->vertical)
	{
		cv->vertical = vertical;
		cv->func_change_orientation (cv);
	}
}

int
chan_get_tag (chan *ch)
{
	return ch->tag;
}

void *
chan_get_userdata (chan *ch)
{
	return ch->userdata;
}

void
chan_focus (chan *ch)
{
	if (ch->cv->focused == ch)
		return;

	ch->cv->func_focus (ch);
}

void
chan_move (chan *ch, int delta)
{
	ch->cv->func_move (ch, delta);
}

void
chan_move_family (chan *ch, int delta)
{
	ch->cv->func_move_family (ch, delta);
}

void
chan_set_color (chan *ch, PangoAttrList *list)
{
	gtk_tree_store_set (ch->cv->store, &ch->iter, COL_ATTR, list, -1);	
	ch->cv->func_set_color (ch, list);
}

gboolean
chan_rename (chan *ch, char *name, int trunc_len)
{
	char *new_name, *old_name;
	gboolean changed;

	new_name = truncate_tab_name (name, trunc_len);
	gtk_tree_model_get (GTK_TREE_MODEL (ch->cv->store), &ch->iter, COL_NAME, &old_name, -1);
	changed = g_strcmp0 (old_name, new_name) != 0;
	g_free (old_name);

	gtk_tree_store_set (ch->cv->store, &ch->iter, COL_NAME, new_name, -1);
	ch->cv->func_rename (ch, new_name);
	ch->cv->trunc_len = trunc_len;

	if (new_name != name)
		g_free (new_name);

	return changed;
}

/* this thing is overly complicated */

static int
cv_find_number_of_chan (chanview *cv, chan *find_ch)
{
	GtkTreeIter iter, inner;
	chan *ch;
	int i = 0;

	if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (cv->store), &iter))
	{
		do
		{
			gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &iter, COL_CHAN, &ch, -1);
			if (ch == find_ch)
				return i;
			i++;

			if (gtk_tree_model_iter_children (GTK_TREE_MODEL (cv->store), &inner, &iter))
			{
				do
				{
					gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &inner, COL_CHAN, &ch, -1);
					if (ch == find_ch)
						return i;
					i++;
				}
				while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &inner));
			}
		}
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &iter));
	}

	return 0;	/* WARNING */
}

/* this thing is overly complicated too */

static chan *
cv_find_chan_by_number (chanview *cv, int num)
{
	GtkTreeIter iter, inner;
	chan *ch;
	int i = 0;

	if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (cv->store), &iter))
	{
		do
		{
			if (i == num)
			{
				gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &iter, COL_CHAN, &ch, -1);
				return ch;
			}
			i++;

			if (gtk_tree_model_iter_children (GTK_TREE_MODEL (cv->store), &inner, &iter))
			{
				do
				{
					if (i == num)
					{
						gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &inner, COL_CHAN, &ch, -1);
						return ch;
					}
					i++;
				}
				while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &inner));
			}
		}
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &iter));
	}

	return NULL;
}

static void
cv_find_neighbors_for_removal (chanview *cv, chan *find_ch, chan **left_ch, chan **first_ch)
{
	GtkTreeIter iter, inner;
	chan *ch;
	chan *prev = NULL;

	*left_ch = NULL;
	*first_ch = NULL;

	if (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (cv->store), &iter))
	{
		do
		{
			gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &iter, COL_CHAN, &ch, -1);
			if (ch == find_ch)
				*left_ch = prev;
			else if (*first_ch == NULL)
				*first_ch = ch;
			prev = ch;

			if (gtk_tree_model_iter_children (GTK_TREE_MODEL (cv->store), &inner, &iter))
			{
				do
				{
					gtk_tree_model_get (GTK_TREE_MODEL (cv->store), &inner, COL_CHAN, &ch, -1);
					if (ch == find_ch)
						*left_ch = prev;
					else if (*first_ch == NULL)
						*first_ch = ch;
					prev = ch;
				}
				while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &inner));
			}
		}
		while (gtk_tree_model_iter_next (GTK_TREE_MODEL (cv->store), &iter));
	}
}

static void
chan_emancipate_children (chan *ch)
{
	char *name;
	chan *childch;
	GtkTreeIter childiter;
	PangoAttrList *attr;

	while (gtk_tree_model_iter_children (GTK_TREE_MODEL (ch->cv->store), &childiter, &ch->iter))
	{
		/* remove and re-add all the children, but avoid using "ch" as parent */
		gtk_tree_model_get (GTK_TREE_MODEL (ch->cv->store), &childiter,
								  COL_NAME, &name, COL_CHAN, &childch, COL_ATTR, &attr, -1);
		ch->cv->func_remove (childch);
		gtk_tree_store_remove (ch->cv->store, &childiter);
		ch->cv->size--;
		chanview_add_real (childch->cv, name, childch->family, childch->userdata, childch->allow_closure, childch->tag, childch->icon, childch, ch);
		if (attr)
		{
			childch->cv->func_set_color (childch, attr);
			pango_attr_list_unref (attr);
		}
		g_free (name);
	}
}

gboolean
chan_remove (chan *ch, gboolean force)
{
	chan *new_ch;
	chan *first_ch;
	extern int zoitechat_is_quitting;

	if (zoitechat_is_quitting)	/* avoid lots of looping on exit */
		return TRUE;

	/* is this ch allowed to be closed while still having children? */
	if (!force &&
		 gtk_tree_model_iter_has_child (GTK_TREE_MODEL (ch->cv->store), &ch->iter) &&
		 !ch->allow_closure)
		return FALSE;

	chan_emancipate_children (ch);
	ch->cv->func_remove (ch);

	/* is it the focused one? */
	if (ch->cv->focused == ch)
	{
		ch->cv->focused = NULL;

		cv_find_neighbors_for_removal (ch->cv, ch, &new_ch, &first_ch);
		if (new_ch && new_ch != ch)
		{
			chan_focus (new_ch);
		}
		else if (first_ch && first_ch != ch)
		{
			chan_focus (first_ch);
		}
	}

	ch->cv->size--;
	gtk_tree_store_remove (ch->cv->store, &ch->iter);
	g_free (ch);
	return TRUE;
}

gboolean
chan_is_collapsed (chan *ch)
{
	return ch->cv->func_is_collapsed (ch);
}

chan *
chan_get_parent (chan *ch)
{
	return ch->cv->func_get_parent (ch);
}
