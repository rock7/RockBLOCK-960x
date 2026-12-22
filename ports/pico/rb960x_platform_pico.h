/**
 * @file rb960x_platform_pico.h
 * @brief DELAY_MS() and MILLIS() for the Raspberry Pi Pico (pico-sdk).
 *
 * src/util.h includes this when RB960X_PLATFORM_HEADER names it, which the
 * rockblock960x CMake target does for a Pico build.
 */

#ifndef RB960X_PLATFORM_PICO_H
#define RB960X_PLATFORM_PICO_H

#include <stdint.h>

#include "pico/time.h"

/** Blocking delay in milliseconds. Interrupts still run, so received bytes
 * are still buffered. */
#define DELAY_MS(ms) sleep_ms((uint32_t)(ms))

/** Milliseconds since boot. Wraps after about 49 days; subtract two
 * readings as uint32_t to get the time between them. */
#define MILLIS() to_ms_since_boot(get_absolute_time())

#endif /* RB960X_PLATFORM_PICO_H */
