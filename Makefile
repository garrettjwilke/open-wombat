# open-wombat firmware build
#
# Uses LLVM/clang (with the MIPS backend) and ld.lld. Works on Linux and macOS;
# Homebrew's keg-only LLVM/LLD paths are used as a fallback when the tools are
# not in PATH. Override CLANG / LD_LLD / PYTHON on the command line if needed.

SHELL := /bin/sh

TARGET  := open-wombat
BUILD   := build

LLVM_CONFIG ?= $(shell command -v llvm-config 2>/dev/null || true)
ifeq ($(LLVM_CONFIG),)
ifneq ($(wildcard /opt/homebrew/opt/llvm/bin/clang),)
LLVM_BIN := /opt/homebrew/opt/llvm/bin/
else
LLVM_BIN :=
endif
else
LLVM_BIN := $(dir $(LLVM_CONFIG))
endif
CLANG       ?= $(LLVM_BIN)clang
OBJDUMP     ?= $(LLVM_BIN)llvm-objdump
READELF     ?= $(LLVM_BIN)llvm-readelf
LD_LLD      ?= $(shell if p=$$(command -v ld.lld 2>/dev/null); then echo $$p; elif [ -x /opt/homebrew/opt/lld/bin/ld.lld ]; then echo /opt/homebrew/opt/lld/bin/ld.lld; else echo ld.lld; fi)
PYTHON      ?= python3
EMU_PYTHON  ?= $(shell if [ -x ../.venv/bin/python ]; then echo ../.venv/bin/python; else echo python3; fi)
HOST_CC     ?= cc

C_SRCS := $(wildcard src/*.c) $(wildcard src/app/*.c) $(wildcard src/pic32/*.c) \
          $(wildcard src/usb/*.c) $(wildcard src/adb/*.c)
S_SRCS := $(wildcard src/*.S)
OBJS   := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(C_SRCS)) \
          $(patsubst src/%.S,$(BUILD)/obj/%.o,$(S_SRCS))

ARCH_FLAGS := --target=mipsel-unknown-elf -march=mips32r2 -mabi=32 -msoft-float \
              -mno-abicalls -fno-pic -G0
CFLAGS  := $(ARCH_FLAGS) -ffreestanding -fno-builtin -fno-stack-protector \
           -fno-asynchronous-unwind-tables -fno-unwind-tables -Os -g \
           -Wall -Wextra -Werror -Isrc
ASFLAGS := $(ARCH_FLAGS) -g -Isrc
LDFLAGS := -m elf32ltsmip -T ld/wombat.ld -Map=$(BUILD)/$(TARGET).map

ELF := $(BUILD)/$(TARGET).elf
HEX := $(BUILD)/firmware.hex

.PHONY: all check dis unit-test emu-test corpus-test test clean

all: $(HEX)

$(ELF): $(OBJS) ld/wombat.ld | $(BUILD)
	$(LD_LLD) $(LDFLAGS) -o $@ $(OBJS)

$(HEX): $(ELF) tools/elf2hex.py
	$(PYTHON) tools/elf2hex.py $< -o $@

$(BUILD)/obj/%.o: src/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: src/%.S | $(BUILD)
	@mkdir -p $(dir $@)
	$(CLANG) $(ASFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

check: $(HEX)
	$(PYTHON) tools/elf2hex.py --check $(HEX)

dis: $(ELF)
	$(OBJDUMP) -d $<

# Host-compiled unit tests for pure protocol logic.
unit-test: | $(BUILD)
	$(HOST_CC) -std=c99 -Wall -Wextra -Werror -Isrc \
		tests/host/test_adb_unit.c src/adb/adb_device.c \
		src/app/gamepad_profiles.c \
		-o $(BUILD)/test_adb_unit
	$(BUILD)/test_adb_unit
	$(HOST_CC) -std=c99 -Wall -Wextra -Werror -Isrc \
		tests/host/test_usb_to_adb.c src/app/usb_to_adb.c \
		src/app/prefs_menu.c src/app/keymap.c src/adb/adb_device.c \
		src/app/gamepad_profiles.c \
		-o $(BUILD)/test_usb_to_adb
	$(BUILD)/test_usb_to_adb
	$(HOST_CC) -std=c99 -Wall -Wextra -Werror -Isrc \
		tests/host/test_hid_report.c src/usb/hid_report.c \
		-o $(BUILD)/test_hid_report
	$(BUILD)/test_hid_report

# Corpus tests parse real-world HID descriptors from the test submodule.
corpus-test: | $(BUILD)
	@test -d tests/usb-hid-device-report-corpus/keyboards || { \
		echo "corpus submodule missing: run git submodule update --init"; exit 1; }
	$(HOST_CC) -std=c99 -Wall -Wextra -Werror -Isrc \
		tests/host/hid_probe.c src/usb/hid_report.c \
		-o $(BUILD)/hid_probe
	python3 tests/host/test_hid_corpus.py $(BUILD)/hid_probe

# Emulator tests need the 'unicorn' Python module (present in ../.venv).
emu-test: $(HEX)
	$(EMU_PYTHON) tests/emu/test_m1.py
	$(EMU_PYTHON) tests/emu/test_m2.py
	$(EMU_PYTHON) tests/emu/test_m3.py
	$(EMU_PYTHON) tests/emu/test_m4.py
	$(EMU_PYTHON) tests/emu/test_m5.py
	$(EMU_PYTHON) tests/emu/test_m6.py

test: check unit-test emu-test corpus-test

clean:
	rm -rf $(BUILD)
