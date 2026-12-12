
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
	stack.c \
	address.c \
	task.c \
	waitqueue.c \
	irqstate.c \
	mutex.c \
	assert.c \
	vsprintf.c \
	printf.c \
	loader.c \
	virtio_disk.c \
	board.c \
	device.c \
	irq.c \
	uart.c \
	bio.c \
	easyfs.c \
	fs.c

SRCS_C += dts/dt.c platform.c initcall.c fdt.c fdt_ro.c fdt_strerror.c

INCLUDE:=-I./include
SRC:=./src
LIB:=./lib

# 将源文件替换为 .o 文件结尾的文件名
OBJS = $(SRCS_ASM:.S=.o)
OBJS += $(SRCS_C:.c=.o)


all: fs-image os.elf

# Update only when the option changes: every object must share the TCB layout.
.PHONY: FORCE
.irq-debug-config: FORCE
	@old=$$(cat $@ 2>/dev/null); if [ "$$old" != "$(IRQ_DEBUG)" ]; then echo "$(IRQ_DEBUG)" > $@; fi

$(OBJS): .irq-debug-config $(wildcard include/timeros/*.h) $(wildcard include/dts/*.h) $(wildcard lib/libfdt/*.h)

os.elf: ${OBJS} os.ld
	${CC} ${CFLAGS} -T os.ld -Wl,-Map=os.map -o os.elf $(OBJS)
	${OBJCOPY} -O binary os.elf os.bin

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

build_app:
	$(MAKE) -B -C ./user

mkfs.out: tools/mkfs.c src/easyfs.c include/timeros/easyfs.h
	gcc -std=c11 -Wall -Wextra -I./include tools/mkfs.c src/easyfs.c -o $@

fs-image: build_app mkfs.out
	mkdir -p ../output/disk
	./mkfs.out ../output/disk/fs.img ../output/user/bin

fs-reset: build_app mkfs.out
	mkdir -p ../output/disk
	./mkfs.out ../output/disk/fs.img ../output/user/bin --reset

test_easyfs.out: tools/test_easyfs.c src/easyfs.c include/timeros/easyfs.h
	gcc -std=c11 -Wall -Wextra -I./include tools/test_easyfs.c src/easyfs.c -o $@

fs-test: test_easyfs.out
	./test_easyfs.out

.PHONY: sched-test io-test lifecycle-test device-test
device-test:
	$(MAKE) -C ../test/device run IRQ_DEBUG=1
	$(MAKE) -C ../test/device run IRQ_DEBUG=0

io-test:
	$(MAKE) -C ../test/uartio run IRQ_DEBUG=1
	$(MAKE) -C ../test/diskio run IRQ_DEBUG=1
	$(MAKE) -C ../test/uartio run IRQ_DEBUG=0
	$(MAKE) -C ../test/diskio run IRQ_DEBUG=0

lifecycle-test:
	$(MAKE) -C ../test/fsio run IRQ_DEBUG=1
	$(MAKE) -C ../test/cancel run IRQ_DEBUG=1
	$(MAKE) -C ../test/exit run IRQ_DEBUG=1
	$(MAKE) -C ../test/procwait run IRQ_DEBUG=1
	$(MAKE) -C ../test/fsio run IRQ_DEBUG=0
	$(MAKE) -C ../test/cancel run IRQ_DEBUG=0
	$(MAKE) -C ../test/exit run IRQ_DEBUG=0
	$(MAKE) -C ../test/procwait run IRQ_DEBUG=0

sched-test-config:
	$(MAKE) device-test
	$(MAKE) lifecycle-test
	$(MAKE) io-test
	$(MAKE) -C ../test/sched run
	$(MAKE) -C ../test/waitqueue run
	$(MAKE) -C ../test/idle run
	$(MAKE) -C ../test/irq run IRQ_DEBUG=1
	$(MAKE) -C ../test/mutex run IRQ_DEBUG=1
	$(MAKE) -C ../test/sched regression
	python3 ../test/common/run.py sched 0 --irq-debug 0
	python3 ../test/common/run.py waitqueue 0 --irq-debug 0
	python3 ../test/common/run.py idle 0 --irq-debug 0
	$(MAKE) -C ../test/irq run IRQ_DEBUG=0
	$(MAKE) -C ../test/mutex run IRQ_DEBUG=0
	python3 ../test/common/run.py regression --irq-debug 0

.PHONY: build_app
.PHONY: compile-commands
compile-commands:
	python3 tools/generate_compile_commands.py

.PHONY: fs-image fs-reset fs-test
.PHONY : debug
debug: 
	@echo "os debug start..."
	@${GDB} os.elf -q -x ./gdbinit

.PHONY : clean
clean:
	rm -f *.o *.bin *.out os.elf os.map

.PHONY: sched-test sched-test-config dt-test dt-demo
sched-test:
	$(MAKE) sched-test-config
	$(MAKE) dt-test
	python3 ../test/common/run.py build-config

dt-test:
	python3 ../test/dt/host.py
	python3 ../test/dt/run.py --irq-debug 1
	python3 ../test/dt/run.py --irq-debug 0
	python3 ../test/dt/run.py --demo

dt-demo:
	python3 ../test/dt/run.py --demo --metrics
