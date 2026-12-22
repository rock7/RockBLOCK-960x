/**
 * @file at_port_pico.h
 * @brief What the Raspberry Pi Pico (pico-sdk) port opens: a UART and the
 *        two pins it's on.
 *
 * at_port.h includes this when AT_PORT_HEADER names it, which the
 * rockblock960x CMake target does for a Pico build. Like at_port.h, it
 * includes no platform headers.
 */

#ifndef AT_PORT_PICO_H
#define AT_PORT_PICO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Receive buffer for each UART, in bytes. Must be a power of two. The
 * default holds the longest reply (a full MT message on the 9604, about
 * 550 characters) with room to spare, so nothing is lost if the program is
 * busy while one arrives. At 115200 baud it fills in about 90 ms. */
#ifndef RB960X_PICO_RX_BUF_SIZE
#define RB960X_PICO_RX_BUF_SIZE 1024
#endif

/**
 * A UART and its pins. The Pico can put each UART on several pairs:
 * - UART0: TX on GPIO 0, 12, 16 or 28; RX on GPIO 1, 13, 17 or 29.
 * - UART1: TX on GPIO 4, 8, 20 or 24; RX on GPIO 5, 9, 21 or 25.
 *
 * TX and RX don't have to come from the same pair. Some of these GPIOs have
 * other jobs on a Pico board, so check its pinout. By default the pico-sdk
 * uses UART0 on GPIO 0 and 1 for stdio.
 *
 * Both pins keep their pull-ups on after the port is closed, so the modem
 * sees an idle line.
 */
typedef struct
{
    uint8_t uart;       /**< 0 for UART0 or 1 for UART1. */
    uint8_t txPin;      /**< GPIO number (not board pin) for TX: wire it to the RockBLOCK's TXD, an input. */
    uint8_t rxPin;      /**< GPIO number for RX: wire it to the RockBLOCK's RXD, an output. */
} atPortPicoUart_t;

/** Only read by atPortOpen(), so it doesn't have to stay valid afterwards. */
typedef const atPortPicoUart_t *atPortDevice_t;

/**
 * @brief Count the received bytes lost since a UART was last opened.
 *
 * Anything other than 0 means the program went too long without calling the
 * driver, so the receive buffer filled up (raise RB960X_PICO_RX_BUF_SIZE),
 * or kept interrupts off for too long. The UART doesn't say how many bytes
 * it lost in the second case, so each time counts as one.
 *
 * Can still be read after the port has been closed.
 *
 * @param[in] uart  0 or 1.
 *
 * @return Bytes lost, or 0 if @p uart is out of range.
 */
uint32_t atPortPicoLostBytes(uint8_t uart);

#ifdef __cplusplus
}
#endif

#endif /* AT_PORT_PICO_H */
