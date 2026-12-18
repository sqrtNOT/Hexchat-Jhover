/* Command-line test for the dictionary code.
 *   jdict_cli DICTDIR TEXT...    look up each TEXT, print the results
 *   jdict_cli -d WORD            print deinflection candidates
 *   jdict_cli -t DICTDIR FILE    run test cases: lines "text<TAB>expected headword<TAB>expected match length (chars)"
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../dict.h"

static void
print_results (JDict *d, const char *text)
{
	int mb;
	guint i;
	GPtrArray *res = jdict_lookup (d, text, 6, &mb);
	printf ("%s  (match %d bytes)\n", text, mb);
	for (i = 0; i < res->len; i++)
	{
		JResult *r = res->pdata[i];
		char *k = g_strdelimit (g_strdup (r->kanji), "\x1f", ',');
		char *rd = g_strdelimit (g_strdup (r->readings), "\x1f", ',');
		char *s = g_strdelimit (g_strdup (r->senses), "\x1e\x1d", '|');
		if (strlen (s) > 70) strcpy (s + 67, "...");
		printf ("  [%d] %s [%s] rank=%d %s%s%s\n      %s\n", r->match_bytes, k, rd, r->rank,
		        r->reason ? "(" : "", r->reason ? r->reason : "", r->reason ? ")" : "", s);
		g_free (k); g_free (rd); g_free (s);
	}
	jdict_results_free (res);
}

/* Does the first result's kanji or reading list contain want? */
static gboolean
first_has (JResult *r, const char *want)
{
	char **parts[2] = { g_strsplit (r->kanji, "\x1f", -1), g_strsplit (r->readings, "\x1f", -1) };
	gboolean ok = FALSE;
	int i, j;
	for (j = 0; j < 2; j++)
	{
		for (i = 0; parts[j][i]; i++)
			if (!strcmp (parts[j][i], want))
				ok = TRUE;
		g_strfreev (parts[j]);
	}
	return ok;
}

static int
run_tests (JDict *d, const char *file)
{
	char *contents, **lines;
	int i, pass = 0, fail = 0;

	if (!g_file_get_contents (file, &contents, NULL, NULL))
		return 2;
	lines = g_strsplit (contents, "\n", -1);
	for (i = 0; lines[i]; i++)
	{
		char **f;
		int mb, want_chars, got_chars;
		GPtrArray *res;
		if (!*lines[i] || lines[i][0] == '#')
			continue;
		f = g_strsplit (lines[i], "\t", 3);
		if (!f[1] || !f[2]) { g_strfreev (f); continue; }
		want_chars = atoi (f[2]);
		res = jdict_lookup (d, f[0], 6, &mb);
		got_chars = g_utf8_strlen (f[0], mb);
		if (res->len && first_has (res->pdata[0], f[1]) && got_chars == want_chars)
			pass++;
		else
		{
			JResult *r = res->len ? res->pdata[0] : NULL;
			char *k = r ? g_strdelimit (g_strdup (r->kanji), "\x1f", ',') : g_strdup ("-");
			char *rd = r ? g_strdelimit (g_strdup (r->readings), "\x1f", ',') : g_strdup ("-");
			printf ("FAIL %s: want %s/%d, got %s [%s] /%d (%s)\n", f[0], f[1], want_chars,
			        k, rd, got_chars, r && r->reason ? r->reason : "");
			g_free (k); g_free (rd);
			fail++;
		}
		jdict_results_free (res);
		g_strfreev (f);
	}
	g_strfreev (lines);
	g_free (contents);
	printf ("%d passed, %d failed\n", pass, fail);
	return fail ? 1 : 0;
}

int
main (int argc, char **argv)
{
	JDict *d;
	GError *err = NULL;
	int i;

	if (argc >= 3 && !strcmp (argv[1], "-d"))
	{
		GPtrArray *c = jdict_deinflect (argv[2]);
		guint j;
		for (j = 0; j < c->len; j++)
		{
			JCandidate *x = c->pdata[j];
			printf ("%s type=%d %s\n", x->word, x->type, x->reason ? x->reason : "");
		}
		return 0;
	}
	if (argc >= 4 && !strcmp (argv[1], "-t"))
	{
		int rc;
		if (!(d = jdict_open (argv[2], &err)))
			return fprintf (stderr, "%s\n", err->message), 2;
		rc = run_tests (d, argv[3]);
		jdict_close (d);
		jdict_shutdown ();
		return rc;
	}
	if (argc < 3)
		return fprintf (stderr, "usage: jdict_cli DICTDIR TEXT...\n"), 2;
	if (!(d = jdict_open (argv[1], &err)))
		return fprintf (stderr, "%s\n", err->message), 2;
	for (i = 2; i < argc; i++)
		print_results (d, argv[i]);
	jdict_close (d);
	return 0;
}
