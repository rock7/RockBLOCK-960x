/*
 * RockBLOCK 9604 on a Raspberry Pi Pico.
 *
 * Finds the modem, prints its details, then prints the signal strength
 * every 30 seconds. Built with -DRB960X_EXAMPLE_SEND=ON it also sends one
 * message without blocking, and prints any mobile-terminated (MT) message
 * that comes back. Sending uses credits, so it's off by default.
 *
 * Wiring (the RockBLOCK names its pins from the host's side, so TX goes to
 * TXD and RX to RXD):
 *   Pico GP4 (TX)  -> RockBLOCK pin 10 TXD (its input)
 *   Pico GP5 (RX)  <- RockBLOCK pin 12 RXD (its output)
 *   Pico VBUS      -> RockBLOCK pin 2 5V
 *   Pico GND       -- RockBLOCK pin 3 GND
 *
 * Don't connect the RockBLOCK's USB-C port at the same time: it shares the
 * 9604's serial interface with these pins, and using both may damage it.
 */
#include "rockblock960x.h"

#include "pico/stdlib.h"

#include <stdio.h>
#include <string.h>

/* 115200 for the 9604; the 9602 and 9603 need 19200. */
#define MODEM_BAUD 115200U

static const atPortPicoUart_t modemUart = { .uart = 1, .txPin = 4, .rxPin = 5 };

/* The super capacitors take around 40 s to charge from flat, and the modem
 * can't transmit until they have. */
#define CHARGE_MS 45000U

#define BEGIN_RETRY_MS 5000U
#define SIGNAL_INTERVAL_MS 30000U

static const char message[] = "Hello from a Pico";

static rb960x_t rb;
static bool sendPending = (EXAMPLE_SEND != 0);
static bool mtPending = false; /* An MT message is ready to read. */

static uint32_t nowMs(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static void traceHandler(atDebugDir_t dir, const char *data, size_t len, void *userData)
{
    (void)userData;
    printf("%s %.*s\n", (dir == AT_DEBUG_TX) ? "TX >" : "RX <", (int)len, data);
}

/* Say what to check when rb960xBegin() fails. */
static void explainFailure(rb960xStatus_t status)
{
    const uint32_t received = rb960xBytesReceived(&rb);

    printf("No modem yet: %s\n", rb960xStatusText(status));

    if (status != RB960X_ERR_TIMEOUT)
    {
        /* The status says it all. */
    }
    else if (received == 0U)
    {
        printf("  Nothing received. If it's still charging, wait. Otherwise check the power, and\n"
               "  that GP%u goes to pin 10 (TXD) and GP%u to pin 12 (RXD), not the other way round.\n",
               (unsigned int)modemUart.txPin, (unsigned int)modemUart.rxPin);
    }
    else
    {
        printf("  %lu bytes received, but no reply to AT. Check the baud rate.\n", (unsigned long)received);
    }
}

/* Runs inside rb960xProcess(). Reading the MT message is left to the main
 * loop, to keep this short. */
static void sessionDone(rb960x_t *modem, rb960xStatus_t status, const rb960xSessionResult_t *result, void *userData)
{
    (void)modem;
    (void)userData;

    if (status == RB960X_OK)
    {
        printf("Sent (MOMSN %u)\n", (unsigned int)result->momsn);
    }
    else if (status == RB960X_ERR_SESSION)
    {
        printf("Session failed: %s\n", rb960xMoStatusText(result->moResult));
    }
    else
    {
        printf("Session error: %s\n", rb960xStatusText(status));
    }

    /* An MT message can arrive even if sending failed. */
    mtPending = ((result != NULL) && (result->mtStatus == 1U));
}

static void printMtMessage(void)
{
    static char buf[RB960X_MT_MAX];
    size_t length = 0U;
    rb960xStatus_t status = rb960xReadMtBuffer(&rb, buf, sizeof(buf), &length);

    if (status == RB960X_OK)
    {
        printf("Received %u bytes: %.*s\n", (unsigned int)length, (int)length, buf);
    }
    else
    {
        printf("Reading the MT message failed: %s\n", rb960xStatusText(status));
    }
}

/* Start the one session this example runs. It isn't retried if it fails,
 * as every session can cost credits. */
static void startSend(void)
{
    rb960xStatus_t status = rb960xWriteMoBuffer(&rb, message, strlen(message));

    if (status == RB960X_OK)
    {
        status = rb960xInitiateSessionAsync(&rb, false, RB960X_SBDIX_TIMEOUT_MS, sessionDone, NULL);
    }

    if (status == RB960X_OK)
    {
        printf("Sending \"%s\"...\n", message);
        sendPending = false;
    }
    else
    {
        printf("Couldn't start the session: %s\n", rb960xStatusText(status));
    }
}

/* Take a fresh signal reading (free, but blocks for a few seconds), and
 * send the message if there's enough signal. */
static void checkSignal(void)
{
    uint8_t bars = 0U;
    rb960xStatus_t status = rb960xGetSignal(&rb, true, &bars);

    if (status != RB960X_OK)
    {
        printf("Signal check failed: %s\n", rb960xStatusText(status));
    }
    else
    {
        printf("Signal: %u/5\n", (unsigned int)bars);

        if ((sendPending == true) && (bars >= RB960X_MIN_SIGNAL_BARS) && (nowMs() >= CHARGE_MS))
        {
            startSend();
        }
    }

    if (atPortPicoLostBytes(modemUart.uart) != 0U)
    {
        printf("Warning: %lu received bytes lost\n", (unsigned long)atPortPicoLostBytes(modemUart.uart));
    }
}

int main(void)
{
    rb960xStatus_t status = RB960X_OK;
    uint32_t lastSignalMs = 0U;

    stdio_init_all();

    /* Anything printed before a terminal opens the USB port is lost, so
     * give it a few seconds. */
    while ((stdio_usb_connected() != true) && (nowMs() < 5000U))
    {
        sleep_ms(10);
    }

    printf("Looking for the RockBLOCK (it takes about 40 s to charge and start from cold)...\n");

    do
    {
        status = rb960xBegin(&rb, &modemUart, MODEM_BAUD, (EXAMPLE_TRACE != 0) ? traceHandler : NULL, NULL);
        if (status != RB960X_OK)
        {
            explainFailure(status);
            sleep_ms(BEGIN_RETRY_MS);
        }
    } while (status != RB960X_OK);

    printf("Model:  %s\n", rb960xModelText(rb.model));
    printf("IMEI:   %s\n", rb.imei);
    printf("Serial: %s\n", rb.serial);
    if (rb.model == RB960X_MODEL_9604)
    {
        printf("RAT:    %s\n", rb960xRatModeText(rb.ratMode));
    }

    checkSignal();
    lastSignalMs = nowMs();

    for (;;)
    {
        rb960xProcess(&rb);

        if (rb.sessionPending == true)
        {
            /* Your own work can carry on here while the session runs. */
        }
        else if (mtPending == true)
        {
            mtPending = false;
            printMtMessage();
        }
        else if ((nowMs() - lastSignalMs) >= SIGNAL_INTERVAL_MS)
        {
            checkSignal();
            lastSignalMs = nowMs();
        }
        else
        {
            /* Nothing due. */
        }

        sleep_ms(10);
    }
}
