# dental-frontdesk / FrontDesk PMS wrapper - build system
#
# Toolchain: MSYS2/gcc (POSIX layer: fork, poll, pipes), any Linux or macOS cc.
#
# Targets:
#   make            -> libfrontdesk.a, fd_tui, fd_seed and the other programs
#   make test       -> every test, side by side, with a guard on memory (tests/guard.c)
#   make seed       -> a made-up clinic day in demo.db (for a look around)
#   make run-tui    -> fd_tui --db frontdesk.db
#   make bench      -> latency/memory proof (0.1 ms interactive budget)
#   make diag-smoke -> radiograph engine smoke via the clinical bridge
#   make bundle     -> fd_unified.exe, one file for Windows
#   make dist       -> dist/: Windows, Linux and macOS packages (needs zig)
#   make clean      -> build products only, never a database

.DEFAULT_GOAL := all
CC       ?= gcc
# On MSYS2/Cygwin the default /bin/sh may resolve to a foreign shell (e.g.
# Git for Windows) whose msys-*.dll ABI mismatches our toolchain and crashes
# spawned binaries. Prefer the sh that ships next to $(CC) when present.
CC_DIR     := $(dir $(shell command -v $(CC) 2>/dev/null))
TOOLCHAIN_SH := $(wildcard $(CC_DIR)sh.exe)
ifneq ($(TOOLCHAIN_SH),)
SHELL := $(TOOLCHAIN_SH)
endif
CFLAGS   ?= -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
            -Wpedantic -Wconversion -Wshadow -Wdouble-promotion -Wformat=2 -Wno-format-nonliteral \
            -Wvla -Wwrite-strings -Wpointer-arith -g -O2 -MMD -MP -MT $@ -fstack-protector-strong
ifeq ($(shell uname -s),Darwin)
CFLAGS   += -D_DARWIN_C_SOURCE
endif
INCLUDES  = -Iinclude -Ithird_party/sqlite
BUILD     = build
SQLITE_C  = third_party/sqlite/sqlite3.c
# SQLite3 Multiple Ciphers 2.8.0 (MIT), SQLite 3.54.1 with encryption: fd_vault.h.
# preupdate: the plan shows old -> new values. The rest leaves out what no
# FrontDesk program uses (ChaCha20 has to stay, it does not compile without).
SQLITE_DEF = -DSQLITE_ENABLE_PREUPDATE_HOOK -DSQLITE_DEFAULT_WAL_SYNCHRONOUS=1 \
             -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_LOAD_EXTENSION \
             -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_OMIT_TRACE \
             -std=gnu17 -DCODEC_TYPE=CODEC_TYPE_AES256GCM \
             -DHAVE_CIPHER_AES_128_CBC=0 -DHAVE_CIPHER_AES_256_CBC=0 -DHAVE_CIPHER_SQLCIPHER=0 \
             -DHAVE_CIPHER_RC4=0 -DHAVE_CIPHER_ASCON128=0 -DHAVE_CIPHER_AEGIS=0

CORE_SRC = src/core/fd_types.c \
           src/core/fd_domain.c \
           src/core/fd_qr.c \
           src/core/fd_lang.c

STORE_SRC = src/storage/fd_sha256.c \
            src/storage/fd_vault.c \
            src/storage/sqlite_store.c
NET_SRC  = src/net/fd_protocol.c
CLIN_SRC = src/client/fd_clinical.c src/client/fd_dentcpu.c
CHAT_SRC = src/client/fd_chat.c src/client/fd_agent.c src/client/fd_net.c \
           src/client/fd_llm.c src/client/fd_json.c src/client/fd_pair.c \
           src/client/fd_files.c src/client/fd_work.c src/client/fd_doc.c src/client/fd_crypt.c src/client/fd_scan.c \
           src/client/fd_send.c
ASCII_SRC = src/tui/fd_ascii.c

# Python for the DentBank knowledge indexer. The WindowsApps python3 stub can
# trigger an interactive Python-Manager install flow under make's shell, so
# candidates are verified with a timeout-guarded "-c pass" before use; the
# known-good local install is preferred when present.
PY := $(shell for c in /c/Python314/python.exe python3 python; do \
      command -v $$c >/dev/null 2>&1 && \
      timeout 8 $$c -c "pass" >/dev/null 2>&1 && { echo $$c; break; }; \
    done)

# Native MinGW toolchain for the zero-dependency bundle launcher
MINGW_CC ?= /c/msys64/ucrt64/bin/gcc.exe

LIB_SRC  = $(CORE_SRC) $(STORE_SRC) $(NET_SRC) $(CLIN_SRC) $(CHAT_SRC) \
           $(ASCII_SRC)
LIB_OBJ  = $(patsubst %.c,$(BUILD)/%.o,$(LIB_SRC))

EXE_EXT  = $(shell $(CC) -dumpmachine | grep -qi mingw && echo .exe || echo)

# Windows programs: file names in UTF-8 (tools/utf8.manifest)
RES = $(if $(filter MSYS% MINGW% CYGWIN%,$(shell uname -s)),$(BUILD)/utf8.o)

# sqlite and the renderer need these on Linux; MSYS2 accepts them too.
# _Thread_local would need msys-gcc_s-seh-1.dll, which no user has: link it in.
# STRIP= on the command line keeps what gdb needs; it is four times the program.
STRIP  = -s
LDLIBS = $(RES) -lm -lpthread $(if $(RES),-static-libgcc) $(if $(filter Linux,$(shell uname -s)),-ldl) $(STRIP)

# CPU radiograph engine: optimised, and bound to the same weights hash and
# "untrained" flag that dentasm compiles in.
DNET_CFG = dentharness/config.inc
DNET_DEF = $(shell sed -n -e 's/^%define DNET_UNTRAINED *\([01]\).*/-DFD_DNET_UNTRAINED=\1/p' \
             -e 's/^%define DNET_SHA256 *\([0-9a-fx,]*\).*/-DFD_DNET_SHA256=\1/p' $(DNET_CFG) 2>/dev/null)
$(BUILD)/src/client/fd_dentcpu.o: CFLAGS += -O3 $(DNET_DEF)
$(BUILD)/src/client/fd_dentcpu.o $(BUILD)/test/src/client/fd_dentcpu.o: $(wildcard $(DNET_CFG))

all: $(BUILD)/libfrontdesk.a fd_tui$(EXE_EXT) \
     fd_seed$(EXE_EXT) fd_server$(EXE_EXT) fd_chat$(EXE_EXT) \
     fd_ascii$(EXE_EXT) fd_voice$(EXE_EXT) fd_host$(EXE_EXT) $(if $(RES),curl.exe)

# Windows' own curl cannot be told to insist on a quantum-safe connection.
curl.exe: third_party/curl/curl.exe
	cp $< $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

# Header dependency tracking: without this, editing a header leaves stale objects linked against the old layout.
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null) $(wildcard fd_*.d)

# Changes only when the options do: SQLite takes half a minute to compile.
$(BUILD)/sqlite.def: FORCE
	@mkdir -p $(dir $@)
	@echo '$(SQLITE_DEF)' | cmp -s - $@ || echo '$(SQLITE_DEF)' > $@

# SQLite amalgamation: compiled without strict warnings (vendored third-party).
$(BUILD)/sqlite3.o: $(SQLITE_C) $(BUILD)/sqlite.def
	@mkdir -p $(dir $@)
	$(CC) -O2 -g -w $(SQLITE_DEF) -Ithird_party/sqlite -c $< -o $@

$(BUILD)/utf8.o: tools/utf8.rc tools/utf8.manifest
	@mkdir -p $(dir $@)
	windres -I tools $< -o $@

$(BUILD)/libfrontdesk.a: $(LIB_OBJ) $(BUILD)/sqlite3.o $(RES)
	@rm -f $@ # ar would keep the files that are gone
	ar rcs $@ $(LIB_OBJ) $(BUILD)/sqlite3.o

fd_tui$(EXE_EXT): src/tui/fd_tui.c $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) -pthread $< $(BUILD)/libfrontdesk.a $(LDLIBS) -o $@

# Speech to text, a program of its own; it loads transcribe.cpp while running.
fd_voice$(EXE_EXT): src/client/fd_voice.c $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) -pthread $< $(BUILD)/libfrontdesk.a $(LDLIBS) \
	      $(if $(RES),-lwinmm) -o $@

# The models for other computers. Only this one contains Mbed TLS.
TLS     = third_party/mbedtls
TLS_INC = $(patsubst %,-isystem $(TLS)/%,. include library $(addprefix tf-psa-crypto/,include \
            core platform utilities dispatch extras drivers/builtin/include drivers/builtin/src)) \
          -DMBEDTLS_CONFIG_FILE='<fd_tls_config.h>' -DTF_PSA_CRYPTO_CONFIG_FILE='<fd_crypto_config.h>'
TLS_OBJ = $(patsubst %.c,$(BUILD)/%.o,$(shell find $(TLS) -name '*.c'))
$(TLS_OBJ): $(BUILD)/%.o: %.c $(TLS)/fd_tls_config.h $(TLS)/fd_crypto_config.h
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -D_GNU_SOURCE -O2 -g -w -MD -MP $(TLS_INC) -c $< -o $@

fd_host$(EXE_EXT): src/net/fd_host.c $(TLS_OBJ) $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) $(TLS_INC) -pthread $< $(TLS_OBJ) $(BUILD)/libfrontdesk.a \
	      $(LDLIBS) -o $@

# 3D companion, standalone.
fd_ascii$(EXE_EXT): src/tui/fd_ascii.c include/fd_ascii.h
	$(CC) $(CFLAGS) $(INCLUDES) -DFD_ASCII_MAIN $< -o $@ -lm

fd_seed$(EXE_EXT): src/app/fd_seed.c $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) $< $(BUILD)/libfrontdesk.a $(LDLIBS) -o $@

fd_server$(EXE_EXT): src/net/fd_server.c $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) $< $(BUILD)/libfrontdesk.a $(LDLIBS) -o $@

# LLM-chat CLI: library (fd_chat.o, already in libfrontdesk.a) + app/main.
fd_chat$(EXE_EXT): src/client/fd_chat_app.c $(BUILD)/libfrontdesk.a
	$(CC) $(CFLAGS) $(INCLUDES) $< $(BUILD)/libfrontdesk.a $(LDLIBS) -o $@

# All tests are one program, tests/guard.c: the same sources once more, with traps
# at array ends and overflows and with each block of memory at a locked page.
T       = fd_test$(EXE_EXT)
T_OBJ   = $(patsubst %.c,$(BUILD)/test/%.o,$(LIB_SRC) $(wildcard tests/*.c) \
            src/net/fd_host.c src/net/fd_server.c)
T_FLAGS = -g1 -Wno-conversion -Wno-sign-conversion -Wno-format-truncation -fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize=alignment \
          -fno-crossjumping $(RENAME)
RENAME  = $(foreach f,malloc calloc realloc free strdup strndup scandir sqlite3_open_v2,-D$(f)=guard_$(f))
$(BUILD)/test/tests/guard.o: RENAME =
$(BUILD)/test/src/client/fd_dentcpu.o: T_FLAGS += -O3 $(DNET_DEF)
$(BUILD)/test/src/net/fd_host.o: T_FLAGS += $(TLS_INC) -Dmain=fd_host_main
$(BUILD)/test/src/net/fd_server.o: T_FLAGS += -Dmain=fd_server_main
$(BUILD)/test/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(T_FLAGS) $(INCLUDES) -c $< -o $@

# KEEP=1 leaves the objects there, for one change after the other.
ifndef KEEP
.INTERMEDIATE: $(T_OBJ) $(BUILD)/test/lib.o
endif
# line numbers only of what is our own
$(BUILD)/test/lib.o: $(BUILD)/sqlite3.o $(TLS_OBJ)
	@mkdir -p $(dir $@)
	$(CC) -r -nostdlib $^ -o $@ && strip -g $@
$(T): STRIP = # the guard names the lines
$(T): $(T_OBJ) $(BUILD)/test/lib.o $(RES)
	$(CC) -pthread -fstack-protector-strong $(T_OBJ) $(BUILD)/test/lib.o $(LDLIBS) -o $@
	@$(if $(KEEP),true,rm -f $(T_OBJ) $(BUILD)/test/lib.o)

knowledge/knowledge.db:
	$(PY) tools/build_knowledge_index.py

# Each part has its own files, so they run side by side. The tests with all that
# they write stay below 10 MB, and nothing but the program is left of it.
PROGS = domain clinical chat agent work safety ascii tui host guard vault send
PARTS = $(PROGS:%=check-%) check-frames check-lan check-lang
test: all $(T) knowledge/knowledge.db
	@rm -rf $(BUILD)/run $(BUILD)/test/guard.txt; mkdir -p $(BUILD)/run
	@$(MAKE) --no-print-directory \
	         $(if $(findstring jobserver,$(MAKEFLAGS)),,-j$(words $(PARTS))) \
	         $(if $(filter output-sync,$(.FEATURES)),-O) $(PARTS)
	@! test -s $(BUILD)/test/guard.txt || { cat $(BUILD)/test/guard.txt; exit 1; }
	@k=$$(du -ck $(T) $(BUILD)/test $(BUILD)/run | tail -1 | cut -f1); rm -rf $(BUILD)/run; \
	 echo "tests and all they wrote: $$k KB"; test $$k -le 10240
	@echo "== ALL TESTS PASSED =="

$(PROGS:%=check-%): check-%: $(T)
	@mkdir -p $(BUILD)/run
	./$(T) $*
	@! test -e $(BUILD)/run/$*.unfinished || { echo "$*: crashed on the way"; exit 1; }

# one whole screen of the companion and of the front desk
check-frames:
	./fd_ascii$(EXE_EXT) --smoke 120 60 --frames 240 > $(BUILD)/run/ascii_smoke.ansi
	./fd_seed$(EXE_EXT) --db $(BUILD)/run/smoke.db --force
	./fd_tui$(EXE_EXT) --db $(BUILD)/run/smoke.db --smoke > $(BUILD)/run/tui_smoke.ansi

# every text on the screen has its Arabic
check-lang:
	$(PY) tools/check_lang.py
	$(PY) tools/check_map.py

check-lan:
	./fd_seed$(EXE_EXT) --db $(BUILD)/run/lan.db --force
	! ./$(T) fd_server --db $(BUILD)/run/lan.db --port 18787 2>/dev/null # not before somebody can sign in
	./$(T) lan --db $(BUILD)/run/lan.db
	./$(T) fd_server --db $(BUILD)/run/lan.db --port 18787 & \
	SRV=$$!; ./$(T) lan --db $(BUILD)/run/lan.db --port 18787; RC=$$?; \
	kill $$SRV 2>/dev/null; wait $$SRV 2>/dev/null; test ! -e $(BUILD)/run/lan.unfinished && exit $$RC

seed: fd_seed$(EXE_EXT)
	./fd_seed$(EXE_EXT) --db demo.db --force
	@echo "Look around with: ./fd_tui --db demo.db"

run-tui: fd_tui$(EXE_EXT)
	./fd_tui$(EXE_EXT) --db frontdesk.db

# Empirical latency/memory proof: drives the real input->render pipeline
# with synthetic events in-memory. Exit 0 = 0.1 ms nav p99 budget met.
bench: fd_tui$(EXE_EXT)
	@echo "== fd_tui latency bench (budget: 0.1 ms interactive p99) =="
	./fd_tui$(EXE_EXT) --bench 20000

# Radiograph smoke run through the clinical bridge: the GPU engine when it is
# there, else the CPU one. The picture is an invented one.
diag-smoke: fd_tui$(EXE_EXT)
	$(PY) -c "j=open('tests/docs/jaw.gray','rb').read(); open('$(BUILD)/jaw.raw','wb').write(b''.join(bytes([j[y//8*64+x//8]])*2 for y in range(512) for x in range(512)))"
	./fd_tui$(EXE_EXT) --diag $(BUILD)/jaw.raw

# Rebuild the DentBank knowledge index (knowledge/dentbank -> knowledge.db)
knowledge:
	@echo "== DentBank knowledge index =="
	$(PY) tools/build_knowledge_index.py

# The X-ray engine for graphics cards, a program of its own.
dentharness/build/dentasm.exe: $(wildcard dentharness/src/*) dentharness/config.inc
	"$$(cygpath -S)/cmd.exe" //c 'dentharness\build\build_win64.bat'

# Single distributable exe: static MinGW launcher + embedded client, cygwin
# runtime, GPU engine, model assets and knowledge index (fd_unified.exe).
# SIGN is a command that signs the files named after it (docs/development.md): first
# what goes into the bundle, then the bundle. Empty: nothing is signed.
SIGN =
bundle: all dentharness/build/dentasm.exe
	@echo "== unified single-exe bundle =="
	@mkdir -p $(BUILD)
	@env -u TMPDIR PATH="$(dir $(MINGW_CC)):$$PATH" TMP="$$(cygpath -w $(BUILD))" \
	  "$(MINGW_CC)" -static -O2 -Wall -Wextra -s -o build/fd_launcher.exe tools/fd_launcher.c $(RES) -lcabinet
	$(if $(SIGN),$(SIGN) fd_tui.exe fd_voice.exe fd_host.exe fd_server.exe fd_chat.exe dentharness/build/dentasm.exe)
	$(PY) tools/make_bundle.py
	$(if $(SIGN),$(SIGN) fd_unified.exe)
	@echo "== bundle ready: fd_unified.exe =="

dist: knowledge/knowledge.db
	$(PY) tools/make_dist.py

# transcribe.cpp for speech to text on this computer, into voice/.
voice: fd_voice$(EXE_EXT)
	sh tools/get_voice.sh voice $(VOICE_ARCHIVE)
	./fd_voice$(EXE_EXT) --check

# llama.cpp for the agent's model on this computer, into llm/.
llm:
	$(PY) tools/get_llm.py llm

clean:
	rm -rf $(BUILD) fd_tui$(EXE_EXT) fd_seed$(EXE_EXT) \
	       fd_server$(EXE_EXT) fd_chat$(EXE_EXT) fd_ascii$(EXE_EXT) fd_voice$(EXE_EXT) \
	       fd_host$(EXE_EXT) curl.exe \
	       $(T) fd_unified.exe $(wildcard fd_*.d)

.PHONY: FORCE all voice llm test seed run-tui bench clean knowledge diag-smoke bundle dist \
        $(PARTS)