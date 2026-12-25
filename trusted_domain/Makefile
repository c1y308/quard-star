CROSS_COMPILE ?= riscv64-unknown-elf-
CC := $(CROSS_COMPILE)gcc
OUT := ../output/trusted_domain
FW := $(OUT)/trusted_fw
K := FreeRTOS-Kernel
PORT := $(K)/portable/GCC/RISC-V
SRC := main.c driver/uart.c riscv/sbi.c memory.c startup.S \
       $(wildcard $(K)/*.c) $(K)/portable/MemMang/heap_4.c $(PORT)/port.c $(PORT)/portASM.S
OBJ := $(addprefix build/,$(addsuffix .o,$(SRC)))
ARCH := -march=rv64imac_zicsr_zifencei -mabi=lp64 -mcmodel=medany
FLAGS := $(ARCH) -I. -Idriver -Iriscv -I$(K)/include -I$(PORT) -g -O2 -Wall \
         -ffreestanding -ffunction-sections -fdata-sections -MMD -MP

.PHONY: all clean compile-commands
all: compile-commands $(FW).bin $(FW).lst

compile-commands:
	python3 generate_compile_commands.py $(CC) $(FLAGS) -- $(SRC)

build/%.o: % Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -c $< -o $@

$(FW).elf: $(OBJ) link.lds
	@mkdir -p $(OUT)
	$(CC) $(ARCH) -nostdlib -T link.lds -Wl,--gc-sections,-Map=$(FW).map $(OBJ) -o $@

$(FW).bin: $(FW).elf
	$(CROSS_COMPILE)objcopy -O binary $< $@

$(FW).lst: $(FW).elf
	$(CROSS_COMPILE)objdump -dS $< > $@

clean:
	rm -rf build $(OUT)

-include $(OBJ:.o=.d)
