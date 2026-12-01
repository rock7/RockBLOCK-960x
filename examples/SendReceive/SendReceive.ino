/*
 * RockBLOCK-960x send and receive example.
 *
 * Sends "Hello World!" once over Iridium SBD, and prints any
 * mobile-terminated (MT) message that comes back. Every session also
 * checks the gateway for MT messages, so while the gateway reports more
 * queued, the sketch runs further (empty) sessions to collect them.
 *
 * Every session can cost credits. This sketch never polls on a timer: it
 * only starts a session to send its message or to collect queued MT
 * messages. Signal checks are local commands and are free.
 *
 * Written for the RockBLOCK 9604 on an Arduino Nano ESP32, with the
 * RockBLOCK on Serial1 at 115200 baud. Other boards work too: any Stream
 * does, but ESP32 boards need the UART pins given to Serial1.begin().
 */
#include <rockblock960x.h>
#include <string.h>

#define RB960X_BAUD_RATE 115200

/* The context lives in static memory */
static rb960x_t rb;

/* RockBLOCK 9604 26-pin connector (pin numbers are the RockBLOCK's):
 *   pin 16 PWR_ON_IN : the 9604's PWR_ON pulse input (see below).
 *   pin 22 nCHG_EN   : active low, LOW lets the super capacitors charge.
 *   pin 10 TXD       : input to the RockBLOCK  <- Nano D1 (TX, Serial1)
 *   pin 12 RXD       : output from the RockBLOCK -> Nano D0 (RX, Serial1)
 * Signals are 3V3, which suits the Nano ESP32 directly. */
const int powerOnPin = D2;
const int chargeEnablePin = D3;

/* PWR_ON_IN rests LOW and takes a low-to-high pulse: 0.1 to 0.9 s
 * switches the 9604 on, 1.5 s or more switches it off (see the RockBLOCK
 * 9604 hardware docs). */
const int powerOnIdleLevel = LOW;
const int powerOnPulseLevel = HIGH;
const unsigned long powerOnPulseMs = 500UL;   /* Switch on: middle of 0.1 to 0.9 s. */
const unsigned long powerOffPulseMs = 2000UL; /* Switch off: comfortably over 1.5 s. */

/* After a switch-off pulse the 9604 detaches and saves its settings before
 * it goes quiet; give it this long before relying on it being off. */
const unsigned long powerOffSettleMs = 5000UL;

/* How long to wait before trying again after weak signal or a failed
 * session. Signal checks are free; failed sessions may not be. */
const unsigned long retryDelayMs = 30000UL;

/* The super capacitors take around 40 s to charge from flat; wait a
 * little longer before talking to the modem. */
const unsigned long chargeDelayMs = 45000UL;

static const char message[] = "Hello World!";

static bool modemReady = false;     /* rb960xBegin() and the RAT switch worked. */
static bool messagePending = true;  /* message hasn't been sent yet. */
static bool mtQueued = false;       /* The gateway has more MT messages waiting. */

/* Pulse PWR_ON_IN high for pulseMs, then return it low. */
static void pulsePowerOn(unsigned long pulseMs)
{
    digitalWrite(powerOnPin, powerOnPulseLevel);
    delay(pulseMs);
    digitalWrite(powerOnPin, powerOnIdleLevel);
}

/* Switch the 9604 on from its power-off state (0.1 to 0.9 s pulse). Only
 * call this when the modem isn't answering. */
static void switchOn(void)
{
    pulsePowerOn(powerOnPulseMs);
}

/* Gracefully switch the 9604 off (1.5 s or longer pulse): it detaches from
 * the network and saves its settings, then draws only microamps until
 * switchOn() or a power cycle. Don't call it during a session. */
static void switchOff(void)
{
    pulsePowerOn(powerOffPulseMs);
    delay(powerOffSettleMs);
}

static void debugHandler(atDebugDir_t dir, const char *data, size_t len, void *userData)
{
    (void)userData;
    Serial.print((dir == AT_DEBUG_TX) ? "TX > " : "RX < ");
    Serial.write(reinterpret_cast<const uint8_t *>(data), len);
    Serial.println();
}

/* Read the MT buffer and print what is in it. Reading also frees the
 * buffer, so the next session is allowed to start. */
static void printMtMessage(void)
{
    static char mtBuffer[RB960X_MT_MAX];
    size_t mtLength = 0;
    rb960xStatus_t status = rb960xReadMtBuffer(&rb, mtBuffer, sizeof(mtBuffer), &mtLength);

    if (status == RB960X_OK)
    {
        Serial.print("Received MT SBD (");
        Serial.print(static_cast<unsigned int>(mtLength));
        Serial.print(" bytes): ");
        Serial.write(reinterpret_cast<const uint8_t *>(mtBuffer), mtLength);
        Serial.println();
    }
    else if (status == RB960X_ERR_NO_MESSAGE)
    {
        Serial.println("MT buffer was empty");
    }
    else
    {
        Serial.print("Reading MT SBD failed: ");
        Serial.println(static_cast<int>(status));
    }
}

/* One session: sends message if it is still pending, and collects an MT
 * message if the gateway has one. Returns true if it is worth running
 * another session straight away. */
static bool runSession(void)
{
    rb960xSessionResult_t session;
    rb960xStatus_t status = RB960X_OK;
    bool sendingMessage = messagePending;

    memset(&session, 0, sizeof(session));

    if (sendingMessage == true)
    {
        status = rb960xWriteMoBuffer(&rb, message, strlen(message));
    }
    else
    {
        /* Nothing to send: make sure the old MO message isn't sent again. */
        status = rb960xClearBuffers(&rb, RB960X_BUFFER_MO);
    }

    if (status == RB960X_OK)
    {
        Serial.println((sendingMessage == true) ? "Sending MO SBD..." : "Checking for MT SBD...");
        status = rb960xInitiateSession(&rb, false, RB960X_SBDIX_TIMEOUT_MS, &session);
    }

    if (status == RB960X_OK)
    {
        if (sendingMessage == true)
        {
            Serial.print("Sent MO SBD (MOMSN ");
            Serial.print(static_cast<unsigned int>(session.momsn));
            Serial.println(")");
            messagePending = false;
        }
    }
    else if (status == RB960X_ERR_SESSION)
    {
        Serial.print("Session failed: MO status ");
        Serial.print(static_cast<unsigned int>(session.moStatus));
        Serial.print(" (");
        Serial.print(rb960xMoStatusText(session.moResult));
        Serial.println(")");
    }
    else
    {
        Serial.print("Session error: ");
        Serial.println(static_cast<int>(status));
    }

    /* Check the MT fields even after a failed MO. */
    if (((status == RB960X_OK) || (status == RB960X_ERR_SESSION)) && (session.mtStatus == 1U))
    {
        printMtMessage();
    }

    mtQueued = (session.mtQueued > 0U);

    if (mtQueued == true)
    {
        Serial.print("MT messages still queued at the gateway: ");
        Serial.println(static_cast<unsigned int>(session.mtQueued));
    }

    return (status == RB960X_OK);
}

void setup()
{
    /* Serial is native USB on the Nano ESP32: anything printed before the
     * host opens the port is lost, so wait (up to 5 s) for it. */
    Serial.begin(115200);
    unsigned long start = millis();
    while ((static_cast<bool>(Serial) != true) && ((millis() - start) < 5000UL))
    {
        delay(10);
    }

    /* Enable charging, and leave PWR_ON_IN idle (low). Write the level
     * before making the pin an output so it never glitches high. */
    pinMode(chargeEnablePin, OUTPUT);
    digitalWrite(chargeEnablePin, LOW);
    digitalWrite(powerOnPin, powerOnIdleLevel);
    pinMode(powerOnPin, OUTPUT);

    /* On the Nano ESP32, D0/D1 belong to Serial0 by default; Serial1 has
     * to be told which pins to use (RX, then TX). */
    Serial1.begin(RB960X_BAUD_RATE, SERIAL_8N1, D0, D1);

    Serial.println("Waiting 45 s for the super capacitors to charge...");
    delay(chargeDelayMs);

    /* Pass NULL instead of debugHandler to turn the AT trace off. */
    rb960xStatus_t status = rb960xBegin(&rb, Serial1, debugHandler);

    /* No answer: the 9604 is powered but in its off state (for example
     * after switchOff() or AT+CPWROFF). Pulse PWR_ON to switch it on, then
     * try again. */
    if (status == RB960X_ERR_TIMEOUT)
    {
        Serial.println("No answer: pulsing PWR_ON to switch the 9604 on...");
        switchOn();
        status = rb960xBegin(&rb, Serial1, debugHandler);
    }

    if (status == RB960X_OK)
    {
        Serial.print("IMEI: ");
        Serial.println(rb.imei);

        /* The 9604 must be in Satellite (SBD) mode, not LTE Cat M1. */
        if (rb.ratMode != RB960X_RAT_SBD)
        {
            Serial.println("Switching to SBD mode...");
            status = rb960xSwitchRat(&rb, RB960X_RAT_SBD);
        }
    }

    if (status == RB960X_OK)
    {
        modemReady = true;
    }
    else
    {
        Serial.print("Modem set-up failed: ");
        Serial.println(static_cast<int>(status));
    }
}

void loop()
{
    if ((modemReady != true) || ((messagePending != true) && (mtQueued != true)))
    {
        /* Nothing (more) to do. */
        return;
    }

    /* A fresh reading (AT+CSQ): free, and it means rb960xSessionReady()
     * below doesn't judge the sky on a stale value from power-up. */
    uint8_t bars = 0;
    rb960xStatus_t status = rb960xGetSignal(&rb, true, &bars);

    if (status == RB960X_OK)
    {
        Serial.print("Signal: ");
        Serial.print(static_cast<unsigned int>(bars));
        Serial.println("/5");
        status = rb960xSessionReady(&rb);
    }

    if (status == RB960X_ERR_MT_UNREAD)
    {
        /* A session would erase it: read it first, then try again. */
        printMtMessage();
    }
    else if (status == RB960X_ERR_NO_SIGNAL)
    {
        Serial.println("Not enough signal yet: is the antenna clear of the sky?");
        delay(retryDelayMs);
    }
    else if (status != RB960X_OK)
    {
        Serial.print("Signal check failed: ");
        Serial.println(static_cast<int>(status));
        delay(retryDelayMs);
    }
    else if (runSession() != true)
    {
        delay(retryDelayMs);
    }
    else
    {
        /* Session worked: loop round to collect any queued MT messages. */
    }

    if ((messagePending != true) && (mtQueued != true))
    {
        /* Nothing left to do: switch the 9604 off to save power. */
        Serial.println("Done: switching the 9604 off (PWR_ON held 2 s)...");
        switchOff();
        modemReady = false;
        Serial.println("9604 off. Reset the board to send again.");
    }
}
