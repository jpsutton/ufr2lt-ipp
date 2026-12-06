CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -std=gnu11 -ffp-contract=off
LDLIBS  += -lm -lpthread
BUILD   := build

# Encoder library: no dependency on CUPS/PAPPL (spec 01: library separate from IPP layer)
LIB_SRC  := src/slim.c src/bytecode.c src/cpca.c src/colour.c src/screen.c src/halftone.c src/job.c src/streamcheck.c src/testpage.c src/net.c src/snmp.c src/status.c src/cpca_http.c src/app/config.c
TEST_SRC := tests/sha256.c tests/testgen.c
TESTS    := test_slim test_page test_job test_halftone test_stream test_net test_status test_cpca_http test_config test_reg

all: $(addprefix $(BUILD)/,$(TESTS))

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_slim: tests/test_slim.c src/slim.c tests/sha256.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^

$(BUILD)/test_%: tests/test_%.c $(LIB_SRC) $(TEST_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

check: all
	@set -e; for t in $(TESTS); do $(BUILD)/$$t; done

clean:
	rm -rf $(BUILD)

.PHONY: all check clean

TOOLS := ufr2lt-mkjob ufr2lt-inspect
tools: $(addprefix $(BUILD)/,$(TOOLS))

$(BUILD)/ufr2lt-mkjob: tools/ufr2lt-mkjob.c $(LIB_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/ufr2lt-inspect: tools/ufr2lt-inspect.c src/streamcheck.c src/slim.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ -lz

.PHONY: tools

# ---- IPP printer application (PAPPL, built in third_party/pappl) ----
PAPPL_DIR ?= third_party/pappl
APP_SRC   := src/app/main.c src/app/driver.c src/app/pdf.c src/app/config.c \
             src/slim.c src/bytecode.c src/cpca.c src/colour.c src/screen.c src/halftone.c src/job.c \
             src/net.c src/snmp.c src/status.c src/cpca_http.c src/testpage.c
APP_CFLAGS := -I$(PAPPL_DIR) $(shell pkg-config --cflags cups)
APP_LIBS   := $(PAPPL_DIR)/pappl/libpappl.a -ldl -lpthread -lcups -lavahi-common -lavahi-client \
              -lssl -lcrypto -ljpeg -lpng16 -lz -lusb-1.0 -lpam -lm

app: $(BUILD)/ufr2lt-ipp

$(BUILD)/ufr2lt-ipp: $(APP_SRC) src/app/app.h $(PAPPL_DIR)/pappl/libpappl.a | $(BUILD)
	$(CC) $(CFLAGS) $(APP_CFLAGS) -o $@ $(APP_SRC) $(APP_LIBS)

.PHONY: app

$(BUILD)/ufr2lt-mkpwg: tools/ufr2lt-mkpwg.c src/testpage.c src/bytecode.c src/slim.c | $(BUILD)
	$(CC) $(CFLAGS) $(shell pkg-config --cflags cups) -o $@ $^ -lcups $(LDLIBS)

tools: $(BUILD)/ufr2lt-mkpwg

$(BUILD)/ufr2lt-mock-printer: tools/ufr2lt-mock-printer.c src/bytecode.c src/snmp.c src/streamcheck.c src/slim.c src/cpca_http.c src/net.c src/colour.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

tools: $(BUILD)/ufr2lt-mock-printer

# ---- install (no setuid bits, no world-writable directories) ----
PREFIX  ?= /usr/local
DESTDIR ?=
PKGDOC  := $(DESTDIR)$(PREFIX)/share/doc/ufr2lt-ipp
LICDIR  := $(DESTDIR)$(PREFIX)/share/licenses/ufr2lt-ipp
install: app
	install -Dm755 $(BUILD)/ufr2lt-ipp $(DESTDIR)$(PREFIX)/bin/ufr2lt-ipp
	install -Dm755 packaging/ufr2lt-ipp-setup $(DESTDIR)$(PREFIX)/bin/ufr2lt-ipp-setup
	install -Dm640 packaging/config.toml $(DESTDIR)/etc/ufr2lt-ipp/config.toml.sample
	install -Dm644 packaging/ufr2lt-ipp.service $(DESTDIR)$(PREFIX)/lib/systemd/system/ufr2lt-ipp.service
	install -Dm644 packaging/arch/ufr2lt-ipp.sysusers $(DESTDIR)$(PREFIX)/lib/sysusers.d/ufr2lt-ipp.conf
	install -Dm644 README.md $(PKGDOC)/README.md
	install -Dm644 docs/CONFIG.md $(PKGDOC)/CONFIG.md
	install -Dm644 docs/SPEC-STATUS.md $(PKGDOC)/STATUS.md
	install -Dm644 docs/PROVENANCE.md $(PKGDOC)/PROVENANCE.md
	install -Dm644 LICENSE $(LICDIR)/LICENSE
	install -Dm644 third_party/patches/README.md $(LICDIR)/PAPPL-PATCHES.md
	if [ -f "$(PAPPL_DIR)/LICENSE" ]; then install -Dm644 "$(PAPPL_DIR)/LICENSE" $(LICDIR)/PAPPL-LICENSE; fi
	if [ -f "$(PAPPL_DIR)/NOTICE" ]; then install -Dm644 "$(PAPPL_DIR)/NOTICE" $(LICDIR)/PAPPL-NOTICE; fi

.PHONY: install

# ---- native job files for hardware tests (never sent by this Makefile) ----
hwtests: tools
	mkdir -p hwtests
	$(BUILD)/ufr2lt-mkjob --testpage -p Letter -t "test page letter" -u tester -o hwtests/letter-color.bin
	$(BUILD)/ufr2lt-mkjob --testpage -p Letter -m -t "test page letter mono" -u tester -o hwtests/letter-mono.bin
	$(BUILD)/ufr2lt-mkjob --testpage -p A4 -t "test page a4" -u tester -o hwtests/a4-color.bin
	$(BUILD)/ufr2lt-mkjob --testpage -p Letter -t "test page registration" -u tester \
	  -r 5,-4,-5,-330,-263,-331,42,-15,-20,90,46,29 -o hwtests/letter-registration.bin
	@for f in hwtests/*.bin; do $(BUILD)/ufr2lt-inspect $$f | grep -E "pages|stream|INVALID" | tr '\n' ' '; echo " $$f"; done

.PHONY: hwtests
