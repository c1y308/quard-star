
CROSS_COMPILE = riscv64-unknown-elf-
CFLAGS = -nostdlib -fno-builtin -mcmodel=medany -g
IRQ_DEBUG ?= 1
override CFLAGS += -I./lib/libfdt
ifneq ($(IRQ_DEBUG),0)
ifneq ($(IRQ_DEBUG),1)
$(error IRQ_DEBUG must be 0 or 1)
endif
endif
override CFLAGS += -DTIMEROS_IRQ_DEBUG=$(IRQ_DEBUG)

GDB = riscv64-unknown-elf-gdb
# riscv64-unknown-elf-gcc 工具链可以同时编译汇编和 C 代码
CC = ${CROSS_COMPILE}gcc
OBJCOPY = ${CROSS_COMPILE}objcopy
OBJDUMP = ${CROSS_COMPILE}objdump

SRCS_ASM = \
	entry.S \
	kerneltrap.S \
	kernel_irq.S \
	switch.S

SRCS_C = \
	sbi.c \
	main.c \
	printk.c \
	trap.c \
	syscall.c \
	string.c \
	app.c \
	timer.c \
	stack.c address.c \
	task.c process.c sched.c exit.c \
	waitqueue.c \
	irqstate.c \
	mutex.c \
	assert.c \
	vsprintf.c \
	printf.c \
	loader.c \
	embedded_app.c \
	board.c \
	device.c \
	irq.c \
	uart.c \
	chrdev.c \
	uaccess.c poll.c ringbuffer.c \
	fs.c

SRCS_C += dts/dt.c platform.c initcall.c fdt.c fdt_ro.c fdt_strerror.c

INCLUDE:=-I./include
SRC:=./src
LIB:=./lib

# 将源文件替换为 .o 文件结尾的文件名
OBJS = $(SRCS_ASM:.S=.o)
OBJS += $(SRCS_C:.c=.o)


.DELETE_ON_ERROR:
all: os.elf

include user/apps.mk
BIN_DIR ?= $(abspath ../output/user/bin)
BINS := $(addprefix $(BIN_DIR)/,$(APPS))
OBJS += apps.o
override CFLAGS += $(EXTRA_CFLAGS)


# Update only when the option changes: every object must share the TCB layout.
.PHONY: FORCE
.irq-debug-config: FORCE
	@old=$$(cat $@ 2>/dev/null); if [ "$$old" != "$(IRQ_DEBUG)" ]; then echo "$(IRQ_DEBUG)" > $@; fi

task.o process.o sched.o exit.o: src/task_internal.h

$(OBJS): .irq-debug-config $(wildcard include/timeros/*.h) $(wildcard include/dts/*.h) $(wildcard lib/libfdt/*.h)

os.elf: $(OBJS) $(EXTRA_OBJS) os.ld
	${CC} ${CFLAGS} -T os.ld -Wl,-Map=os.map -o os.elf $(OBJS) $(EXTRA_OBJS)
	${OBJCOPY} -O binary os.elf os.bin
	@test "$$(wc -c < os.bin)" -le 6291456 || { echo "os.bin exceeds 6 MiB boot window"; exit 1; }

%.o : $(SRC)/%.c
	${CC} ${CFLAGS} $(INCLUDE) -c -o $@ $<

dts/%.o : $(SRC)/dts/%.c
	@mkdir -p $(@D)
	${CC} ${CFLAGS} $(INCLUDE) -c -o $@ $<

%.o : $(LIB)/%.c
	${CC} ${CFLAGS} $(INCLUDE) -c -o $@ $<

%.o : $(LIB)/libfdt/%.c
	${CC} ${CFLAGS} $(INCLUDE) -c -o $@ $<

%.o : $(SRC)/%.S
	${CC} ${CFLAGS} $(INCLUDE) -c -o $@ $<

$(BINS): $(BIN_DIR)/%: user/%.c user/user.ld user/Makefile user/apps.mk $(wildcard lib/*.c include/timeros/*.h)
	$(MAKE) -C user BIN_DIR="$(BIN_DIR)" $*

apps.S: tools/generate_apps.py user/apps.mk $(BINS)
	python3 $< $(BINS) > $@

apps.o: apps.S
	$(CC) $(CFLAGS) $(INCLUDE) -c -o $@ $<

.PHONY: compile-commands
compile-commands:
	python3 tools/generate_compile_commands.py

.PHONY : debug
debug: 
	@echo "os debug start..."
	@${GDB} os.elf -q -x ./gdbinit

.PHONY : clean
clean:
	rm -f apps.S dts/*.o *.o *.bin *.out os.elf os.map

.PHONY: test regression dt-test dt-demo
test: regression dt-test
	python3 ../test/common/run.py build-config

regression:
	python3 ../test/common/run.py regression --irq-debug 1
	python3 ../test/common/run.py regression --irq-debug 0

dt-test:
	$(MAKE) -C ../test/dt run

dt-demo:
	$(MAKE) -C ../test/dt demo
