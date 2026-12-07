# Build for the STM32L432KC with the GNU Arm toolchain.
#   ./get_cmsis.sh && make
CMSIS ?= cmsis
CC = arm-none-eabi-gcc
OBJCOPY = arm-none-eabi-objcopy
SIZE = arm-none-eabi-size

ARCH = -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
CFLAGS = $(ARCH) -std=c99 -Os -g -Wall -Wextra -Werror -Wdouble-promotion \
         -ffunction-sections -fdata-sections -DSTM32L432xx \
         -I../lib -I$(CMSIS)/cmsis_device_l4/Include -I$(CMSIS)/CMSIS_5/CMSIS/Core/Include
LDFLAGS = $(ARCH) -T stm32l432kc.ld -Wl,--gc-sections -Wl,-Map=build/tracker.map \
          --specs=nano.specs --specs=nosys.specs

SRC = main.c hal_stm32l4.c ../lib/at.c ../lib/nmea.c ../lib/report.c ../lib/modem.c ../lib/tracker.c \
      $(CMSIS)/cmsis_device_l4/Source/Templates/system_stm32l4xx.c
STARTUP = $(CMSIS)/cmsis_device_l4/Source/Templates/gcc/startup_stm32l432xx.s

all: build/tracker.elf build/tracker.bin
	$(SIZE) build/tracker.elf

build/tracker.elf: $(SRC) $(STARTUP) stm32l432kc.ld ../lib/*.h
	mkdir -p build
	$(CC) $(CFLAGS) $(SRC) $(STARTUP) $(LDFLAGS) -o $@

build/tracker.bin: build/tracker.elf
	$(OBJCOPY) -O binary $< $@

clean:
	rm -rf build

.PHONY: all clean
