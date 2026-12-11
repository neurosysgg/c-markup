# c-markup: HTML, CSS and markdown into lines of styled runs, in C11.
# `make` builds the library, `make test` runs the suites, `make check` is
# the gate before a commit. Nothing is installed: a host compiles markup/
# into itself (ctui-wm does, as a submodule), on ctui's core.

.DEFAULT_GOAL := all

CC ?= cc
OPT ?= -O2
# ctui (the submodule, or CTUI_DIR=../ctui for a checkout): its buffers,
# UTF-8 and JSON are what the code is written in
CTUI_DIR ?= ctui
ifeq ($(wildcard $(CTUI_DIR)/src/json/buf.h),)
$(error $(CTUI_DIR)/ is empty: run `git submodule update --init`)
endif
# the warnings ctui-wm compiles this with (its Makefile's WARN, less the
# gcc-only ones), so what it would see shows here first
WARN ?= -Wstrict-prototypes -Wold-style-definition -Wpointer-arith -Wundef \
	-Walloca -Wnested-externs
# -ffunction-sections -fdata-sections: a host's --gc-sections drops what
# it never calls
CFLAGS = -Wall -Wextra -Wno-format-truncation $(WARN) -std=c11 -I. -I$(CTUI_DIR)/src \
	-g $(OPT) -ffunction-sections -fdata-sections
LDLIBS = -lm -lpthread

# `make SAN=1 test`: AddressSanitizer + UBSan, objects of their own
SAN ?=
ifneq ($(SAN),)
CFLAGS += -fsanitize=address,undefined,float-cast-overflow -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined,float-cast-overflow
export UBSAN_OPTIONS = print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS = detect_leaks=1
endif

# `make FUZZ=1 fuzz`: fuzz/NAME.c as libFuzzer binaries (clang, ASan+UBSan)
FUZZ ?=
ifneq ($(FUZZ),)
CC = clang
CFLAGS += -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer
endif

B = build/$(subst -,,$(OPT))$(if $(SAN),-san)$(if $(FUZZ),-fuzz)
BIN = $(B)/bin
# ctui's objects under $(B)/ctui/, wherever CTUI_DIR points
obj = $(patsubst %.c,$(B)/%.o,$(patsubst $(CTUI_DIR)/%,ctui/%,$(1)))

SRC = $(wildcard markup/*.c)
# ctui's core as an archive: a program takes only the members it calls
# (buffers, UTF-8, JSON, base64), never the terminal's
CTUI_SRC = $(wildcard $(CTUI_DIR)/src/*.c $(CTUI_DIR)/src/core/*.c $(CTUI_DIR)/src/json/*.c)
TESTS = $(patsubst tests/%_test.c,%,$(wildcard tests/*_test.c))
FUZZERS = $(patsubst fuzz/%.c,%,$(wildcard fuzz/*.c))

all: $(B)/libcmarkup.a $(B)/libctui-core.a

# made anew: ar updates an archive in place, so an object whose source
# went (a rename) would stay in it
$(B)/libcmarkup.a: $(call obj,$(SRC))
	rm -f $@
	$(AR) rcs $@ $^

$(B)/libctui-core.a: $(call obj,$(CTUI_SRC))
	rm -f $@
	$(AR) rcs $@ $^

$(B)/ctui/%.o: $(CTUI_DIR)/%.c
	@mkdir -p $(@D)
	$(CC) $(filter-out -Wall -Wextra $(WARN),$(CFLAGS)) -w -MMD -MP -c $< -o $@

$(B)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BIN)/test-%: $(call obj,tests/%_test.c) $(B)/libcmarkup.a $(B)/libctui-core.a
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# T=NAME runs one suite. The suites read tests/data/ relative to here.
test: $(if $(T),$(BIN)/test-$(T),$(TESTS:%=$(BIN)/test-%))
	@fail=0; for t in $^; do echo "== $$t"; ./$$t > $$t.log 2>&1 \
	  && tail -1 $$t.log || { grep -E '^FAIL' $$t.log; tail -3 $$t.log; fail=1; }; \
	  done; exit $$fail

$(BIN)/fuzz-%: $(call obj,fuzz/%.c) $(B)/libcmarkup.a $(B)/libctui-core.a
	@mkdir -p $(@D)
	$(CC) -fsanitize=fuzzer,address,undefined $^ $(LDLIBS) -o $@

fuzz:
	@test -n "$(FUZZ)" || { echo "make FUZZ=1 fuzz"; exit 1; }
	$(MAKE) --no-print-directory $(FUZZERS:%=$(BIN)/fuzz-%)

check:
	$(MAKE) --no-print-directory -j$(shell nproc) SAN=1 test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= all test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= FUZZ=1 fuzz
	$(MAKE) --no-print-directory SAN= lint

FMT_SRC = $(wildcard markup/*.[ch] tests/*.[ch] fuzz/*.[ch])
# clang-tidy's bugprone-* and cert-*, minus the policy checks ctui-wm's
# tools/lint.py keeps quiet for the same reasons (each is said there); no
# baseline: a finding fails
TIDY_CHECKS = -*,bugprone-*,cert-*,-cert-err33-c,-bugprone-signed-bitwise,\
-bugprone-easily-swappable-parameters,-bugprone-assignment-in-if-condition,\
-bugprone-assignment-in-selection-statement,-cert-exp45-c,\
-bugprone-suspicious-string-compare,-bugprone-reserved-identifier,\
-cert-dcl37-c,-cert-dcl51-cpp,-bugprone-multi-level-implicit-pointer-conversion,\
-bugprone-suspicious-realloc-usage,-bugprone-unchecked-string-to-number-conversion,\
-cert-err34-c,-bugprone-implicit-widening-of-multiplication-result,\
-bugprone-narrowing-conversions,-bugprone-not-null-terminated-result,\
-bugprone-switch-missing-default-case,-bugprone-unhandled-code-paths,\
-cert-int09-c,-cert-dcl16-c,-bugprone-branch-clone,-bugprone-macro-parentheses,\
-bugprone-inc-dec-in-conditions,-bugprone-signed-char-misuse,-cert-str34-c,\
-cert-msc30-c,-cert-msc50-cpp
CPPCHECK_QUIET = nullPointerOutOfMemory nullPointerOutOfResources \
	nullPointerArithmeticOutOfMemory ctunullpointerOutOfMemory memleakOnRealloc \
	varFuncNullUB constStatement missingIncludeSystem checkersReport

lint:
	@if grep -n '"ctui\.h"\|"core/\(widget\|screen\|compositor\|input\)' $(FMT_SRC); then \
		echo "ctui: only its core's buffers, UTF-8, cells and JSON"; exit 1; fi; \
		echo "ctui core: clean"
	clang-format --dry-run -Werror $(FMT_SRC) && echo "clang-format: clean"
	clang-tidy --quiet --warnings-as-errors='*' --checks='$(TIDY_CHECKS)' \
		$(SRC) -- $(CFLAGS) && echo "clang-tidy: clean"
	cppcheck --quiet --error-exitcode=1 --enable=warning,portability --std=c11 -I. \
		-I$(CTUI_DIR)/src $(CPPCHECK_QUIET:%=--suppress=%) markup \
		&& echo "cppcheck: clean"

format:
	clang-format -i $(FMT_SRC)

clean:
	rm -rf build

.PHONY: all test fuzz check lint format clean
-include $(shell find build -name '*.d' -type f 2>/dev/null)
