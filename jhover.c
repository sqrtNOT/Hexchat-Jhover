/*
 * jhover — proof of concept for a rikaikun-style hover dictionary in HexChat.
 *
 * Hold Shift and point at text in the chat area: a popup shows the
 * character under the pointer and the text that follows it (the string
 * a dictionary lookup would start from).
 *
 * HexChat's plugin API has no hover events, so this plugin reaches into
 * the GTK2 widget tree and HexChat's private GtkXText struct. It is built
 * against the HexChat 2.16.2 headers (the final release) and checks the
 * struct size at runtime before touching anything.
 *
 * The hit-testing code (find_x, find_char, nth) is adapted from HexChat's
 * src/fe-gtk/xtext.c, so this file is GPL-2.0-or-later like HexChat.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>

#include "hexchat-plugin.h"
#include "dict.h"

/* xtext.h needs these two names from hexchat.h; we only use them as opaque types. */
typedef struct session session;
typedef enum gtk_xtext_search_flags_e {
	case_match = 1, backward = 2, highlight = 4, follow = 8, regexp = 16
} gtk_xtext_search_flags;
#include "xtext.h"

/* ---- private definitions copied from HexChat 2.16.2 src/fe-gtk/xtext.c ---- */

struct textentry
{
	struct textentry *next;
	struct textentry *prev;
	unsigned char *str;
	time_t stamp;
	gint16 str_width;
	gint16 str_len;
	gint16 mark_start;
	gint16 mark_end;
	gint16 indent;
	gint16 left_len;
	GSList *slp;
	GSList *sublines;
	guchar tag;
	guchar pad1;
	guchar pad2;
	GList *marks;
};

typedef struct {
	guint16 off;
	guint16 len;
	guint16 emph;
	guint16 width;
} offlen_t;

#define EMPH_ITAL 1
#define EMPH_BOLD 2
#define EMPH_HIDDEN 4
#define charlen(str) g_utf8_skip[*(guchar *)(str)]

/* ---------------------------------------------------------------------------- */

#define PNAME "jhover"
#define PDESC "Shift+hover Japanese dictionary popup (JMdict)"
#define PVERSION "0.3.1"
#ifndef HEXCHAT_TARGET
#define HEXCHAT_TARGET "2.16.2"   /* the version whose private headers are vendored */
#endif
#define LOOKAHEAD_CHARS 20
#define MAX_RESULTS 5
#define MAX_SENSES 4
#define MAX_FORMS 3
#define MAX_GLOSS_BYTES 160
#define POPUP_MAX_CHARS 55   /* wrap popup lines longer than this many chat-font chars */

#ifdef JHOVER_DEBUG
#define DBG(...) g_printerr (PNAME ": " __VA_ARGS__)
#else
#define DBG(...) do {} while (0)
#endif

static hexchat_plugin *ph;
static hexchat_hook *cmd_hook, *scan_hook;

static GType xtext_type;
static gboolean struct_ok;
static gboolean version_ok;
static PangoAttrList *attr_lists[4];

static GtkWidget *popup, *popup_box, *popup_label;

/* Colours for the popup markup, taken from the chat window's palette. */
static char col_dim[8] = "#888888", col_accent[8] = "#5f8fbf";
static void cache_clear (void);
static textentry *last_ent;
static int last_off = -1;
static gboolean echo_mode;

static JDict *dict;
static char *cache_text, *cache_markup;

/* Every object we connected signals to, so unload can disconnect them. */
typedef struct {
	GObject *obj;
	gulong ids[3];
	PangoLayout *layout;   /* xtext hooks only */
} Hook;
static GSList *hooks;

/* ---------------------------------------------------------------- measuring */

static void
init_attr_lists (void)
{
	int i;
	for (i = 0; i < 4; i++)
	{
		attr_lists[i] = pango_attr_list_new ();
		if (i & EMPH_ITAL)
			pango_attr_list_insert (attr_lists[i], pango_attr_style_new (PANGO_STYLE_ITALIC));
		if (i & EMPH_BOLD)
			pango_attr_list_insert (attr_lists[i], pango_attr_weight_new (PANGO_WEIGHT_BOLD));
	}
}

/* Same measurement HexChat does in backend_get_text_width_emph, one char at a time. */
static int
char_width (PangoLayout *layout, const guchar *str, int mbl, int emph)
{
	int w;
	if (*str == 0 || (emph & EMPH_HIDDEN))
		return 0;
	pango_layout_set_attributes (layout, attr_lists[emph & (EMPH_ITAL | EMPH_BOLD)]);
	pango_layout_set_text (layout, (const char *) str, mbl);
	pango_layout_get_pixel_size (layout, &w, NULL);
	return w;
}

/* ------------------------------------------- hit-testing (from xtext.c) */

static textentry *
xt_nth (GtkXText *xtext, int line, int *subline)
{
	int lines = 0;
	textentry *ent = xtext->buffer->text_first;

	if (xtext->buffer->pagetop_ent)
	{
		if (line == xtext->buffer->pagetop_line)
		{
			*subline = xtext->buffer->pagetop_subline;
			return xtext->buffer->pagetop_ent;
		}
		if (line > xtext->buffer->pagetop_line)
		{
			ent = xtext->buffer->pagetop_ent;
			lines = xtext->buffer->pagetop_line - xtext->buffer->pagetop_subline;
		}
		else if (line > xtext->buffer->pagetop_line - line)
		{
			ent = xtext->buffer->pagetop_ent;
			lines = xtext->buffer->pagetop_line - xtext->buffer->pagetop_subline;
			while (1)
			{
				if (lines <= line)
				{
					*subline = line - lines;
					return ent;
				}
				ent = ent->prev;
				if (!ent)
					break;
				lines -= g_slist_length (ent->sublines);
			}
			return NULL;
		}
	}

	while (ent)
	{
		lines += g_slist_length (ent->sublines);
		if (lines > line)
		{
			*subline = g_slist_length (ent->sublines) - (lines - line);
			return ent;
		}
		ent = ent->next;
	}
	return NULL;
}

static int
xt_find_subline (textentry *ent, int line)
{
	int rlen = 0;
	if (line > 0)
	{
		rlen = GPOINTER_TO_UINT (g_slist_nth_data (ent->sublines, line - 1));
		if (rlen == 0)
			rlen = ent->str_len;
	}
	return rlen;
}

static int
xt_find_x (PangoLayout *layout, textentry *ent, int x, int subline, int indent)
{
	int xx = indent;
	int suboff;
	GSList *list;
	GSList *hid = NULL;
	offlen_t *meta;
	int off, len, wid, mbl, mbw;

	if (subline > 0)
	{
		suboff = GPOINTER_TO_INT (g_slist_nth_data (ent->sublines, subline - 1));
		for (list = ent->slp; list; list = g_slist_next (list))
		{
			meta = list->data;
			if (meta->off + meta->len > suboff)
				break;
		}
	}
	else
	{
		suboff = 0;
		list = ent->slp;
	}
	if (list == NULL)
		return 0;
	meta = list->data;
	off = meta->off;
	len = meta->len;
	if (meta->emph & EMPH_HIDDEN)
		hid = list;
	while (len > 0)
	{
		if (off >= suboff)
			break;
		mbl = charlen (ent->str + off);
		len -= mbl;
		off += mbl;
	}
	if (len < 0)
		return ent->str_len;

	wid = x - indent;
	len = meta->len - (off - meta->off);
	while (wid > 0)
	{
		mbl = charlen (ent->str + off);
		mbw = char_width (layout, ent->str + off, mbl, meta->emph);
		wid -= mbw;
		xx += mbw;
		if (xx >= x)
			return off;
		len -= mbl;
		off += mbl;
		if (len <= 0)
		{
			if (meta->emph & EMPH_HIDDEN)
				hid = list;
			list = g_slist_next (list);
			if (list == NULL)
				return ent->str_len;
			meta = list->data;
			off = meta->off;
			len = meta->len;
		}
	}

	if (hid && list && hid->next == list)
	{
		meta = hid->data;
		off = meta->off;
	}
	return off;
}

/* Returns the entry under (x, y) and sets *off to the byte offset in ent->str,
 * or returns NULL if the point is not over message text. */
static textentry *
xt_find_char (GtkXText *xtext, PangoLayout *layout, int x, int y, int *off)
{
	textentry *ent;
	int line, subline = 0, indent;

	if (!xtext->buffer || !xtext->adj || xtext->fontsize <= 0)
		return NULL;

	if (y < 0)
		y -= xtext->fontsize;
	line = (y + xtext->pixel_offset) / xtext->fontsize;
	ent = xt_nth (xtext, line + (int) xtext->adj->value, &subline);
	if (!ent)
		return NULL;

	if (line > xtext->adj->page_size || line < 0)
		return NULL;

	indent = subline < 1 ? ent->indent : xtext->buffer->indent;
	if (xt_find_subline (ent, subline) >= ent->str_len)
		return NULL;
	if (x < indent - xtext->space_width)
		return NULL;   /* timestamp column / left margin */

	*off = xt_find_x (layout, ent, x, subline, indent);
	if (*off < 0 || *off >= ent->str_len)
		return NULL;
	return ent;
}

/* Copy visible text starting at off, skipping mIRC formatting codes. */
static char *
visible_text_from (textentry *ent, int off, int max_chars)
{
	GString *out = g_string_new (NULL);
	const guchar *p = ent->str + off, *end = ent->str + ent->str_len;
	gboolean hidden = FALSE;
	int n = 0;

	while (p < end && *p && n < max_chars)
	{
		int mbl = charlen (p);
		if (p + mbl > end)
			break;
		switch (*p)
		{
		case ATTR_COLOR:
			p++;
			if (p < end && g_ascii_isdigit (*p)) p++;
			if (p < end && g_ascii_isdigit (*p)) p++;
			if (p + 1 < end && *p == ',' && g_ascii_isdigit (p[1]))
			{
				p += 2;
				if (p < end && g_ascii_isdigit (*p)) p++;
			}
			continue;
		case ATTR_HIDDEN:
			hidden = !hidden;
			p++;
			continue;
		case ATTR_BOLD: case ATTR_BLINK: case ATTR_BEEP: case ATTR_RESET:
		case ATTR_REVERSE: case ATTR_ITALICS: case ATTR_STRIKETHROUGH:
		case ATTR_UNDERLINE:
			p++;
			continue;
		}
		if (!hidden)
		{
			g_string_append_len (out, (const char *) p, mbl);
			n++;
		}
		p += mbl;
	}
	return g_string_free (out, FALSE);
}

/* ------------------------------------------------------------------ popup */

/* When the popup moves or closes, X fills the part of HexChat's window it
 * uncovers with that window's background until HexChat repaints it a moment
 * later. GTK2 child widgets have no X windows of their own, so that is the
 * toplevel's background: the GTK theme colour, light grey in most themes,
 * which flashes as grey boxes along the popup's edges. With no background X
 * leaves the popup's last pixels there instead, and HexChat paints over them.
 * So the toplevel has no background while the popup is open. */
static GtkWidget *bg_top;

static void
bg_restore (void)
{
	if (!bg_top)
		return;
	if (bg_top->window)
		gtk_style_set_background (bg_top->style, bg_top->window, GTK_STATE_NORMAL);
	g_object_remove_weak_pointer (G_OBJECT (bg_top), (gpointer *) &bg_top);
	bg_top = NULL;
}

static void
bg_off (GtkWidget *top)
{
	if (top == bg_top || !top->window)
		return;
	bg_restore ();
	gdk_window_set_back_pixmap (top->window, NULL, FALSE);
	bg_top = top;
	g_object_add_weak_pointer (G_OBJECT (bg_top), (gpointer *) &bg_top);
}

static gboolean popup_frozen;   /* debug captures: ignore hide requests */

static void
popup_hide (void)
{
	if (popup_frozen)
		return;
	if (popup)
		gtk_widget_hide (popup);
	bg_restore ();   /* after the hide, so the area it uncovers isn't filled either */
	last_ent = NULL;
	last_off = -1;
}

/* a * (1 - t) + b * t */
static GdkColor
mix (const GdkColor *a, const GdkColor *b, double t)
{
	GdkColor c;
	c.pixel = 0;
	c.red = a->red + (b->red - a->red) * t;
	c.green = a->green + (b->green - a->green) * t;
	c.blue = a->blue + (b->blue - a->blue) * t;
	return c;
}

static double
luminance (const GdkColor *c)
{
	return (0.2126 * c->red + 0.7152 * c->green + 0.0722 * c->blue) / 65535.0;
}

static void
to_hex (char out[8], const GdkColor *c)
{
	g_snprintf (out, 8, "#%02x%02x%02x", c->red >> 8, c->green >> 8, c->blue >> 8);
}

/* Read the chat window's colours. If they changed, cached popups are stale. */
static void
update_colors (GtkXText *xt)
{
	const GdkColor *fg = &xt->palette[XTEXT_FG], *bg = &xt->palette[XTEXT_BG];
	const GdkColor *blue = &xt->palette[12];   /* mIRC colour 12, light blue */
	GdkColor dim = mix (fg, bg, 0.45);
	double lb = luminance (bg), la = luminance (blue);
	char d[8], a[8];

	to_hex (d, &dim);
	/* use the palette's blue only if it is readable on this background */
	if ((MAX (la, lb) + 0.05) / (MIN (la, lb) + 0.05) >= 3.0)
		to_hex (a, blue);
	else
	{
		GdkColor acc = mix (fg, bg, 0.25);
		to_hex (a, &acc);
	}
	if (strcmp (d, col_dim) || strcmp (a, col_accent))
	{
		strcpy (col_dim, d);
		strcpy (col_accent, a);
		cache_clear ();
	}
}

static void
popup_show (GtkWidget *w, const char *markup, int root_x, int root_y)
{
	GtkXText *xt = (GtkXText *) w;
	GtkRequisition req;
	GdkScreen *screen;
	GdkColor border;
	int sw, sh, x, y;

	if (!popup)
	{
		popup = gtk_window_new (GTK_WINDOW_POPUP);
		gtk_container_set_border_width (GTK_CONTAINER (popup), 1);   /* the border */
		GtkWidget *pad;
		popup_box = gtk_event_box_new ();
		/* padding goes around the label, not in it: GTK2 wraps a label's text
		 * at its full width, so label padding would push text past the edge */
		pad = gtk_alignment_new (0, 0, 1, 1);
		gtk_alignment_set_padding (GTK_ALIGNMENT (pad), 8, 8, 10, 10);
		popup_label = gtk_label_new (NULL);
		gtk_misc_set_alignment (GTK_MISC (popup_label), 0, 0);
		gtk_container_add (GTK_CONTAINER (pad), popup_label);
		gtk_container_add (GTK_CONTAINER (popup_box), pad);
		gtk_container_add (GTK_CONTAINER (popup), popup_box);
		gtk_widget_show_all (popup_box);
	}

	bg_off (gtk_widget_get_toplevel (w));

	/* match the chat window: its background, text colour and font */
	border = mix (&xt->palette[XTEXT_FG], &xt->palette[XTEXT_BG], 0.6);
	gtk_widget_modify_bg (popup, GTK_STATE_NORMAL, &border);
	gtk_widget_modify_bg (popup_box, GTK_STATE_NORMAL, &xt->palette[XTEXT_BG]);
	gtk_widget_modify_fg (popup_label, GTK_STATE_NORMAL, &xt->palette[XTEXT_FG]);
	if (xt->font && xt->font->font)
		gtk_widget_modify_font (popup_label, xt->font->font);

	/* Natural size first. Only wrap if that is too wide: a GTK2 label with
	 * wrapping limits always asks for the full maximum width. */
	gtk_label_set_line_wrap (GTK_LABEL (popup_label), FALSE);
	gtk_widget_set_size_request (popup_label, -1, -1);
	gtk_label_set_markup (GTK_LABEL (popup_label), markup);
	{
		GtkRequisition lr;
		PangoFontMetrics *fm = pango_context_get_metrics (
			gtk_widget_get_pango_context (popup_label),
			popup_label->style->font_desc, NULL);
		int max_w = PANGO_PIXELS (pango_font_metrics_get_approximate_char_width (fm)) * POPUP_MAX_CHARS;
		pango_font_metrics_unref (fm);
		gtk_widget_size_request (popup_label, &lr);
		if (lr.width > max_w)
		{
			gtk_label_set_line_wrap (GTK_LABEL (popup_label), TRUE);
			gtk_widget_set_size_request (popup_label, max_w, -1);
		}
	}
	/* GTK2 windows grow but never shrink on their own: ask for the minimum,
	 * and the window becomes exactly as big as the label needs. */
	gtk_window_resize (GTK_WINDOW (popup), 1, 1);
	gtk_widget_size_request (popup, &req);
	DBG ("popup %dx%d\n", req.width, req.height);

	screen = gdk_screen_get_default ();
	sw = gdk_screen_get_width (screen);
	sh = gdk_screen_get_height (screen);
	x = root_x + 16;
	y = root_y + 20;
	if (x + req.width > sw) x = MAX (0, sw - req.width);
	if (y + req.height > sh) y = MAX (0, root_y - req.height - 8);
	gtk_window_move (GTK_WINDOW (popup), x, y);
	gtk_widget_show (popup);
}

/* --------------------------------------------------------------- lookup */

static Hook *
hook_for (GObject *obj)
{
	GSList *l;
	for (l = hooks; l; l = l->next)
		if (((Hook *) l->data)->obj == obj)
			return l->data;
	return NULL;
}

/* --------------------------------------------------------- dictionary */

static void
append_escaped (GString *s, const char *text, gssize len)
{
	char *e = g_markup_escape_text (text, len);
	g_string_append (s, e);
	g_free (e);
}

/* Append up to max items of a \x1f-separated list, joined by sep. */
static void
append_list (GString *s, const char *list, int max, const char *sep)
{
	char **items = g_strsplit (list, "\x1f", -1);
	int i;
	for (i = 0; items[i] && i < max; i++)
	{
		if (i)
			g_string_append (s, sep);
		append_escaped (s, items[i], -1);
	}
	if (items[i])
		g_string_append (s, sep), g_string_append (s, "…");
	g_strfreev (items);
}

static void
append_result (GString *s, const JResult *r)
{
	char **senses = g_strsplit (r->senses, "\x1e", -1);
	char *last_pos = NULL;
	int i;

	g_string_append (s, "<span size=\"large\"><b>");
	if (*r->kanji)
	{
		append_list (s, r->kanji, MAX_FORMS, "、");
		g_string_append (s, "</b></span>  【");
		append_list (s, r->readings, MAX_FORMS, "、");
		g_string_append (s, "】");
	}
	else
	{
		append_list (s, r->readings, MAX_FORMS, "、");
		g_string_append (s, "</b></span>");
	}
	if (r->reason)
	{
		g_string_append_printf (s, "  <span foreground=\"%s\"><i>&lt; ", col_dim);
		append_escaped (s, r->reason, -1);
		g_string_append (s, "</i></span>");
	}

	for (i = 0; senses[i] && i < MAX_SENSES; i++)
	{
		char **f = g_strsplit (senses[i], "\x1d", 3);   /* pos, misc, glosses */
		const char *pos = f[0] ? f[0] : "", *misc = f[1] ? f[1] : "", *gl = f[2] ? f[2] : "";
		gsize glen = strlen (gl);

		g_string_append (s, "\n");
		if (senses[1])
			g_string_append_printf (s, "<b>%d</b> ", i + 1);
		/* part of speech only when it changes, as in rikaikun */
		if (*pos && (!last_pos || strcmp (pos, last_pos)))
		{
			g_string_append_printf (s, "<span foreground=\"%s\"><small>(", col_accent);
			append_escaped (s, pos, -1);
			g_string_append (s, ")</small></span> ");
		}
		if (*misc)
		{
			g_string_append_printf (s, "<span foreground=\"%s\"><small>[", col_dim);
			append_escaped (s, misc, -1);
			g_string_append (s, "]</small></span> ");
		}
		if (glen > MAX_GLOSS_BYTES)
		{
			/* cut at a character boundary */
			const char *cut = g_utf8_find_prev_char (gl, gl + MAX_GLOSS_BYTES);
			append_escaped (s, gl, cut - gl);
			g_string_append (s, "…");
		}
		else
			append_escaped (s, gl, -1);
		g_free (last_pos);
		last_pos = g_strdup (pos);
		g_strfreev (f);
	}
	if (senses[i])
		g_string_append_printf (s, "\n<span foreground=\"%s\"><small>(+%d more)</small></span>",
		                        col_dim, g_strv_length (senses) - i);
	g_free (last_pos);
	g_strfreev (senses);
}

/* Pango markup for the dictionary entries matching the start of text, or NULL. */
static char *
lookup_markup (const char *text)
{
	GString *s;
	GPtrArray *res;
	int mb;
	guint i;

	res = jdict_lookup (dict, text, MAX_RESULTS, &mb);
	if (!res->len)
	{
		jdict_results_free (res);
		return NULL;
	}
	s = g_string_new (NULL);
	for (i = 0; i < res->len; i++)
	{
		if (i)
			g_string_append (s, "\n\n");
		append_result (s, res->pdata[i]);
	}
	jdict_results_free (res);
	return g_string_free (s, FALSE);
}

static void
cache_clear (void)
{
	g_free (cache_text);
	g_free (cache_markup);
	cache_text = cache_markup = NULL;
}

static char *
dict_dir (void)
{
	return g_build_filename (hexchat_get_info (ph, "configdir"), "jhover", NULL);
}

static void
dict_load (gboolean verbose)
{
	GError *err = NULL;
	char *dir = dict_dir ();

	jdict_close (dict);
	cache_clear ();
	dict = jdict_open (dir, &err);
	if (!dict)
	{
		hexchat_printf (ph, PNAME ": no dictionary in %s (%s). The popup will only show "
		                "characters. See the README for how to build it.", dir, err->message);
		g_error_free (err);
	}
	else if (verbose)
		hexchat_printf (ph, PNAME ": dictionary loaded from %s", dir);
	g_free (dir);
}

/* Hit-test at widget coords (x, y). Returns a newly allocated description, or NULL. */
static char *
describe_at (GtkWidget *w, int x, int y, textentry **ent_out, int *off_out)
{
	GtkXText *xtext = (GtkXText *) w;
	Hook *h = hook_for (G_OBJECT (w));
	textentry *ent;
	int off = -1;
	gunichar ch;
	char *ahead, *ch_esc, *ahead_esc, *markup, utf[8];
	int ulen;

	if (!struct_ok || !h || !xtext->font || !xtext->font->font)
		return NULL;

	pango_layout_set_font_description (h->layout, xtext->font->font);
	ent = xt_find_char (xtext, h->layout, x, y, &off);
	if (!ent)
		return NULL;

	ch = g_utf8_get_char_validated ((const char *) ent->str + off, ent->str_len - off);
	if (ch == (gunichar) -1 || ch == (gunichar) -2 || ch < 0x20 || g_unichar_isspace (ch))
		return NULL;

	if (ent_out) *ent_out = ent;
	if (off_out) *off_out = off;

	ahead = visible_text_from (ent, off, LOOKAHEAD_CHARS);

	if (dict)
	{
		update_colors (xtext);
		/* the same text under the pointer gives the same popup */
		if (cache_text && !strcmp (cache_text, ahead))
		{
			g_free (ahead);
			return cache_markup ? g_strdup (cache_markup) : NULL;
		}
		g_free (cache_text);
		g_free (cache_markup);
		cache_text = ahead;
		cache_markup = lookup_markup (ahead);
		return cache_markup ? g_strdup (cache_markup) : NULL;
	}

	/* no dictionary: show the character, as in the first proof of concept */
	ulen = g_unichar_to_utf8 (ch, utf);
	utf[ulen] = 0;
	ch_esc = g_markup_escape_text (utf, -1);
	ahead_esc = g_markup_escape_text (ahead, -1);
	markup = g_strdup_printf ("<span size=\"xx-large\">%s</span>   <tt>U+%04X</tt>\n"
	                          "<small>lookup text:</small> %s",
	                          ch_esc, ch, ahead_esc);
	g_free (ahead);
	g_free (ch_esc);
	g_free (ahead_esc);
	return markup;
}

static void
lookup_at_pointer (GtkWidget *w)
{
	int x, y, rx, ry, off = -1;
	GdkModifierType mask;
	textentry *ent = NULL;
	char *markup;

	if (!w->window)
		return;
	gdk_window_get_pointer (w->window, &x, &y, &mask);
	if (!(mask & GDK_SHIFT_MASK) || x < 0 || y < 0 ||
	    x >= w->allocation.width || y >= w->allocation.height)
	{
		popup_hide ();
		return;
	}

	markup = describe_at (w, x, y, &ent, &off);
	if (!markup)
	{
		popup_hide ();
		return;
	}

	gdk_display_get_pointer (gdk_display_get_default (), NULL, &rx, &ry, NULL);
	if (ent != last_ent || off != last_off)
	{
		last_ent = ent;
		last_off = off;
		if (echo_mode)
		{
			char *ahead = visible_text_from (ent, off, LOOKAHEAD_CHARS);
			hexchat_printf (ph, PNAME ": x=%d y=%d -> %s", x, y, ahead);
			g_free (ahead);
		}
	}
	popup_show (w, markup, rx, ry);
	g_free (markup);
}

/* ------------------------------------------------------------ GTK signals */

static gboolean
on_motion (GtkWidget *w, GdkEventMotion *ev, gpointer data)
{
	if (ev->state & GDK_SHIFT_MASK)
		lookup_at_pointer (w);
	else if (popup && gtk_widget_get_visible (popup))
		popup_hide ();
	return FALSE;   /* let HexChat handle it too */
}

static gboolean
on_leave (GtkWidget *w, GdkEventCrossing *ev, gpointer data)
{
	popup_hide ();
	return FALSE;
}

/* Shift pressed while the pointer is already still over text. */
static gboolean
on_key_press (GtkWidget *top, GdkEventKey *ev, gpointer data)
{
	GSList *l;
	if (ev->keyval != GDK_Shift_L && ev->keyval != GDK_Shift_R)
		return FALSE;
	for (l = hooks; l; l = l->next)
	{
		Hook *h = l->data;
		GtkWidget *w = GTK_WIDGET (h->obj);
		int x, y;
		if (!h->layout || gtk_widget_get_toplevel (w) != top || !w->window ||
		    !gtk_widget_get_mapped (w))
			continue;
		gdk_window_get_pointer (w->window, &x, &y, NULL);
		if (x >= 0 && y >= 0 && x < w->allocation.width && y < w->allocation.height)
		{
			/* the mask from get_pointer may not include Shift yet; treat it as held */
			char *markup = describe_at (w, x, y, &last_ent, &last_off);
			if (markup)
			{
				int rx, ry;
				gdk_display_get_pointer (gdk_display_get_default (), NULL, &rx, &ry, NULL);
				popup_show (w, markup, rx, ry);
				g_free (markup);
			}
			break;
		}
	}
	return FALSE;
}

static gboolean
on_key_release (GtkWidget *top, GdkEventKey *ev, gpointer data)
{
	if (ev->keyval == GDK_Shift_L || ev->keyval == GDK_Shift_R)
		popup_hide ();
	return FALSE;
}

static gboolean
on_focus_out (GtkWidget *top, GdkEventFocus *ev, gpointer data)
{
	popup_hide ();
	return FALSE;
}

/* ------------------------------------------------------ attaching to widgets */

static void
hook_free (Hook *h, gboolean disconnect)
{
	int i;
	if (disconnect)
	{
		for (i = 0; i < 3; i++)
			if (h->ids[i])
				g_signal_handler_disconnect (h->obj, h->ids[i]);
	}
	if (h->layout)
		g_object_unref (h->layout);
	g_free (h);
}

static void
on_obj_finalized (gpointer data, GObject *where_the_object_was)
{
	Hook *h = data;
	hooks = g_slist_remove (hooks, h);
	h->obj = NULL;
	if (last_ent && h->layout)
		popup_hide ();
	hook_free (h, FALSE);
}

static Hook *
hook_new (GObject *obj)
{
	Hook *h = g_new0 (Hook, 1);
	h->obj = obj;
	g_object_weak_ref (obj, on_obj_finalized, h);
	hooks = g_slist_prepend (hooks, h);
	return h;
}

static void
attach_xtext (GtkWidget *w)
{
	Hook *h;
	GtkWidget *top;

	if (hook_for (G_OBJECT (w)))
		return;
	h = hook_new (G_OBJECT (w));
	h->layout = gtk_widget_create_pango_layout (w, NULL);
	h->ids[0] = g_signal_connect (w, "motion-notify-event", G_CALLBACK (on_motion), NULL);
	h->ids[1] = g_signal_connect (w, "leave-notify-event", G_CALLBACK (on_leave), NULL);

	top = gtk_widget_get_toplevel (w);
	if (GTK_IS_WINDOW (top) && !hook_for (G_OBJECT (top)))
	{
		Hook *t = hook_new (G_OBJECT (top));
		t->ids[0] = g_signal_connect (top, "key-press-event", G_CALLBACK (on_key_press), NULL);
		t->ids[1] = g_signal_connect (top, "key-release-event", G_CALLBACK (on_key_release), NULL);
		t->ids[2] = g_signal_connect (top, "focus-out-event", G_CALLBACK (on_focus_out), NULL);
	}
}

static void
find_xtexts (GtkWidget *w, gpointer data)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE (w, xtext_type))
		attach_xtext (w);
	else if (GTK_IS_CONTAINER (w))
		gtk_container_forall (GTK_CONTAINER (w), find_xtexts, data);
}

/* The hit-testing code is copied from HexChat 2.16.2, so the running HexChat
 * must report that version (distro builds keep it; a suffix like "2.16.2-dirty"
 * is fine, "2.16.20" is not). */
static gboolean
check_version (void)
{
	const char *v = hexchat_get_info (ph, "version");
	size_t n = strlen (HEXCHAT_TARGET);
	return v && !strncmp (v, HEXCHAT_TARGET, n) && !g_ascii_isdigit (v[n]) && v[n] != '.';
}

/* Struct layout must match the running HexChat, or we would read garbage. */
static gboolean
check_struct (void)
{
	GTypeQuery q;
	static gboolean warned;

	if (struct_ok)
		return TRUE;
	if (!version_ok)
		return FALSE;
	xtext_type = g_type_from_name ("GtkXText");
	if (!xtext_type)
		return FALSE;   /* no chat widget created yet; try again later */
	g_type_query (xtext_type, &q);
	if (q.instance_size != sizeof (GtkXText))
	{
		if (!warned)
			hexchat_printf (ph, PNAME ": GtkXText is %u bytes but this plugin expects %u. "
			                "It was built for HexChat 2.16.2; not attaching.",
			                q.instance_size, (guint) sizeof (GtkXText));
		warned = TRUE;
		return FALSE;
	}
	struct_ok = TRUE;
	return TRUE;
}

/* Windows and tabs come and go; look for new chat widgets every couple of seconds. */
static int
scan_cb (void *userdata)
{
	GList *tops, *l;
	if (!check_struct ())
		return 1;
	tops = gtk_window_list_toplevels ();
	for (l = tops; l; l = l->next)
		if (l->data != popup)
			find_xtexts (GTK_WIDGET (l->data), NULL);
	g_list_free (tops);
	return 1;
}

/* ---------------------------------------------------------------- command */

static GtkWidget *
current_xtext (void)
{
	GSList *l;
	GtkWidget *top = (GtkWidget *) (void *) hexchat_get_info (ph, "gtkwin_ptr");
	for (l = hooks; l; l = l->next)
	{
		Hook *h = l->data;
		if (h->layout && gtk_widget_get_toplevel (GTK_WIDGET (h->obj)) == top &&
		    gtk_widget_get_mapped (GTK_WIDGET (h->obj)))
			return GTK_WIDGET (h->obj);
	}
	return NULL;
}

#ifdef JHOVER_DEBUG
/* /jhover sweep state: moves the popup along a line from the main loop */
static struct {
	GtkWidget *w;
	int fx, fy, ox, oy, step;
	gboolean active;
} sweep;

static gboolean
sweep_step (gpointer data)
{
	GtkWidget *top = gtk_widget_get_toplevel (sweep.w);
	int x = sweep.fx + (sweep.step % 40) * 6, tx, ty;
	char *m;

	if (sweep.step++ == 80)
	{
		popup_frozen = FALSE;
		popup_hide ();
		sweep.active = FALSE;
		DBG ("sweep: done\n");
		return FALSE;
	}
	if ((m = describe_at (sweep.w, x, sweep.fy, NULL, NULL)))
	{
		gtk_widget_translate_coordinates (sweep.w, top, x, sweep.fy, &tx, &ty);
		popup_show (sweep.w, m, sweep.ox + tx, sweep.oy + ty);
		g_free (m);
	}
	return TRUE;
}

static gboolean
sweep_start (gpointer data)
{
	popup_frozen = TRUE;
	g_timeout_add (30, sweep_step, NULL);
	return FALSE;
}

/* Finds the first visible place where text starts; *fx, *fy get a point
 * inside its first character in widget pixels, or -1 if it isn't on screen. */
static void
find_on_screen (GtkWidget *w, Hook *h, const char *text, int *fx, int *fy)
{
	GtkXText *xt = (GtkXText *) w;
	long want = g_utf8_strlen (text, -1);
	int x, y;

	*fx = *fy = -1;
	pango_layout_set_font_description (h->layout, xt->font->font);
	for (y = xt->fontsize / 2; y < w->allocation.height && *fx < 0; y += xt->fontsize)
		for (x = 0; x < w->allocation.width && *fx < 0; x += 3)
		{
			int off;
			textentry *e = xt_find_char (xt, h->layout, x, y, &off);
			if (e)
			{
				char *t = visible_text_from (e, off, want);
				if (!strcmp (t, text))
					*fx = x + 5, *fy = y;
				g_free (t);
			}
		}
}
#endif

static int
cmd_cb (char *word[], char *word_eol[], void *userdata)
{
	const char *sub = word[2];

	if (!g_ascii_strcasecmp (sub, "lookup") && *word_eol[3])
	{
		/* /jhover lookup 食べなかった — print what the popup would show */
		GPtrArray *res;
		int mb;
		guint i;
		if (!dict)
		{
			hexchat_print (ph, PNAME ": no dictionary loaded");
			return HEXCHAT_EAT_ALL;
		}
		res = jdict_lookup (dict, word_eol[3], MAX_RESULTS, &mb);
		hexchat_printf (ph, PNAME ": %s (%d results, matched %d chars)", word_eol[3],
		                res->len, (int) g_utf8_strlen (word_eol[3], mb));
		for (i = 0; i < res->len; i++)
		{
			JResult *r = res->pdata[i];
			char *k = g_strdelimit (g_strdup (*r->kanji ? r->kanji : r->readings), "\x1f", ',');
			char *rd = g_strdelimit (g_strdup (r->readings), "\x1f", ',');
			/* glosses of the first sense: after the second \x1d, before \x1e */
			const char *se = r->senses + strcspn (r->senses, "\x1e");
			const char *g1 = memchr (r->senses, '\x1d', se - r->senses);
			const char *g2 = g1 ? memchr (g1 + 1, '\x1d', se - g1 - 1) : NULL;
			char *first = g2 ? g_strndup (g2 + 1, se - g2 - 1) : g_strdup ("");
			hexchat_printf (ph, "  %s [%s]%s%s%s  %s", k, rd, r->reason ? " (< " : "",
			                r->reason ? r->reason : "", r->reason ? ")" : "", first);
			DBG ("lookup %s -> %s [%s] %s\n", word_eol[3], k, rd, r->reason ? r->reason : "");
			g_free (k); g_free (rd); g_free (first);
		}
		jdict_results_free (res);
	}
	else if (!g_ascii_strcasecmp (sub, "reload"))
		dict_load (TRUE);
	else if (!g_ascii_strcasecmp (sub, "echo"))
	{
		echo_mode = !echo_mode;
		hexchat_printf (ph, PNAME ": echo %s", echo_mode ? "on" : "off");
	}
	else if (!g_ascii_strcasecmp (sub, "at") && *word[3] && *word[4])
	{
		/* /jhover at X Y — hit-test at widget coordinates without the mouse */
		GtkWidget *w;
		textentry *ent = NULL;
		int off = -1;
		char *m;

		scan_cb (NULL);
		w = current_xtext ();
		if (!w)
		{
			hexchat_print (ph, PNAME ": no chat widget found");
			return HEXCHAT_EAT_ALL;
		}
		m = describe_at (w, atoi (word[3]), atoi (word[4]), &ent, &off);
		if (m)
		{
			char *ahead = visible_text_from (ent, off, LOOKAHEAD_CHARS);
			hexchat_printf (ph, PNAME ": (%s,%s) -> byte %d: %s", word[3], word[4], off, ahead);
			DBG ("at %s %s -> byte %d: %s\n", word[3], word[4], off, ahead);
			DBG ("markup: %s\n", m);
#ifdef JHOVER_DEBUG
			popup_show (w, m, 100, 100);   /* logs the popup size */
			{
				GError *perr = NULL;
				if (pango_parse_markup (m, -1, 0, NULL, NULL, NULL, &perr))
					DBG ("markup OK\n");
				else
				{
					DBG ("markup INVALID: %s\n", perr->message);
					g_error_free (perr);
				}
			}
#endif
			g_free (ahead);
			g_free (m);
		}
		else
		{
			hexchat_printf (ph, PNAME ": (%s,%s) -> no text", word[3], word[4]);
			DBG ("at %s %s -> no text\n", word[3], word[4]);
		}
	}
#ifdef JHOVER_DEBUG
	else if (!g_ascii_strcasecmp (sub, "shot") && *word[3])
	{
		/* save the chat widget as PNG (works where X screenshots don't, e.g. XWayland) */
		GtkWidget *w = current_xtext ();
		GdkPixbuf *pb;
		if (w && w->window &&
		    (pb = gdk_pixbuf_get_from_drawable (NULL, w->window, NULL, 0, 0, 0, 0,
		                                        w->allocation.width, w->allocation.height)))
		{
			gdk_pixbuf_save (pb, word[3], "png", NULL, NULL);
			g_object_unref (pb);
			DBG ("shot %s %dx%d\n", word[3], w->allocation.width, w->allocation.height);
		}
	}
	else if (!g_ascii_strcasecmp (sub, "popshot") && *word[5])
	{
		/* /jhover popshot X Y FILE: show the popup for (X, Y) and save it as PNG */
		GtkWidget *w = current_xtext ();
		GdkPixbuf *pb;
		char *m = w ? describe_at (w, atoi (word[3]), atoi (word[4]), NULL, NULL) : NULL;
		int n;
		if (m)
		{
			popup_show (w, m, 50, 50);
			for (n = 0; n < 50 && gtk_events_pending (); n++)
				gtk_main_iteration_do (FALSE);
			gdk_window_process_all_updates ();
			pb = gdk_pixbuf_get_from_drawable (NULL, popup->window, NULL, 0, 0, 0, 0,
			                                   popup->allocation.width, popup->allocation.height);
			if (pb)
			{
				gdk_pixbuf_save (pb, word[5], "png", NULL, NULL);
				g_object_unref (pb);
			}
			DBG ("popshot %s %dx%d\n", word[5], popup->allocation.width, popup->allocation.height);
			g_free (m);
		}
	}
	else if (!g_ascii_strcasecmp (sub, "cover") && *word[3] && *word[4])
	{
		/* /jhover cover TEXT FILE: point at the first visible place where TEXT
		 * starts and save the HexChat window with the popup and a pointer drawn in.
		 * Renders offscreen, so other windows on the screen never end up in it. */
		GtkWidget *w = current_xtext (), *top;
		Hook *h = w ? hook_for (G_OBJECT (w)) : NULL;
		int fx = -1, fy = -1, tx, ty, px, py, n;
		GdkPixmap *pm;
		GdkPixbuf *win, *pop, *cur;
		GdkCursor *cursor;
		char *m;

		if (!h || !struct_ok)
			return HEXCHAT_EAT_ALL;
		find_on_screen (w, h, word[3], &fx, &fy);
		top = gtk_widget_get_toplevel (w);
		pm = gtk_widget_get_snapshot (top, NULL);
		win = gdk_pixbuf_get_from_drawable (NULL, pm, gtk_widget_get_colormap (top), 0, 0, 0, 0,
		                                    top->allocation.width, top->allocation.height);
		g_object_unref (pm);

		if (fx < 0 || !(m = describe_at (w, fx, fy, NULL, NULL)))
		{
			/* save the plain window so you can see what was on screen */
			gdk_pixbuf_save (win, word[4], "png", NULL, NULL);
			g_object_unref (win);
			DBG ("cover: %s not found on screen (saved the window without a popup)\n", word[3]);
			return HEXCHAT_EAT_ALL;
		}

		/* the popup appearing under the pointer makes the chat report a
		 * leave event, which would close it before the capture */
		popup_frozen = TRUE;
		popup_show (w, m, 0, 0);
		for (n = 0; n < 50 && gtk_events_pending (); n++)
			gtk_main_iteration_do (FALSE);
		pm = gtk_widget_get_snapshot (popup, NULL);
		popup_frozen = FALSE;
		pop = gdk_pixbuf_get_from_drawable (NULL, pm, gtk_widget_get_colormap (popup), 0, 0, 0, 0,
		                                    popup->allocation.width, popup->allocation.height);
		g_object_unref (pm);
		popup_hide ();

		/* place the popup as it would be on screen, relative to the pointer */
		gtk_widget_translate_coordinates (w, top, fx, fy, &tx, &ty);
		px = tx + 16;
		py = ty + 20;
		if (px + gdk_pixbuf_get_width (pop) > gdk_pixbuf_get_width (win))
			px = MAX (0, gdk_pixbuf_get_width (win) - gdk_pixbuf_get_width (pop) - 8);
		if (py + gdk_pixbuf_get_height (pop) > gdk_pixbuf_get_height (win))
			py = MAX (0, ty - gdk_pixbuf_get_height (pop) - 8);
		gdk_pixbuf_copy_area (pop, 0, 0, MIN (gdk_pixbuf_get_width (pop), gdk_pixbuf_get_width (win) - px),
		                      MIN (gdk_pixbuf_get_height (pop), gdk_pixbuf_get_height (win) - py),
		                      win, px, py);

		/* the theme's arrow pointer, with its hotspot on the hovered character */
		cursor = gdk_cursor_new (GDK_LEFT_PTR);
		cur = gdk_cursor_get_image (cursor);
		if (cur)
		{
			const char *hx = gdk_pixbuf_get_option (cur, "x_hot"), *hy = gdk_pixbuf_get_option (cur, "y_hot");
			int cx = tx - (hx ? atoi (hx) : 0), cy = ty - (hy ? atoi (hy) : 0);
			int cw = MIN (gdk_pixbuf_get_width (cur), gdk_pixbuf_get_width (win) - cx);
			int ch = MIN (gdk_pixbuf_get_height (cur), gdk_pixbuf_get_height (win) - cy);
			gdk_pixbuf_composite (cur, win, cx, cy, cw, ch, cx, cy, 1, 1, GDK_INTERP_NEAREST, 255);
			g_object_unref (cur);
		}
		gdk_cursor_unref (cursor);

		gdk_pixbuf_save (win, word[4], "png", NULL, NULL);
		DBG ("cover %s: pointer at %d,%d, window %dx%d, popup %dx%d at %d,%d, cursor %s\n", word[4],
		     tx, ty, gdk_pixbuf_get_width (win), gdk_pixbuf_get_height (win),
		     gdk_pixbuf_get_width (pop), gdk_pixbuf_get_height (pop), px, py, cur ? "yes" : "no");
		g_object_unref (win);
		g_object_unref (pop);
		g_free (m);
	}
	else if (!g_ascii_strcasecmp (sub, "sweep") && *word[3] && *word[4])
	{
		/* /jhover sweep TEXT FILE: writes "W H X Y" (the HexChat window on the
		 * screen) to FILE, waits 1.5 s so a screen recorder can start, then moves
		 * the popup along the line where TEXT starts, 6 pixels every 30 ms like
		 * a moving pointer, twice. Runs from HexChat's own main loop, so redraws
		 * happen as they do with a real pointer. */
		GtkWidget *w = current_xtext (), *top;
		Hook *h = w ? hook_for (G_OBJECT (w)) : NULL;
		char *info;

		if (!h || !struct_ok || sweep.active)
			return HEXCHAT_EAT_ALL;
		memset (&sweep, 0, sizeof sweep);
		find_on_screen (w, h, word[3], &sweep.fx, &sweep.fy);
		if (sweep.fx < 0)
		{
			DBG ("sweep: %s not found on screen\n", word[3]);
			return HEXCHAT_EAT_ALL;
		}
		sweep.w = w;
		sweep.active = TRUE;
		top = gtk_widget_get_toplevel (w);
		gdk_window_get_origin (top->window, &sweep.ox, &sweep.oy);
		info = g_strdup_printf ("%d %d %d %d\n", top->allocation.width, top->allocation.height,
		                        sweep.ox, sweep.oy);
		g_file_set_contents (word[4], info, -1, NULL);
		g_free (info);
		g_timeout_add (1500, sweep_start, NULL);
	}
	else if (!g_ascii_strcasecmp (sub, "resize") && *word[4])
	{
		/* /jhover resize W H: size the main window (for staging screenshots) */
		GtkWidget *w = current_xtext ();
		if (w)
		{
			/* Fixed-size windows float in tiling window managers (xmonad decides
			 * when the window is mapped, hence hide/show). */
			GtkWidget *top = gtk_widget_get_toplevel (w);
			gtk_widget_hide (top);
			gtk_window_unmaximize (GTK_WINDOW (top));
			gtk_window_set_resizable (GTK_WINDOW (top), FALSE);
			gtk_widget_set_size_request (top, atoi (word[3]), atoi (word[4]));
			gtk_window_resize (GTK_WINDOW (top), atoi (word[3]), atoi (word[4]));
			gtk_widget_show (top);
		}
	}
	else if (!g_ascii_strcasecmp (sub, "check"))
	{
		/* compare our per-char widths with the line widths HexChat computed itself */
		GtkWidget *w = current_xtext ();
		GtkXText *xt = (GtkXText *) w;
		Hook *h = w ? hook_for (G_OBJECT (w)) : NULL;
		textentry *ent;
		if (!h || !struct_ok)
			return HEXCHAT_EAT_ALL;
		pango_layout_set_font_description (h->layout, xt->font->font);
		DBG ("check fontsize=%d space_width=%d buf_indent=%d pixel_offset=%d adj=%.0f page=%.0f\n",
		     xt->fontsize, xt->space_width, xt->buffer->indent, xt->pixel_offset,
		     xt->adj->value, xt->adj->page_size);
		for (ent = xt->buffer->text_first; ent; ent = ent->next)
		{
			GSList *l;
			int sum = 0;
			for (l = ent->slp; l; l = l->next)
			{
				offlen_t *m = l->data;
				const guchar *p = ent->str + m->off, *e = p + m->len;
				while (p < e)
				{
					sum += char_width (h->layout, p, charlen (p), m->emph);
					p += charlen (p);
				}
			}
			DBG ("check line indent=%d sublines=%u hexchat_width=%d ours=%d %s\n",
			     ent->indent, g_slist_length (ent->sublines), ent->str_width, sum,
			     sum == ent->str_width ? "OK" : "MISMATCH");
		}
	}
#endif
	else
	{
		scan_cb (NULL);
		hexchat_printf (ph, PNAME ": %s, %d hooked objects, dictionary %s. "
		                "Hold Shift and point at text. Commands: /jhover lookup TEXT, "
		                "/jhover reload, /jhover echo, /jhover at X Y",
		                struct_ok ? "active" : "NOT active", g_slist_length (hooks),
		                dict ? "loaded" : "NOT loaded");
	}
	return HEXCHAT_EAT_ALL;
}

/* ------------------------------------------------------------- plugin API */

void
hexchat_plugin_get_info (char **name, char **desc, char **version, void **reserved)
{
	*name = PNAME;
	*desc = PDESC;
	*version = PVERSION;
}

int
hexchat_plugin_init (hexchat_plugin *plugin_handle, char **plugin_name,
                     char **plugin_desc, char **plugin_version, char *arg)
{
	ph = plugin_handle;
	*plugin_name = PNAME;
	*plugin_desc = PDESC;
	*plugin_version = PVERSION;

	version_ok = check_version ();
	if (!version_ok)
		hexchat_printf (ph, PNAME ": built for HexChat " HEXCHAT_TARGET " but this is %s; not attaching.",
		                hexchat_get_info (ph, "version"));
	init_attr_lists ();
	dict_load (FALSE);
	cmd_hook = hexchat_hook_command (ph, "JHOVER", HEXCHAT_PRI_NORM, cmd_cb,
	                                 "JHOVER [lookup TEXT | reload | echo | at X Y]", NULL);
	scan_hook = hexchat_hook_timer (ph, 2000, scan_cb, NULL);
	scan_cb (NULL);

	hexchat_printf (ph, PNAME " %s loaded%s.", PVERSION,
	                !version_ok ? " but inactive" :
	                struct_ok ? ". Hold Shift and point at chat text" : " (waiting for chat widget)");
	return 1;
}

int
hexchat_plugin_deinit (void)
{
	int i;
	while (hooks)
	{
		Hook *h = hooks->data;
		hooks = g_slist_delete_link (hooks, hooks);
		g_object_weak_unref (h->obj, on_obj_finalized, h);
		hook_free (h, TRUE);
	}
	if (popup)
	{
		gtk_widget_destroy (popup);
		popup = NULL;
	}
	bg_restore ();
	for (i = 0; i < 4; i++)
		pango_attr_list_unref (attr_lists[i]);
	cache_clear ();
	jdict_close (dict);
	dict = NULL;
	jdict_shutdown ();
	hexchat_print (ph, PNAME " unloaded");
	return 1;
}
