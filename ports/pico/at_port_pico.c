/**
 * @file at_port_pico.c
 * @brief Raspberry Pi Pico (pico-sdk) port for the AT client: implements
 *        the portable API in at_port.h on one of the chip's UARTs.
 *
 * The UART's own receive FIFO holds 32 bytes, which fill in under 3 ms at
 * 115200 baud: far less than the gaps between the driver's reads. So the
 * UART's interrupt moves bytes into a larger buffer as they arrive. Writes
 * wait for space in the transmit FIFO, as commands and SBD messages are
 * short.
 *
 * The interrupt runs on whichever core called atPortOpen(). Close the port
 * from the same core.
 */

#include "at_port.h"

#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "pico/time.h"

#include <limits.h>
#include <stdbool.h>
#include <string.h>

#if (RB960X_PICO_RX_BUF_SIZE < 32) || ((RB960X_PICO_RX_BUF_SIZE & (RB960X_PICO_RX_BUF_SIZE - 1)) != 0)
#error "RB960X_PICO_RX_BUF_SIZE must be a power of two, 32 or more"
#endif

/* One UART's receive buffer. head and tail count bytes in and out and are
 * never wrapped to the buffer size, so head - tail is the number waiting.
 * Only the interrupt writes head and only the reader writes tail, so they
 * need no lock. */
typedef struct
{
    bool open;
    uint8_t txPin;
    uint8_t rxPin;
    volatile uint32_t head;
    volatile uint32_t tail;
    volatile uint32_t lost;
    uint8_t rx[RB960X_PICO_RX_BUF_SIZE];
} picoPort_t;

static picoPort_t ports[NUM_UARTS];

/* The port a handle was opened on, or NULL once closed. */
static picoPort_t *portOf(const atPortHandle_t *p)
{
    return (picoPort_t *)p->sys.ptr;
}

static uart_inst_t *uartOf(const picoPort_t *pp)
{
    return (pp == &ports[0]) ? uart0 : uart1;
}

static uint irqOf(const picoPort_t *pp)
{
    return (pp == &ports[0]) ? (uint)UART0_IRQ : (uint)UART1_IRQ;
}

/* Move everything in the UART's FIFO into the receive buffer. Bytes that
 * don't fit are still read, or the interrupt would fire again at once.
 *
 * Bytes with framing errors are kept: they are what a wrong baud rate looks
 * like, and rb960xBytesReceived() should count them. */
static void drainFifo(picoPort_t *pp)
{
    uart_inst_t *uart = uartOf(pp);
    uint32_t head = pp->head;
    uint32_t lost = pp->lost;

    while (uart_is_readable(uart))
    {
        const uint32_t data = uart_get_hw(uart)->dr;

        if ((data & UART_UARTDR_OE_BITS) != 0U)
        {
            /* The FIFO overflowed before this byte. */
            lost++;
        }

        if ((head - pp->tail) < RB960X_PICO_RX_BUF_SIZE)
        {
            pp->rx[head % RB960X_PICO_RX_BUF_SIZE] = (uint8_t)data;
            head++;
        }
        else
        {
            lost++;
        }
    }

    /* Store the bytes before the count that says they're there: the reader
     * may be on the other core. */
    __dmb();
    pp->head = head;
    pp->lost = lost;
}

static void uart0Isr(void)
{
    drainFifo(&ports[0]);
}

static void uart1Isr(void)
{
    drainFifo(&ports[1]);
}

static int picoWrite(void *userData, const void *data, size_t len)
{
    const picoPort_t *pp = portOf((const atPortHandle_t *)userData);

    if ((pp == NULL) || (len > (size_t)INT_MAX))
    {
        return -1; /* closed */
    }

    uart_write_blocking(uartOf(pp), (const uint8_t *)data, len);
    return (int)len;
}

static int picoRead(void *userData, void *buf, size_t len)
{
    picoPort_t *pp = portOf((const atPortHandle_t *)userData);
    uint8_t *out = (uint8_t *)buf;
    uint32_t head = 0U;
    uint32_t tail = 0U;
    size_t n = 0U;

    if (pp == NULL)
    {
        return -1; /* closed */
    }

    head = pp->head;
    tail = pp->tail;
    __dmb(); /* Read the count before the bytes it covers. */

    /* At most RB960X_PICO_RX_BUF_SIZE bytes, so n fits an int. */
    while ((n < len) && (tail != head))
    {
        out[n] = pp->rx[tail % RB960X_PICO_RX_BUF_SIZE];
        tail++;
        n++;
    }

    __dmb(); /* Finish with the bytes before giving their space back. */
    pp->tail = tail;
    return (int)n;
}

static void picoYield(void *userData)
{
    (void)userData;
    sleep_ms(1);
}

/* True if gpio can be the UART's TX (offset 0) or RX (offset 1). Each group
 * of four GPIOs starts with a TX and an RX, and the groups go to UART0,
 * UART1, UART1, UART0 in turn. */
static bool pinSuitsUart(uint8_t gpio, uint8_t uart, uint8_t offset)
{
    return (gpio < NUM_BANK0_GPIOS) && ((gpio % 4U) == offset) && ((((gpio + 4U) / 8U) % 2U) == uart);
}

int atPortOpen(atPortHandle_t *p, atPortDevice_t device, uint32_t baud)
{
    picoPort_t *pp = NULL;
    uart_inst_t *uart = NULL;
    uint irq = 0U;

    if (p == NULL)
    {
        return -1;
    }

    memset(p, 0, sizeof(*p));
    p->port.userData = p;
    p->port.write = picoWrite;
    p->port.read = picoRead;
    p->port.yield = picoYield;

    if ((device == NULL) || (baud == 0U) || (device->uart >= NUM_UARTS) ||
        (pinSuitsUart(device->txPin, device->uart, 0U) != true) ||
        (pinSuitsUart(device->rxPin, device->uart, 1U) != true))
    {
        return -1;
    }

    pp = &ports[device->uart];
    uart = uartOf(pp);
    irq = irqOf(pp);

    /* The pico-sdk panics if the interrupt already has a handler. */
    if ((pp->open == true) || (irq_get_exclusive_handler(irq) != NULL) || irq_has_shared_handler(irq))
    {
        return -1;
    }

    pp->open = true;
    pp->txPin = device->txPin;
    pp->rxPin = device->rxPin;
    pp->head = 0U;
    pp->tail = 0U;
    pp->lost = 0U;

    /* Connect RX before the UART starts. Until a pin is connected the UART
     * sees its input as low, which it takes for a start bit, and a stray
     * byte arrives. The pull-up holds RX at its idle level, so an
     * unconnected pin doesn't pick up noise. Either would look like a modem
     * at the wrong baud rate. */
    gpio_pull_up(pp->rxPin);
    gpio_set_function(pp->rxPin, GPIO_FUNC_UART);

    /* 8N1 with no flow control. TX is connected afterwards, so it goes
     * straight to its idle level. The pull-up stays on after the port is
     * closed and keeps TX there. Without it TX drops low until the port is
     * opened again, and the modem can miss the first command. */
    (void)uart_init(uart, baud);
    gpio_pull_up(pp->txPin);
    gpio_set_function(pp->txPin, GPIO_FUNC_UART);

    irq_set_exclusive_handler(irq, (device->uart == 0U) ? uart0Isr : uart1Isr);
    irq_set_enabled(irq, true);
    uart_set_irq_enables(uart, true, false);

    p->sys.ptr = pp;
    return 0;
}

void atPortClose(atPortHandle_t *p)
{
    picoPort_t *pp = (p != NULL) ? portOf(p) : NULL;

    if (pp != NULL)
    {
        const uint irq = irqOf(pp);

        p->sys.ptr = NULL;
        uart_set_irq_enables(uartOf(pp), false, false);
        irq_set_enabled(irq, false);
        irq_remove_handler(irq, (pp == &ports[0]) ? uart0Isr : uart1Isr);

        /* Let the last byte go before the UART is reset. */
        uart_tx_wait_blocking(uartOf(pp));
        gpio_deinit(pp->txPin);
        gpio_deinit(pp->rxPin);
        uart_deinit(uartOf(pp));
        pp->open = false;
    }
}

const atPort_t *atPortGet(const atPortHandle_t *p)
{
    return (p != NULL) ? &p->port : NULL;
}

uint32_t atPortPicoLostBytes(uint8_t uart)
{
    return (uart < NUM_UARTS) ? ports[uart].lost : 0U;
}
