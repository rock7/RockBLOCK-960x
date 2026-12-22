# RockBLOCK 9604 on a Raspberry Pi Pico

Finds the modem, prints its details, then prints the signal strength every 30 seconds. It can also send one message over Iridium SBD without blocking, and print any MT message that comes back. **Sending uses credits**, so it's off unless you build with `-DRB960X_EXAMPLE_SEND=ON`.

## Wiring

The RockBLOCK names its serial pins from the host's side: its **TXD is an input** and its **RXD is an output**. So TX goes to TXD and RX goes to RXD. Don't cross them over.

| Pico | | RockBLOCK 9604 (26-pin connector) |
| --- | --- | --- |
| GP4, board pin 6 (UART1 TX) | → | pin 10 TXD |
| GP5, board pin 7 (UART1 RX) | ← | pin 12 RXD |
| VBUS, board pin 40 (USB 5 V) | → | pin 2 5V |
| GND, board pin 38 | — | pin 3 GND |

- **Don't connect the RockBLOCK's USB-C port while the header is wired up.** Both use the 9604's one serial interface, and connecting them together may damage the board.
- **Signals:** 3V3 on both sides, so no level shifter is needed.
- **Power:** the RockBLOCK's 5V input is limited to 450 mA. VBUS passes on the 5 V from the Pico's USB cable, so plug the Pico straight into a computer's USB port or a supply that can give at least 500 mA, not an unpowered hub.
- **Charging:** from cold, the super capacitors take around 40 seconds to charge. The modem may not answer until then, and can't transmit, so the example keeps trying and waits 45 seconds before it sends.
- **Antenna:** it needs a clear view of the sky.

See the [hardware documentation](https://docs.groundcontrol.com/iot/rockblock-9604/hardware) for the full pinout.

## Building

Needs the [pico-sdk](https://github.com/raspberrypi/pico-sdk) with its `lib/tinyusb` submodule (for the USB console), CMake and `arm-none-eabi-gcc`. From the repository root:

```sh
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -S examples/pico -B build-pico -DPICO_BOARD=pico   # or pico_w, pico2...
cmake --build build-pico
```

| Option | What it does |
| --- | --- |
| `-DRB960X_EXAMPLE_SEND=ON` | Sends one message once there is signal. Uses credits |
| `-DRB960X_EXAMPLE_TRACE=ON` | Prints every AT command and reply |

## Running

1. Hold BOOTSEL while plugging the Pico in. It appears as a USB drive.
2. Copy `build-pico/rb960x_pico.uf2` onto it. The Pico restarts into the example.
3. Open its USB serial port with any terminal, e.g. `picocom /dev/ttyACM0` on Linux.

## If the modem isn't found

The example prints what `rb960xBytesReceived()` says:

- **Nothing received:** a power or wiring problem, or it's still charging. Check that the RockBLOCK's green RDY LED is on, and that TX and RX aren't swapped.
- **Bytes received, but no reply to AT:** usually the wrong baud rate. The 9604 uses 115200; the 9602 and 9603 use 19200 (`MODEM_BAUD` in `main.c`).
