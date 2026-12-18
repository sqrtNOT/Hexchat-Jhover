/* jhover dictionary: JMdict lookup with rikaikun-style longest match and deinflection.
 * Uses GLib only, so it can be tested outside HexChat. */
#ifndef JHOVER_DICT_H
#define JHOVER_DICT_H

#include <glib.h>

/* Word types (must match tools/build_dict.py). */
enum {
	JT_V1 = 1,        /* ichidan verb */
	JT_V5 = 2,        /* godan verb */
	JT_ADJ_I = 4,     /* i-adjective */
	JT_VK = 8,        /* 来る */
	JT_VS = 16,       /* する and する verbs */
	JT_VS_NOUN = 32,  /* noun that takes する (dictionary only) */
	JT_TE = 64,       /* intermediate te-form (deinflector only) */
	JT_INIT = 128,    /* the text as written (deinflector only) */
	JT_ALL = 0xff
};

typedef struct JDict JDict;

typedef struct {
	char *kanji;      /* \x1f-separated, may be empty */
	char *readings;   /* \x1f-separated */
	char *senses;     /* \x1e-separated; each "pos \x1d misc \x1d glosses" */
	char *reason;     /* e.g. "negative < past", or NULL */
	int rank;         /* lower = more common */
	int match_bytes;  /* how much of the input text this entry covers */
	int sort_key;     /* rank adjusted for rule priority */
} JResult;

JDict *jdict_open (const char *dir, GError **err);
void jdict_close (JDict *d);

/* Longest-match lookup at the start of text. Returns JResult* (free with
 * jdict_results_free); *match_bytes gets the longest match length in bytes. */
GPtrArray *jdict_lookup (JDict *d, const char *text, int max_results, int *match_bytes);
void jdict_results_free (GPtrArray *results);

/* Exposed for testing: the deinflection candidates for a word. */
typedef struct {
	char *word;
	int type;
	char *reason;
	int bonus;
} JCandidate;
GPtrArray *jdict_deinflect (const char *word);

#endif
