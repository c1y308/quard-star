include apps.mk
CROSS_COMPILE ?= riscv64-unknown-elf-
BIN_DIR ?= ../../output/user/bin
CFLAGS = -nostdlib -fno-builtin -mcmodel=medany -I../include
LIB := $(wildcard ../lib/*.c)
BINS := $(addprefix $(BIN_DIR)/,$(APPS))

.PHONY: all clean $(APPS)
all: $(BINS)
$(APPS): %: $(BIN_DIR)/%

$(BINS): $(BIN_DIR)/%: %.c $(LIB) user.ld $(wildcard ../include/timeros/*.h) Makefile apps.mk
	@mkdir -p $(BIN_DIR)
	$(CROSS_COMPILE)gcc $(CFLAGS) -T user.ld $< $(LIB) -o $@

clean:
	rm -f $(BINS)
