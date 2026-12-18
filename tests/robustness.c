/* Lookups on malformed dictionary files and input must not read out of bounds.
 * Builds tiny dictionaries in a temporary folder, so it needs no JMdict.
 *   robustness          exit status 0 if every check passes
 * Best run under AddressSanitizer or valgrind (make test-asan). */
#include <stdio.h>
#include <string.h>
#include <glib.h>
#include <glib/gstdio.h>
#include "../dict.h"

/* 食べる as an ichidan verb, at offset 0 of jmdict.dat */
static const char DAT[] = "食べる\tたべる\t1\t10\tv1\x1d\x1d" "eat\n";

static int failures;

static void
check (gboolean ok, const char *what)
{
	printf ("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		failures++;
}

/* Writes jmdict.dat and the given index into a new temporary folder. */
static char *
make_dict (const char *idx, gsize idx_len)
{
	char *dir = g_dir_make_tmp ("jhover-test-XXXXXX", NULL);
	char *p = g_build_filename (dir, "jmdict.dat", NULL);
	g_file_set_contents (p, DAT, -1, NULL);
	g_free (p);
	p = g_build_filename (dir, "jmdict.idx", NULL);
	g_file_set_contents (p, idx, idx_len, NULL);
	g_free (p);
	return dir;
}

static void
remove_dict (char *dir)
{
	char *p = g_build_filename (dir, "jmdict.dat", NULL);
	g_unlink (p);
	g_free (p);
	p = g_build_filename (dir, "jmdict.idx", NULL);
	g_unlink (p);
	g_free (p);
	g_rmdir (dir);
	g_free (dir);
}

/* Looks text up (copied into a buffer of exactly len bytes plus the NUL, so
 * memory checkers catch reads past it) and returns the first reading, or NULL. */
static char *
first_reading (JDict *d, const char *text, gsize len, int *mb)
{
	char *buf = g_strndup (text, len);
	GPtrArray *res = jdict_lookup (d, buf, 5, mb);
	char *r = res->len ? g_strdup (((JResult *) res->pdata[0])->readings) : NULL;
	jdict_results_free (res);
	g_free (buf);
	return r;
}

int
main (void)
{
	GString *idx;
	char *dir, *r;
	JDict *d;
	int mb;

	setvbuf (stdout, NULL, _IOLBF, 0);   /* keep the passed checks visible if one crashes */

	/* 1. Index of exactly one page, last line without a newline. Before 0.3
	 *    reading its offset ran past the mapping and crashed. */
	idx = g_string_new (NULL);
	while (idx->len < 4096 - 200)
		g_string_append (idx, "aaaa\t999999\t999\n");   /* sorts before kana */
	g_string_append (idx, "たべる\t");
	while (idx->len < 4096)
		g_string_append_c (idx, '0');                   /* offset 000…0 = 0 */
	g_assert (idx->len == 4096);
	dir = make_dict (idx->str, idx->len);
	d = jdict_open (dir, NULL);
	r = first_reading (d, "たべた", strlen ("たべた"), &mb);
	check (r && !strcmp (r, "たべる") && mb == 9, "page-sized index without final newline");
	g_free (r);
	jdict_close (d);
	remove_dict (dir);
	g_string_free (idx, TRUE);

	/* 2. Last line has a key but no offset: it is skipped, not parsed. */
	dir = make_dict ("aaaa\t999999\t999\nたべる", strlen ("aaaa\t999999\t999\nたべる"));
	d = jdict_open (dir, NULL);
	r = first_reading (d, "たべる", strlen ("たべる"), &mb);
	check (!r && mb == 0, "index line without an offset is ignored");
	g_free (r);
	jdict_close (d);
	remove_dict (dir);

	/* 3. Offsets and ranks that don't fit, and offsets past the data file. */
	dir = make_dict ("たべる\t99999999999999999999999999\t99999999999999999999\n",
	                 strlen ("たべる\t99999999999999999999999999\t99999999999999999999\n"));
	d = jdict_open (dir, NULL);
	r = first_reading (d, "たべる", strlen ("たべる"), &mb);
	check (!r, "huge offset in the index is ignored");
	g_free (r);
	jdict_close (d);
	remove_dict (dir);

	/* 4. Text that ends in the middle of a character. */
	dir = make_dict ("たべる\t0\t10\n", strlen ("たべる\t0\t10\n"));
	d = jdict_open (dir, NULL);
	r = first_reading (d, "たべた\xe3\x81", strlen ("たべた") + 2, &mb);
	check (r && !strcmp (r, "たべる") && mb == 9, "text cut off mid-character");
	g_free (r);
	r = first_reading (d, "\xe3", 1, &mb);
	check (!r && mb == 0, "text that is only a cut-off character");
	g_free (r);
	r = first_reading (d, "た\xff\xfeべる", strlen ("た\xff\xfeべる"), &mb);
	check (!r && mb == 0, "invalid bytes stop the lookup");
	g_free (r);
	jdict_close (d);
	remove_dict (dir);

	/* 5. The rule tables can be freed and rebuilt (plugin unload, then load). */
	jdict_shutdown ();
	{
		GPtrArray *c = jdict_deinflect ("たべた");
		check (c->len > 1, "deinflection works again after jdict_shutdown");
		g_ptr_array_free (c, TRUE);
	}
	jdict_shutdown ();

	printf ("%s\n", failures ? "robustness: FAILED" : "robustness: all passed");
	return failures ? 1 : 0;
}
