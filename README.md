# jhover: hover dictionary for HexChat

Hold **Shift** and point at Japanese text in HexChat. A popup shows dictionary
entries for the longest word starting under the pointer, the way rikaikun and
Yomichan do. Conjugated forms are traced back to the dictionary form, for
example 食べられなかった → 食べる (< passive or potential < negative < past).
The popup uses the chat window's own colours and font.

![jhover showing 食べられなかった → 食べる in a HexChat channel](docs/cover.png)

Requires HexChat 2.16.2 on Linux (X11). At load time the plugin checks that
the running HexChat reports version 2.16.2 and that its chat widget has the
expected memory layout, and stays inactive if either doesn't match.

## Install

```
make dict       # downloads JMdict (~10 MB) and builds ~/.config/hexchat/jhover/
make install    # copies jhover.so to ~/.config/hexchat/addons/
```

Then in HexChat type `/load jhover.so`. HexChat also loads it automatically
from then on. If an older version is already loaded,
use `/reload jhover.so` instead. Without the dictionary the popup falls back to
showing the hovered character.

Building the plugin needs a C compiler and the GTK2 headers
(`sudo apt install build-essential libgtk2.0-dev`). `make dict` needs only
Python 3 and curl.

HexChat keeps the dictionary files memory-mapped while it runs, so don't copy
or edit `jmdict.dat` and `jmdict.idx` in place: HexChat would crash on the next
lookup. Write new files and rename them over the old ones, which is what
`make dict` does, then type `/jhover reload`.

## Commands

- `/jhover`: status (attached? dictionary loaded?).
- `/jhover lookup TEXT`: print the lookup results for TEXT in the chat.
- `/jhover reload`: reload the dictionary after `make dict`.
- `/jhover echo`: also print each new hovered position to the current tab.
- `/jhover at X Y`: hit-test at widget pixel coordinates, without the mouse.

## How the lookup works

`dict.c` (GLib only, no GTK):

1. Takes up to 20 characters from the pointer onwards and tries the longest
   prefix first, then shorter ones.
2. Deinflects each prefix with a rule table: godan, ichidan, する, 来る and
   i-adjectives; negative, past, polite, te-form, potential, passive,
   causative, volitional, -ba, -tara, want (たい); and te-form auxiliaries
   (ている/てる, てしまう/ちゃう, ておく/とく, …). Rules chain, so
   書いちゃった → 書いちゃう → 書いて → 書く. A candidate only counts if the
   dictionary entry has the matching part of speech.
3. Looks the candidates up with a binary search over a sorted, memory-mapped
   index, so the dictionary costs no load time and little memory.
4. Orders results by match length, then common words first, then exact
   matches before deinflected ones, then frequency. Frequency is taken from
   the spelling that matched (so 降る ranks as ふる, not as 下る). Kana text
   that matches a word normally written in kanji is ranked lower, so kana
   しない is "don't do", not 市内.

`make dict` runs `tools/build_dict.py`, which turns JMdict's XML into
`jmdict.dat` (one entry per line) and `jmdict.idx` (sorted keys). Katakana is
folded to hiragana in the index, so テスト and てすと both match.

## How the hover works

HexChat's plugin API has no hover events, so the plugin finds HexChat's chat
widget (`GtkXText`) in the GTK2 window tree, listens for mouse motion, and maps
the pointer to a character with a copy of HexChat's private hit-testing code.
It is built against the vendored HexChat 2.16.2 headers in
`third_party/hexchat/` (2.16.2 is the final release). At load time it checks
that HexChat reports version 2.16.2 and that `sizeof(GtkXText)` matches the
running HexChat, and refuses to attach if not. Because that code is adapted from HexChat, the plugin is
GPL-2.0-or-later.

## Tests

```
make dict       # the lookup cases need the real dictionary
make test       # robustness checks, then 52 lookup cases in tests/cases.tsv
make test-asan  # the same with AddressSanitizer and UBSan
```

`tests/robustness.c` builds tiny dictionaries of its own and checks that
malformed index files and cut-off UTF-8 input don't cause out-of-bounds reads.

`make jhover-debug.so` builds a version with extra commands for testing:
`/jhover check` compares glyph widths with HexChat's, `/jhover popshot` and
`/jhover cover` save the popup or the whole window as PNG, `/jhover sweep`
moves the popup along a line of text so a screen recorder can catch redraw
flicker, and everything is logged to stderr.

## Regenerating the cover image

```
make jhover-debug.so && tools/cover/make_cover.sh
```

This starts a throwaway HexChat with its own config folder (your real one is
untouched), connects it to `tools/cover/fake_ircd.py`, a scripted IRC server
on 127.0.0.1, and saves `docs/cover.png`. The colours come from
`tools/cover/colors.conf` (chat palette) and `tools/cover/gtkrc` (window
chrome), applied to that throwaway instance only. The window is rendered offscreen, so
nothing else on your screen ends up in the image. A HexChat window opens
briefly while it runs.

## Credits and licence

- Dictionary: [JMdict](https://www.edrdg.org/jmdict/j_jmdict.html), (c) the
  Electronic Dictionary Research and Development Group,
  [CC BY-SA 4.0](https://www.edrdg.org/edrdg/licence.html). It is downloaded
  by `make dict`, not included here.
- The hit-testing code and the headers in `third_party/hexchat/` come from
  [HexChat](https://github.com/hexchat/hexchat), GPL-2.0-or-later.
- jhover itself is GPL-2.0-or-later (see `LICENSE`).

## Ideas

- Underline the matched text in the chat while the popup is open.
- Kanji details (KANJIDIC) when no word matches.
- Configurable modifier key; key to cycle through results.
