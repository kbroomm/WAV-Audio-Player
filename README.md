# STM32 Audio Player with Custom Filesystem

Firmware for an STM32F4 microcontroller that reads WAV files from a microSD card and plays them through an I2S audio output. Files can be loaded onto the card over a serial connection from a PC. The entire stack—drivers, filesystem, and playback—is written in C without an RTOS or vendor HAL.

## What it does

On boot, the board waits for commands over UART. You mount the SD card, list or transfer files, and play 16-bit PCM WAV files. Audio is streamed from the card in real time using DMA double-buffering so playback stays continuous while the main loop handles serial I/O.

A small Python host tool (CLI and GUI) on the PC side handles file uploads and basic card management.

## What I built

- **Register-level peripheral drivers** for GPIO, UART, SysTick, SPI, I2S, and DMA, mapped directly from the STM32 reference manual
- **microSD driver** over SPI, including card initialization, multi-sector read/write, and DMA-backed transfers for 512-byte blocks
- **FAT32 filesystem** from scratch: MBR and volume boot record parsing, cluster chain traversal, directory reads (including long filenames), file create/read/write/delete, and FAT table caching
- **WAV playback pipeline** that parses headers, configures I2S sample rate via PLLI2S, and feeds a ping-pong DMA buffer from the filesystem
- **Serial command shell** with a structured text protocol for mount, list, get, put, delete, and play operations
- **PC host utilities** in Python for connecting over UART and transferring files in 512-byte chunks
- **Bare-metal startup**: custom linker script, vector table, `.data`/`.bss` initialization, and a HardFault handler that prints fault registers over UART for debugging

## System overview

```mermaid
%%{init: {'theme': 'neutral'}}%%
flowchart LR
    A[PC: Python host] <--> B[UART]
    B --> C[Serial shell]
    C --> D[WAV playback]
    D --> E[FAT32 layer]
    E --> F[microSD: SPI + DMA]
    F --> G[I2S + DMA]
    G --> H[Audio out]
```
## Hardware

| Component | Details |
|-----------|---------|
| MCU | STM32F4 (Cortex-M4, 1 MB flash, 128 KB SRAM) |
| Storage | microSD card over SPI1 (CS on PA4) |
| Audio | I2S2 output |
| Debug / control | USART2 at 921600 baud (TX: PA2, RX: PA3) |
| Status | Board LEDs on PD13, PD15 |

Exact I2S and SD wiring depends on your breakout board. UART connects to a USB-serial adapter for host communication.

## Building

Requires an ARM GCC toolchain (`arm-none-eabi-gcc`) and `make`.

```bash
make build
```

This produces `firmware.bin` and `firmware.elf`. Flash the binary with:

```bash
make flash
```

That target uses `st-flash` to write to `0x08000000`. 


## Usage

Connect a USB-serial adapter (GND, TX to PA3, RX to PA2) and open a terminal at 921600 8N1, or use the Python tools in `host/`.

### Device commands

| Command | Description |
|---------|-------------|
| `PING` | Check that the device is alive |
| `MOUNT` | Mount the SD card |
| `UMOUNT` | Unmount the card |
| `LS` | List files in the root directory |
| `STAT <name>` | Return file size |
| `PUT <name> <size>` | Receive a file from the host |
| `GET <name>` | Send a file to the host |
| `DEL <name>` | Delete a file |
| `PLAY <name>` | Play a WAV file |
| `ABORT` | Cancel an in-progress transfer |

Responses use `+` for success and `-ERR` for failures. See `host/README.md` for the full transfer protocol.

### Uploading a file from the PC

```bash
pip install -r host/requirements.txt
python host/simple_sd_host.py -p COM3 ping
python host/simple_sd_host.py -p COM3 mount
python host/simple_sd_host.py -p COM3 put recording.wav
```

A minimal GUI is also available: `python host/simple_sd_ui.py`.

WAV files must be 16-bit PCM. The firmware reads the header, sets I2S, and streams the data section.

## Project layout

```
inc/          Header files and register definitions
src/          Firmware source (drivers, FAT32, audio, shell)
host/         Python UART tools and protocol documentation
link.ld       Linker script
Makefile      Build configuration
```



to use src and inc folders with clangd

```bash
pip install compiledb

compiledb make
```

this generates the required compile_commands.json folder
