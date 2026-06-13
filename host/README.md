# Host tools

Python utilities for talking to the firmware over UART — upload files, list the SD card, delete files, and play WAVs.

## Setup

- Python 3.10+
- `pip install -r requirements.txt`
- USB-serial adapter on USART2 (921600 8N1):
  - Adapter TX → MCU PA3 (RX)
  - Adapter RX → MCU PA2 (TX)
  - Common GND

## CLI

`simple_sd_host.py` — minimal commands for quick testing:

```bash
python simple_sd_host.py -p COM3 ping
python simple_sd_host.py -p COM3 mount
python simple_sd_host.py -p COM3 ls
python simple_sd_host.py -p COM3 put .\song.wav
```

Options: `-b` baud (default 921600), `-t` timeout in seconds (default 30).

## GUI

`simple_sd_ui.py` — desktop app for everyday use:

```bash
python simple_sd_ui.py
```

Connect to a port, mount the card, browse files, upload from your PC, delete files, and play `.WAV` files on the device.

For the full serial protocol and firmware commands, see the root [README](../README.md).
