/* jhover dictionary: see dict.h. */

#include <string.h>
#include <stdlib.h>
#include "dict.h"

#define MAX_PREFIX_CHARS 20
#define MAX_CANDIDATES 400

struct JDict {
	GMappedFile *dat_file, *idx_file;
	const char *dat, *idx;
	gsize dat_len, idx_len;
};

/* ------------------------------------------------------------ deinflection */

typedef struct {
	const char *from, *to;
	int in;           /* the inflected form must be one of these types */
	int out;          /* type of the result */
	const char *reason;
	int bonus;        /* specific irregular rules outrank generic ones */
} Rule;

static GArray *rules;   /* of Rule; strings below are static or owned by rule_strings */
static GPtrArray *rule_strings;

static void
add_rule_bonus (const char *from, const char *to, int in, int out, const char *reason, int bonus)
{
	Rule r = { from, to, in, out, reason, bonus };
	g_array_append_val (rules, r);
}

static void
add_rule (const char *from, const char *to, int in, int out, const char *reason)
{
	add_rule_bonus (from, to, in, out, reason, 0);
}

static const char *
own (char *s)
{
	g_ptr_array_add (rule_strings, s);
	return s;
}

/* Suffixes shared by several verb classes, attached to a stem row. */
enum { ROW_A, ROW_I, ROW_E, ROW_O, ROW_TE, ROW_TA };
typedef struct {
	int row;
	const char *suffix;
	int in;
	const char *reason;
} Template;

static const Template godan_templates[] = {
	{ ROW_A, "ない", JT_ADJ_I, "negative" },
	{ ROW_A, "ず", JT_INIT, "-zu" },
	{ ROW_A, "ぬ", JT_INIT, "negative" },
	{ ROW_A, "れる", JT_V1, "passive" },
	{ ROW_A, "せる", JT_V1, "causative" },
	{ ROW_A, "す", JT_V5, "causative" },
	{ ROW_I, "ます", JT_INIT, "polite" },
	{ ROW_I, "ました", JT_INIT, "polite past" },
	{ ROW_I, "ません", JT_INIT, "polite negative" },
	{ ROW_I, "ませんでした", JT_INIT, "polite past negative" },
	{ ROW_I, "ましょう", JT_INIT, "polite volitional" },
	{ ROW_I, "まして", JT_TE, "polite -te" },
	{ ROW_I, "たい", JT_ADJ_I, "want" },
	{ ROW_I, "なさい", JT_INIT, "polite imperative" },
	{ ROW_I, "そう", JT_INIT, "seemingly" },
	{ ROW_I, "ながら", JT_INIT, "while" },
	{ ROW_I, "", JT_INIT, "masu stem" },
	{ ROW_E, "る", JT_V1, "potential" },
	{ ROW_E, "", JT_INIT, "imperative" },
	{ ROW_E, "ば", JT_INIT, "-ba" },
	{ ROW_O, "う", JT_INIT, "volitional" },
	{ ROW_TE, "", JT_TE, "-te" },
	{ ROW_TA, "", JT_INIT, "past" },
	{ ROW_TA, "ら", JT_INIT, "-tara" },
	{ ROW_TA, "り", JT_INIT, "-tari" },
};

/* dictionary ending, then the a/i/e/o rows and te/ta forms */
static const char *const godan_rows[][7] = {
	{ "う", "わ", "い", "え", "お", "って", "った" },
	{ "く", "か", "き", "け", "こ", "いて", "いた" },
	{ "ぐ", "が", "ぎ", "げ", "ご", "いで", "いだ" },
	{ "す", "さ", "し", "せ", "そ", "して", "した" },
	{ "つ", "た", "ち", "て", "と", "って", "った" },
	{ "ぬ", "な", "に", "ね", "の", "んで", "んだ" },
	{ "ぶ", "ば", "び", "べ", "ぼ", "んで", "んだ" },
	{ "む", "ま", "み", "め", "も", "んで", "んだ" },
	{ "る", "ら", "り", "れ", "ろ", "って", "った" },
};

/* Ichidan: everything is attached straight to the stem (食べ-). */
static const Template ichidan[] = {
	{ 0, "ない", JT_ADJ_I, "negative" },
	{ 0, "ず", JT_INIT, "-zu" },
	{ 0, "ぬ", JT_INIT, "negative" },
	{ 0, "られる", JT_V1, "passive or potential" },
	{ 0, "れる", JT_V1, "potential (colloquial)" },
	{ 0, "させる", JT_V1, "causative" },
	{ 0, "さす", JT_V5, "causative" },
	{ 0, "ます", JT_INIT, "polite" },
	{ 0, "ました", JT_INIT, "polite past" },
	{ 0, "ません", JT_INIT, "polite negative" },
	{ 0, "ませんでした", JT_INIT, "polite past negative" },
	{ 0, "ましょう", JT_INIT, "polite volitional" },
	{ 0, "まして", JT_TE, "polite -te" },
	{ 0, "たい", JT_ADJ_I, "want" },
	{ 0, "なさい", JT_INIT, "polite imperative" },
	{ 0, "そう", JT_INIT, "seemingly" },
	{ 0, "ながら", JT_INIT, "while" },
	{ 0, "", JT_INIT, "masu stem" },
	{ 0, "ろ", JT_INIT, "imperative" },
	{ 0, "よ", JT_INIT, "imperative" },
	{ 0, "れば", JT_INIT, "-ba" },
	{ 0, "よう", JT_INIT, "volitional" },
	{ 0, "て", JT_TE, "-te" },
	{ 0, "た", JT_INIT, "past" },
	{ 0, "たら", JT_INIT, "-tara" },
	{ 0, "たり", JT_INIT, "-tari" },
};

/* する and 来る: full irregular forms. */
typedef struct {
	const char *from;
	int in;
	const char *reason;
} Irregular;

static const Irregular suru[] = {
	{ "しない", JT_ADJ_I, "negative" },
	{ "せず", JT_INIT, "-zu" },
	{ "される", JT_V1, "passive" },
	{ "させる", JT_V1, "causative" },
	{ "できる", JT_V1, "potential" },
	{ "します", JT_INIT, "polite" },
	{ "しました", JT_INIT, "polite past" },
	{ "しません", JT_INIT, "polite negative" },
	{ "しませんでした", JT_INIT, "polite past negative" },
	{ "しましょう", JT_INIT, "polite volitional" },
	{ "しまして", JT_TE, "polite -te" },
	{ "したい", JT_ADJ_I, "want" },
	{ "しなさい", JT_INIT, "polite imperative" },
	{ "しそう", JT_INIT, "seemingly" },
	{ "しながら", JT_INIT, "while" },
	{ "しろ", JT_INIT, "imperative" },
	{ "せよ", JT_INIT, "imperative" },
	{ "すれば", JT_INIT, "-ba" },
	{ "しよう", JT_INIT, "volitional" },
	{ "して", JT_TE, "-te" },
	{ "した", JT_INIT, "past" },
	{ "したら", JT_INIT, "-tara" },
	{ "したり", JT_INIT, "-tari" },
};

/* 来る; "*" is replaced by こ/き/く in kana and 来 in kanji. */
typedef struct {
	const char *kana_stem;
	const char *suffix;
	int in;
	const char *reason;
} KuruForm;

static const KuruForm kuru[] = {
	{ "こ", "ない", JT_ADJ_I, "negative" },
	{ "こ", "ず", JT_INIT, "-zu" },
	{ "こ", "られる", JT_V1, "passive or potential" },
	{ "こ", "れる", JT_V1, "potential (colloquial)" },
	{ "こ", "させる", JT_V1, "causative" },
	{ "き", "ます", JT_INIT, "polite" },
	{ "き", "ました", JT_INIT, "polite past" },
	{ "き", "ません", JT_INIT, "polite negative" },
	{ "き", "ませんでした", JT_INIT, "polite past negative" },
	{ "き", "ましょう", JT_INIT, "polite volitional" },
	{ "き", "たい", JT_ADJ_I, "want" },
	{ "き", "なさい", JT_INIT, "polite imperative" },
	{ "き", "そう", JT_INIT, "seemingly" },
	{ "き", "て", JT_TE, "-te" },
	{ "き", "た", JT_INIT, "past" },
	{ "き", "たら", JT_INIT, "-tara" },
	{ "き", "たり", JT_INIT, "-tari" },
	{ "こ", "よう", JT_INIT, "volitional" },
	{ "こ", "い", JT_INIT, "imperative" },
	{ "く", "れば", JT_INIT, "-ba" },
};

static const Irregular adj_i[] = {
	{ "く", JT_INIT, "adverb" },
	{ "くて", JT_TE, "-te" },
	{ "かった", JT_INIT, "past" },
	{ "かったら", JT_INIT, "-tara" },
	{ "かったり", JT_INIT, "-tari" },
	{ "くない", JT_ADJ_I, "negative" },
	{ "ければ", JT_INIT, "-ba" },
	{ "けりゃ", JT_INIT, "-ba (colloquial)" },
	{ "きゃ", JT_INIT, "-ba (colloquial)" },
	{ "さ", JT_INIT, "noun" },
	{ "そう", JT_INIT, "seemingly" },
	{ "すぎる", JT_V1, "too much" },
	{ "かろう", JT_INIT, "volitional" },
};

/* Auxiliaries that attach to the te-form: 書いている -> 書いて. */
typedef struct {
	const char *from, *to;
	int in;
	const char *reason;
} TeAux;

static const TeAux te_aux[] = {
	{ "ている", "て", JT_V1, "-te iru" },
	{ "てる", "て", JT_V1, "-te iru" },
	{ "でいる", "で", JT_V1, "-te iru" },
	{ "でる", "で", JT_V1, "-te iru" },
	{ "ておく", "て", JT_V5, "-te oku" },
	{ "とく", "て", JT_V5, "-te oku" },
	{ "でおく", "で", JT_V5, "-te oku" },
	{ "どく", "で", JT_V5, "-te oku" },
	{ "てしまう", "て", JT_V5, "-te shimau" },
	{ "ちゃう", "て", JT_V5, "-te shimau" },
	{ "でしまう", "で", JT_V5, "-te shimau" },
	{ "じゃう", "で", JT_V5, "-te shimau" },
	{ "てある", "て", JT_V5, "-te aru" },
	{ "である", "で", JT_V5, "-te aru" },
	{ "ていく", "て", JT_V5, "-te iku" },
	{ "てく", "て", JT_V5, "-te iku" },
	{ "でいく", "で", JT_V5, "-te iku" },
	{ "てくる", "て", JT_VK, "-te kuru" },
	{ "でくる", "で", JT_VK, "-te kuru" },
};

static void
init_rules (void)
{
	guint i, j;

	if (rules)
		return;
	rules = g_array_new (FALSE, FALSE, sizeof (Rule));
	rule_strings = g_ptr_array_new_with_free_func (g_free);

	for (i = 0; i < G_N_ELEMENTS (godan_rows); i++)
		for (j = 0; j < G_N_ELEMENTS (godan_templates); j++)
		{
			const Template *t = &godan_templates[j];
			const char *row = godan_rows[i][1 + t->row];
			add_rule (own (g_strconcat (row, t->suffix, NULL)), godan_rows[i][0],
			          t->in, JT_V5, t->reason);
		}
	/* 行く is irregular in the te/ta forms */
	add_rule_bonus ("いって", "いく", JT_TE, JT_V5, "-te", 1);
	add_rule_bonus ("行って", "行く", JT_TE, JT_V5, "-te", 1);
	add_rule_bonus ("いった", "いく", JT_INIT, JT_V5, "past", 1);
	add_rule_bonus ("行った", "行く", JT_INIT, JT_V5, "past", 1);
	add_rule_bonus ("いったら", "いく", JT_INIT, JT_V5, "-tara", 1);
	add_rule_bonus ("行ったら", "行く", JT_INIT, JT_V5, "-tara", 1);

	for (j = 0; j < G_N_ELEMENTS (ichidan); j++)
		add_rule (ichidan[j].suffix, "る", ichidan[j].in, JT_V1, ichidan[j].reason);

	for (j = 0; j < G_N_ELEMENTS (suru); j++)
		add_rule (suru[j].from, "する", suru[j].in, JT_VS, suru[j].reason);

	for (j = 0; j < G_N_ELEMENTS (kuru); j++)
	{
		add_rule (own (g_strconcat (kuru[j].kana_stem, kuru[j].suffix, NULL)), "くる",
		          kuru[j].in, JT_VK, kuru[j].reason);
		add_rule (own (g_strconcat ("来", kuru[j].suffix, NULL)), "来る",
		          kuru[j].in, JT_VK, kuru[j].reason);
	}

	for (j = 0; j < G_N_ELEMENTS (adj_i); j++)
		add_rule (adj_i[j].from, "い", adj_i[j].in, JT_ADJ_I, adj_i[j].reason);

	for (j = 0; j < G_N_ELEMENTS (te_aux); j++)
		add_rule (te_aux[j].from, te_aux[j].to, te_aux[j].in, JT_TE, te_aux[j].reason);
}

void
jdict_shutdown (void)
{
	if (rules)
		g_array_free (rules, TRUE);
	if (rule_strings)
		g_ptr_array_free (rule_strings, TRUE);
	rules = NULL;
	rule_strings = NULL;
}

static void
candidate_free (gpointer p)
{
	JCandidate *c = p;
	g_free (c->word);
	g_free (c->reason);
	g_free (c);
}

GPtrArray *
jdict_deinflect (const char *word)
{
	GPtrArray *out = g_ptr_array_new_with_free_func (candidate_free);
	GHashTable *seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	JCandidate *c;
	guint i, r;

	init_rules ();
	c = g_new0 (JCandidate, 1);
	c->word = g_strdup (word);
	c->type = JT_ALL;
	g_ptr_array_add (out, c);

	for (i = 0; i < out->len && out->len < MAX_CANDIDATES; i++)
	{
		JCandidate *cur = out->pdata[i];
		size_t wlen = strlen (cur->word);

		for (r = 0; r < rules->len; r++)
		{
			const Rule *rule = &g_array_index (rules, Rule, r);
			size_t flen = strlen (rule->from);
			char *nw, *key;

			/* the stem may only be empty for whole irregular words (します -> する) */
			if (!(cur->type & rule->in) || flen > wlen ||
			    (flen == wlen && strlen (rule->to) < 6) ||
			    memcmp (cur->word + wlen - flen, rule->from, flen) != 0)
				continue;

			nw = g_malloc (wlen - flen + strlen (rule->to) + 1);
			memcpy (nw, cur->word, wlen - flen);
			strcpy (nw + wlen - flen, rule->to);

			key = g_strdup_printf ("%d:%s", rule->out, nw);
			if (g_hash_table_contains (seen, key))
			{
				g_free (key);
				g_free (nw);
				continue;
			}
			g_hash_table_add (seen, key);

			c = g_new0 (JCandidate, 1);
			c->word = nw;
			c->type = rule->out;
			c->bonus = cur->bonus + rule->bonus;
			c->reason = cur->reason ? g_strconcat (rule->reason, " < ", cur->reason, NULL)
			                        : g_strdup (rule->reason);
			g_ptr_array_add (out, c);
		}
	}
	g_hash_table_destroy (seen);
	return out;
}

/* ------------------------------------------------------------- dictionary */

JDict *
jdict_open (const char *dir, GError **err)
{
	JDict *d = g_new0 (JDict, 1);
	char *p;

	p = g_build_filename (dir, "jmdict.dat", NULL);
	d->dat_file = g_mapped_file_new (p, FALSE, err);
	g_free (p);
	if (!d->dat_file)
		goto fail;
	p = g_build_filename (dir, "jmdict.idx", NULL);
	d->idx_file = g_mapped_file_new (p, FALSE, err);
	g_free (p);
	if (!d->idx_file)
		goto fail;

	d->dat = g_mapped_file_get_contents (d->dat_file);
	d->dat_len = g_mapped_file_get_length (d->dat_file);
	d->idx = g_mapped_file_get_contents (d->idx_file);
	d->idx_len = g_mapped_file_get_length (d->idx_file);
	init_rules ();
	return d;

fail:
	jdict_close (d);
	return NULL;
}

void
jdict_close (JDict *d)
{
	if (!d)
		return;
	if (d->dat_file)
		g_mapped_file_unref (d->dat_file);
	if (d->idx_file)
		g_mapped_file_unref (d->idx_file);
	g_free (d);
}

static int
key_cmp (const char *line, const char *end, const char *key, size_t klen)
{
	const char *tab = memchr (line, '\t', end - line);
	size_t llen = tab ? (size_t) (tab - line) : (size_t) (end - line);
	int c = memcmp (line, key, MIN (llen, klen));
	if (c)
		return c;
	return (llen > klen) - (llen < klen);
}

/* Reads a decimal number from [*p, end), stopping at the first non-digit.
 * Saturates instead of overflowing. */
static guint64
read_num (const char **p, const char *end)
{
	guint64 n = 0;
	for (; *p < end && g_ascii_isdigit (**p); (*p)++)
		n = (n > (G_MAXUINT64 - 9) / 10) ? G_MAXUINT64 : n * 10 + (guint64) (**p - '0');
	return n;
}

/* Calls fn for every index line whose key equals key, with the entry's
 * offset in the dat file and the frequency rank of that particular form. */
static void
idx_find (JDict *d, const char *key, void (*fn) (gsize off, int rank, gpointer data), gpointer data)
{
	const char *base = d->idx, *end = d->idx + d->idx_len;
	size_t klen = strlen (key);
	gsize lo = 0, hi = d->idx_len;

	while (lo < hi)
	{
		gsize mid = lo + (hi - lo) / 2;
		const char *ls = base + mid, *le;
		while (ls > base && ls[-1] != '\n')
			ls--;
		le = memchr (ls, '\n', end - ls);
		if (!le)
			le = end;
		if (key_cmp (ls, le, key, klen) < 0)
			lo = (le - base) + 1;
		else
			hi = ls - base;
	}

	while (lo < d->idx_len)
	{
		const char *ls = base + lo, *le = memchr (ls, '\n', end - ls);
		if (!le)
			le = end;
		if (key_cmp (ls, le, key, klen) != 0)
			break;
		{
			/* "key \t offset \t rank"; parse only up to le, which may be the end of the file */
			const char *p = ls + klen;
			if (p < le && *p++ == '\t')
			{
				guint64 off = read_num (&p, le), rank = 999;
				if (p < le && *p++ == '\t')
					rank = MIN (read_num (&p, le), 999);
				fn ((gsize) MIN (off, G_MAXSIZE), (int) rank, data);
			}
		}
		lo = (le - base) + 1;
	}
}

/* Fold katakana to hiragana, the way the index keys were built.
 * Both are 3 bytes in UTF-8, so byte offsets stay the same. */
static char *
fold_kana (const char *s)
{
	GString *out = g_string_new (NULL);
	for (; *s; s = g_utf8_next_char (s))
	{
		gunichar c = g_utf8_get_char (s);
		if ((c >= 0x30A1 && c <= 0x30F6) || c == 0x30FD || c == 0x30FE)
			c -= 0x60;
		g_string_append_unichar (out, c);
	}
	return g_string_free (out, FALSE);
}

static gboolean
is_kana_only (const char *s)
{
	for (; *s; s = g_utf8_next_char (s))
	{
		gunichar c = g_utf8_get_char (s);
		if (!((c >= 0x3040 && c <= 0x309F) || c == 0x30FC))
			return FALSE;   /* prefix is already folded, so katakana shows up as hiragana */
	}
	return TRUE;
}

static void
result_free (gpointer p)
{
	JResult *r = p;
	g_free (r->kanji);
	g_free (r->readings);
	g_free (r->senses);
	g_free (r->reason);
	g_free (r);
}

void
jdict_results_free (GPtrArray *results)
{
	if (results)
		g_ptr_array_free (results, TRUE);
}

typedef struct {
	JDict *d;
	JCandidate *cand;
	int need_type;          /* 0 = any entry matches */
	gboolean kana_only;     /* the matched text has no kanji */
	int match_bytes;
	GHashTable *seen;       /* dat offsets already in results */
	GPtrArray *results;
} Search;

/* Move the form that matched (compared kana-folded) to the front of a \x1f list. */
static char *
matched_form_first (const char *list, const char *folded_key)
{
	char **items = g_strsplit (list, "\x1f", -1);
	char *out;
	int i, hit = -1;

	for (i = 0; items[i] && hit < 0; i++)
	{
		char *f = fold_kana (items[i]);
		if (!strcmp (f, folded_key))
			hit = i;
		g_free (f);
	}
	if (hit > 0)
	{
		char *tmp = items[hit];
		memmove (items + 1, items, hit * sizeof (char *));
		items[0] = tmp;
	}
	out = g_strjoinv ("\x1f", items);
	g_strfreev (items);
	return out;
}

static void
on_hit (gsize off, int form_rank, gpointer data)
{
	Search *s = data;
	const char *line, *end, *f[5];
	int i, type;
	JResult *r;

	if (off >= s->d->dat_len || g_hash_table_contains (s->seen, GSIZE_TO_POINTER (off + 1)))
		return;
	line = s->d->dat + off;
	end = memchr (line, '\n', s->d->dat_len - off);
	if (!end)
		end = s->d->dat + s->d->dat_len;

	/* split the five tab-separated fields */
	f[0] = line;
	for (i = 1; i < 5; i++)
	{
		const char *t = memchr (f[i - 1], '\t', end - f[i - 1]);
		if (!t)
			return;
		f[i] = t + 1;
	}
	type = atoi (f[2]);
	if (s->need_type && !(type & s->need_type))
		return;

	g_hash_table_add (s->seen, GSIZE_TO_POINTER (off + 1));
	r = g_new0 (JResult, 1);
	{
		char *k = g_strndup (f[0], f[1] - 1 - f[0]);
		char *rd = g_strndup (f[1], f[2] - 1 - f[1]);
		r->kanji = matched_form_first (k, s->cand->word);
		r->readings = matched_form_first (rd, s->cand->word);
		g_free (k);
		g_free (rd);
	}
	r->rank = form_rank;    /* how common the form that matched is, not the whole entry */
	r->senses = g_strndup (f[4], end - f[4]);
	r->reason = g_strdup (s->cand->reason);
	r->sort_key = r->rank - 1000 * s->cand->bonus;
	/* Kana text matching a word normally written in kanji is probably a
	 * different word: しない is "don't", not 市内. */
	if (s->kana_only && *r->kanji && !strstr (r->senses, "\x1duk") && !strstr (r->senses, ",uk"))
		r->sort_key += 500;
	r->match_bytes = s->match_bytes;
	g_ptr_array_add (s->results, r);
}

static int
result_cmp (gconstpointer a, gconstpointer b)
{
	const JResult *x = *(JResult * const *) a, *y = *(JResult * const *) b;
	if (x->match_bytes != y->match_bytes)
		return y->match_bytes - x->match_bytes;
	gboolean xc = x->sort_key <= 49, yc = y->sort_key <= 49;
	if (xc != yc)
		return xc ? -1 : 1;                 /* common words first */
	if ((x->reason == NULL) != (y->reason == NULL))
		return x->reason ? 1 : -1;          /* then exact before deinflected */
	return x->sort_key - y->sort_key;       /* then by frequency */
}

GPtrArray *
jdict_lookup (JDict *d, const char *text, int max_results, int *match_bytes)
{
	GPtrArray *results = g_ptr_array_new_with_free_func (result_free);
	GHashTable *seen = g_hash_table_new (g_direct_hash, g_direct_equal);
	const char *valid_end;
	char *folded;
	const char *cut[MAX_PREFIX_CHARS + 1];
	int n = 0, len;

	if (match_bytes)
		*match_bytes = 0;

	/* Only look at the valid UTF-8 at the start: the code below steps through
	 * the text a character at a time and would run past a cut-off one. */
	g_utf8_validate (text, -1, &valid_end);
	{
		char *valid = g_strndup (text, valid_end - text);
		folded = fold_kana (valid);
		g_free (valid);
	}

	/* character boundaries of the first MAX_PREFIX_CHARS characters */
	{
		const char *p = folded;
		while (*p && n < MAX_PREFIX_CHARS)
		{
			p = g_utf8_next_char (p);
			cut[++n] = p;
		}
	}

	for (len = n; len >= 1 && (int) results->len < max_results; len--)
	{
		int bytes = cut[len] - folded;
		char *prefix = g_strndup (folded, bytes);
		GPtrArray *cands = jdict_deinflect (prefix);
		GPtrArray *found = g_ptr_array_new_with_free_func (result_free);
		gboolean kana_only = is_kana_only (prefix);
		guint i;

		for (i = 0; i < cands->len; i++)
		{
			JCandidate *c = cands->pdata[i];
			Search s = { d, c, c->type == JT_ALL ? 0 : c->type, kana_only, bytes, seen, found };
			size_t wl = strlen (c->word);

			idx_find (d, c->word, on_hit, &s);

			/* 勉強する -> the noun 勉強 marked as taking する */
			if ((c->type & JT_VS) && wl > strlen ("する") &&
			    strcmp (c->word + wl - strlen ("する"), "する") == 0)
			{
				char *stem = g_strndup (c->word, wl - strlen ("する"));
				JCandidate sc = { stem, JT_VS_NOUN,
				                  c->reason ? g_strconcat ("suru < ", c->reason, NULL) : g_strdup ("suru"),
				                  c->bonus };
				Search s2 = { d, &sc, JT_VS_NOUN, kana_only, bytes, seen, found };
				idx_find (d, stem, on_hit, &s2);
				g_free (sc.reason);
				g_free (stem);
			}
		}
		g_ptr_array_sort (found, result_cmp);
		for (i = 0; i < found->len; i++)
			g_ptr_array_add (results, found->pdata[i]);
		g_ptr_array_set_free_func (found, NULL);
		g_ptr_array_free (found, TRUE);
		g_ptr_array_free (cands, TRUE);
		g_free (prefix);

		if (match_bytes && *match_bytes == 0 && results->len > 0)
			*match_bytes = bytes;
	}

	if ((int) results->len > max_results)
		g_ptr_array_set_size (results, max_results);
	g_hash_table_destroy (seen);
	g_free (folded);
	return results;
}
