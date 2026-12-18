# Needs GTK2 development headers (Debian/Ubuntu: libgtk2.0-dev).
# To build against headers elsewhere: make GTK_CFLAGS="-I..."
GTK_CFLAGS ?= $(shell pkg-config --cflags gtk+-2.0)
GLIB_CFLAGS ?= $(shell pkg-config --cflags glib-2.0)
GLIB_LIBS ?= $(shell pkg-config --libs glib-2.0)
CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations
HEXCHAT_DIR ?= $(HOME)/.config/hexchat
PLUGIN_DIR ?= $(HEXCHAT_DIR)/addons
DICT_DIR ?= $(HEXCHAT_DIR)/jhover
JMDICT_URL ?= https://www.edrdg.org/pub/Nihongo/JMdict_e.gz

SRC = jhover.c dict.c
HDR = dict.h third_party/hexchat/xtext.h third_party/hexchat/hexchat-plugin.h

# Symbols from GTK/GLib/Pango resolve against the copies already loaded in HexChat.
jhover.so: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -fPIC -shared -Ithird_party/hexchat $(GTK_CFLAGS) -o $@ $(SRC)

# Adds /jhover shot FILE and /jhover check, and logs to stderr.
jhover-debug.so: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -DJHOVER_DEBUG -fPIC -shared -Ithird_party/hexchat $(GTK_CFLAGS) -o $@ $(SRC)

# Write a new file and rename it over the old one: overwriting a plugin that
# HexChat has loaded in place could crash it.
install: jhover.so
	install -Dm644 jhover.so $(PLUGIN_DIR)/.jhover.so.new
	mv -f $(PLUGIN_DIR)/.jhover.so.new $(PLUGIN_DIR)/jhover.so

# Download JMdict and convert it into $(DICT_DIR).
build/JMdict_e.gz:
	mkdir -p build
	curl -fL --proto =https --tlsv1.2 -o $@.part $(JMDICT_URL) && mv $@.part $@

dict: build/JMdict_e.gz tools/build_dict.py
	python3 -I tools/build_dict.py build/JMdict_e.gz $(DICT_DIR)
	@echo "Now type /jhover reload in HexChat."

# Tests. The lookup cases need the dictionary (make dict first); the
# robustness checks build tiny dictionaries of their own.
build/jdict_cli: tests/jdict_cli.c dict.c dict.h
	mkdir -p build
	$(CC) $(CFLAGS) $(GLIB_CFLAGS) -o $@ tests/jdict_cli.c dict.c $(GLIB_LIBS)

build/robustness: tests/robustness.c dict.c dict.h
	mkdir -p build
	$(CC) $(CFLAGS) $(GLIB_CFLAGS) -o $@ tests/robustness.c dict.c $(GLIB_LIBS)

test: build/robustness build/jdict_cli
	build/robustness
	@test -f $(DICT_DIR)/jmdict.idx || { echo "No dictionary in $(DICT_DIR): run make dict first."; exit 1; }
	build/jdict_cli -t $(DICT_DIR) tests/cases.tsv

# The same tests with AddressSanitizer (out-of-bounds reads, leaks).
test-asan:
	$(MAKE) -B test CFLAGS="$(CFLAGS) -O1 -fsanitize=address,undefined -fno-omit-frame-pointer"

clean:
	rm -rf jhover.so jhover-debug.so build

.PHONY: install dict test test-asan clean
