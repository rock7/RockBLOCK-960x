# RockBLOCK-960x

C driver for RockBLOCK 9602, 9603 and 9604 Iridium modems. A single portable core builds for Arduino, PlatformIO, Raspberry Pi Pico (pico-sdk), Linux, macOS and Windows, and Python bindings sit on top through ctypes. README.md is the user guide. This file covers working on the code itself.

## Build and test

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
python3 scripts/version.py          # checks the version strings agree
```

- To run some tests: `ctest --test-dir build -R <regex>`. The suite builds once for each `RB960X_INIT_RAT` setting (SBD and CELLULAR), so a change to init or RAT code can fail in only one of them.
- The tests use GoogleTest, which CMake fetches. They run against `tests/mock_port.h`, a scripted fake modem with a fake clock, so they need no hardware and timeouts pass instantly.
- CI (`.github/workflows/ci.yml`) builds and tests on Ubuntu, macOS and Windows (MSVC), and installs the Python package on 3.10 and 3.13. It also builds the Pico example for `pico` and `pico_w`. Make sure changes build cleanly with MSVC as well as GCC and Clang.
- GCC and Clang builds use `-Wall -Wextra -Wconversion`. Keep them warning-free, and don't silence a warning with a cast without thinking about why it fired.

## Layout

| Path | What it is |
| --- | --- |
| `src/rockblock960x.{h,c}` | Driver API: init, RAT switching, SBD, signal, GNSS |
| `src/rockblock960x_config.h` | Compile-time limits and timeouts (`#ifndef` overridable) |
| `src/at_client.{h,c}` | Generic AT command client (line parsing, URCs, raw binary) |
| `src/at_port.h` | Serial port abstraction. One port is linked per program |
| `src/at_port_arduino.cpp`, `ports/posix`, `ports/windows`, `ports/pico` | Port implementations |
| `python/` | ctypes bindings: `_native.py` (prototypes), `__init__.py` (Pythonic wrapper), `rb960x_python.c` (struct and limit helpers) |
| `examples/` | C command-line examples, Arduino sketches and a pico-sdk project (`examples/pico/`) |
| `tests/` | GoogleTest suites and the mock port |
| `docs/` | Generated Doxygen HTML, committed for GitHub Pages. Don't edit by hand |

## Code conventions

Follow the style already in `src/`:

- Every public function that talks to the modem returns `rb960xStatus_t` and passes results back through pointer arguments. Check arguments first and return `RB960X_ERR_ARG`.
- Use a single exit point: a `status` variable that is checked before each step, and one `return` at the end. Write comparisons out in full (`ptr != NULL`, `x == true`) and give literals a `U` suffix where unsigned.
- Allman braces, 4-space indent, camelCase. Public names carry an `rb960x`/`RB960X_` prefix, and AT client names carry `atClient`/`AT_`.
- Don't use dynamic allocation or platform headers in `src/` (apart from the Arduino port). The core has to build on small microcontrollers.
- Get time through `MILLIS()`/`DELAY_MS` (`util.h`) so the tests can control the clock. A port for a platform `util.h` doesn't know supplies them in a header named by `RB960X_PLATFORM_HEADER`.
- No floating point in `src/`, `ports/` or the microcontroller examples (including `%f`): many targets have no FPU. Use scaled integers, as `rb960xGnssFix_t` does. CI checks the Pico build for it.
- Document every public symbol with Doxygen comments in the header. Comments should explain the modem behaviour behind the code (timing, quirks), not restate it.

## Adding or changing a public API function

1. Declare and document it in `src/rockblock960x.h`, then implement it in `src/rockblock960x.c`.
2. Add tests in `tests/` that drive the mock port. Cover the happy path, bad arguments, modem errors and timeouts.
3. Mirror it in Python: a prototype in `python/rockblock960x/_native.py` and a method in `python/rockblock960x/__init__.py`, which raises `RockBlock960xError` on failure. If Python needs a new struct field or limit, add a helper to `python/rb960x_python.c`.
4. Update README.md if it's something users will reach for, and add an example if it's a major feature.
5. Regenerate the docs with `cmake --build build --target docs` (needs Doxygen and Graphviz) and commit `docs/`.
6. To bump the version, run `python3 scripts/version.py set X.Y.Z`. The macros in `rockblock960x.h` are the source of truth.

## Arduino and PlatformIO

The same repo is the Arduino library (`library.properties`) and the PlatformIO library (`library.json`, `srcDir: src`). Neither is built in CI.

- **Everything in `src/` is compiled on Arduino.** A new `.c` or `.cpp` file there must build on a bare microcontroller toolchain, with no POSIX or Windows headers, or be guarded with `#ifdef`. Desktop serial ports live in `ports/` for that reason.
- **The public header is `rockblock960x.h`**, the one listed in both manifests. It must stay includable from C++ (`extern "C"`) and pull in no platform headers. Arduino-only C++ (the `Stream &` overload of `rb960xBegin()`) sits under `#if defined(ARDUINO) && defined(__cplusplus)` at the end of the header.
- **The Arduino port uses any `Stream`.** The sketch calls `begin()` on the serial port itself, so the port ignores the baud argument.
- **Keep RAM in mind.** The context is static (`static rb960x_t rb;`) and there's no heap. Buffer sizes come from `rockblock960x_config.h`, so don't grow them casually: AVR boards have only a few KB of RAM. Users override them with `-D` flags or PlatformIO `build_flags`.
- **Examples:** Arduino sketches go in their own folder (`examples/<Name>/<Name>.ino`). The C examples in `examples/*.c` are for desktop builds only.
- **Versions:** both manifests carry the version. Change it only with `scripts/version.py`.

## Raspberry Pi Pico

`ports/pico` is the pico-sdk port. The top-level `CMakeLists.txt` hands over to `ports/pico/CMakeLists.txt` when it finds `pico_stdlib` (or `RB960X_PORT=pico`), which defines `rockblock960x` as an INTERFACE library, like the SDK's own. It lists the driver's sources itself, so update it when adding one to `src/`.

- **Build check:** `PICO_SDK_PATH=... cmake -S examples/pico -B build-pico && cmake --build build-pico`. Works with pico-sdk 1.5.1 and 2.x; keep to APIs both have.
- **Receive buffer:** only the UART interrupt writes `head`, and only the reader writes `tail`, so there is no lock. Keep it that way.

## Releasing the Python package

`.github/workflows/publish.yml` builds one wheel per platform and publishes them to PyPI as `rockblock960x`. PyPI never accepts the same version twice, so check before tagging.

1. Run `python3 scripts/version.py set X.Y.Z`, then get that merged to `master`.
2. Optionally run the workflow by hand with TestPyPI ticked, and install the result from there.
3. Tag the merge commit `vX.Y.Z` and push the tag. That publishes to PyPI and creates the GitHub release. The workflow stops if the tag and the version differ.

`python/README.md` is the PyPI page, so use absolute links in it. `python/tests/smoke.py` is run against every wheel.

## Before opening a PR

CI only builds and tests the C library, builds the Pico example and does a smoke install of the Python package. Check these yourself:

- **Version:** `python3 scripts/version.py` passes.
- **Docs:** `docs/` is regenerated if the public API or its comments changed.
- **Python:** after a C API change, `pip install ./python` succeeds and the new call works from Python.
- **Arduino:** if you touched `src/at_port_arduino.cpp`, `src/at_port.h` or anything an Arduino build includes, compile `examples/Basic/Basic.ino` with `arduino-cli` or PlatformIO if it's installed. Otherwise say it wasn't checked.
- **Off limits:** `third_party/` (vendored, keep it as upstream ships it) and anything in `docs/` by hand.

## Modem behaviour worth knowing

- **Models:** the 9602 and 9603 are SBD only. The 9604 adds cellular, switchable as a RAT, and a built-in u-blox GNSS receiver. Model-specific functions must return an error on other models.
- **RAT switches:** a switch resets the module (`AT+CFUN=16`). Settings made by init can be lost, and things the module turns off on reset (such as GNSS) stay off. `rb960xSwitchRat()` owns that sequence.
- **Baud rate:** 115200 for the 9604, 19200 for the 9602 and 9603.
- **SBD data:** writes and reads are binary with a 2-byte checksum. MO is limited to 340 bytes and MT to 270.
- **Credits:** an SBD session (`AT+SBDIX`) uses Iridium credits on a real modem. Never run send examples or sessions against hardware unless the user asks.

## Hardware

For wiring, pinouts, power, interface levels, baud rates and antennas, read Ground Control's public hardware docs. Don't guess:

- RockBLOCK 9604 and 9604 Mini hardware (pinouts, power, LEDs, schematics): https://docs.groundcontrol.com/iot/rockblock-9604/hardware
- RockBLOCK 9604 overview and specification: https://docs.groundcontrol.com/iot/rockblock-9604
- RockBLOCK 9602/9603: https://docs.groundcontrol.com/iot/rockblock

### RockBLOCK 9604 board

- **Antennas:** there are two SMA connectors, one for cellular and one for Iridium/GNSS. Iridium and GNSS share one RF path.
- **Built-in patch antenna:** there's an Iridium/GNSS patch antenna on the opposite side of the board from the Iridium 9604 modem. By default a short uFL-to-uFL cable connects the modem to it. To use an external antenna on the Iridium/GNSS SMA instead, swap in a longer uFL-to-uFL cable that runs to the SMA. If Iridium signal or GNSS fixes are poor with an external antenna fitted, check which way the uFL is jumpered first.
- **SIM:** a nano SIM slot for cellular.
- **USB-C:** there are two ports. The left one is the primary port, giving serial Tx/Rx with the 9604. This is the port the library and examples use. The right one is the accessory port: the module's own native USB, as on u-blox cellular modules such as SARA. The library doesn't use it and there are no plans to, so the hardware docs list it as "reserved for future use". Users who know the u-blox cellular side may find it useful, but don't send ordinary users there.
- **Shared serial:** the USB serial interface and the 26-pin header share the 9604's one serial interface. The hardware docs warn that connecting both at once may damage the board, so never suggest it.

### RockBLOCK 9604 Mini

The most basic board: an Iridium 9604 with two SMA connectors (one for Iridium/GNSS, one for cellular) and a nano SIM slot for cellular. It has no power circuitry. It is designed to be mounted or soldered onto the customer's own hardware, which supplies power and the serial connection. If something goes wrong on a Mini, suspect the host's power supply and wiring as well as the driver.

The Mini's connector has no RTS/CTS lines, so it needs flow control off. That's the driver's default (`RB960X_FLOW_CONTROL` 0 in `rockblock960x_config.h`). Keep it that way.

The driver treats the Mini and the full board the same. Both are a 9604 to the library.

The driver's own comments in `src/` record the modem behaviour the code depends on (timings, reply formats, quirks). Check them before changing how a command is handled.

No hardware is needed to develop or test. To try changes on a real modem, the examples take `-d <serial device>` (e.g. `/dev/ttyUSB0`), and `python/examples/rockblock.py` covers most features. Put machine-specific details (which port, which modem is attached) in `CLAUDE.local.md`, which is gitignored, not in this file.

## Public repo

This repository is public. Don't commit or paste into issues or PRs:

- Content from Iridium's AT command guides or other documents under NDA. Keep them outside the repo and describe behaviour in your own words in code comments.
- IMEIs, ICCIDs, serial numbers, credentials or captured traffic from real devices. Use made-up values in tests.
- Internal tool names, hostnames, customer names or links to private systems.
