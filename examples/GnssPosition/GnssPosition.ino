/*
 * RockBLOCK-960x GNSS position example (RockBLOCK 9604 only).
 *
 * Turns on the 9604's built-in GNSS receiver and prints a position fix
 * every few seconds. It polls without blocking, so loop() stays free for
 * the rest of your program. Set sendFixOverSbd to true to also send the
 * first fix over Iridium SBD (that costs credits).
 *
 * Getting a fix is free. The receiver shares the Iridium antenna, so it
 * needs the same clear view of the sky. A first fix from cold usually
 * takes 30 s to a minute.
 *
 * Written for the RockBLOCK 9604 on an Arduino Nano ESP32, with the
 * RockBLOCK on Serial1 at 115200 baud. Wiring is the same as the
 * SendReceive example.
 */
#include <rockblock960x.h>
#include <string.h>

#define RB960X_BAUD_RATE 115200

/* true: send the first valid fix over SBD as "lat,lon,altM,sats,accM".
 * false (the default): only print fixes, which costs nothing. */
const bool sendFixOverSbd = false;

/* The context lives in static memory */
static rb960x_t rb;

/* RockBLOCK 9604 26-pin connector (pin numbers are the RockBLOCK's):
 *   pin 16 PWR_ON_IN : the 9604's PWR_ON pulse input.
 *   pin 22 nCHG_EN   : active low, LOW lets the super capacitors charge.
 *   pin 10 TXD       : input to the RockBLOCK  <- Nano D1 (TX, Serial1)
 *   pin 12 RXD       : output from the RockBLOCK -> Nano D0 (RX, Serial1)
 * Signals are 3V3, which suits the Nano ESP32 directly. */
const int powerOnPin = D2;
const int chargeEnablePin = D3;

/* PWR_ON_IN rests LOW and a 0.1 to 0.9 s low-to-high pulse switches the
 * 9604 on (see the RockBLOCK 9604 hardware docs).
 * See the SendReceive example for switching it off. */
const int powerOnIdleLevel = LOW;
const int powerOnPulseLevel = HIGH;
const unsigned long powerOnPulseMs = 500UL;

/* The super capacitors take around 40 s to charge from flat; wait a
 * little longer before talking to the modem. */
const unsigned long chargeDelayMs = 45000UL;

/* How often to ask the receiver for a fix. Each poll is a local AT
 * command, so it's free. */
const unsigned long pollIntervalMs = 5000UL;

static bool gnssOn = false;
static unsigned long lastPollMs = 0;
static unsigned long gnssOnMs = 0;
static bool firstFixReported = false;
static bool fixSent = false;

static void debugHandler(atDebugDir_t dir, const char *data, size_t len, void *userData)
{
    (void)userData;
    Serial.print((dir == AT_DEBUG_TX) ? "TX > " : "RX < ");
    Serial.write(reinterpret_cast<const uint8_t *>(data), len);
    Serial.println();
}

/* Write a fixed-point value, e.g. degrees x 10^7 with places = 7, into
 * dst as a decimal string. Integer maths only, so it also works on boards
 * whose printf has no floating point (such as AVR). */
static void formatFixed(char *dst, size_t dstSize, int32_t value, uint8_t places)
{
    uint32_t scale = 1UL;
    uint8_t i = 0U;
    bool negative = (value < 0);
    /* Negate as unsigned so INT32_MIN doesn't overflow. */
    uint32_t magnitude = (negative == true) ? (0UL - static_cast<uint32_t>(value)) : static_cast<uint32_t>(value);

    for (i = 0U; i < places; i++)
    {
        scale *= 10UL;
    }

    snprintf(dst, dstSize, "%s%lu.%0*lu", (negative == true) ? "-" : "",
             static_cast<unsigned long>(magnitude / scale), static_cast<int>(places),
             static_cast<unsigned long>(magnitude % scale));
}

static void printFix(const rb960xGnssFix_t *fix)
{
    char lat[16];
    char lon[16];
    char text[32];

    formatFixed(lat, sizeof(lat), fix->latitude, 7U);
    formatFixed(lon, sizeof(lon), fix->longitude, 7U);

    Serial.print("Fix:        ");
    Serial.println((fix->fixType == RB960X_GNSS_FIX_3D) ? "3D" : "2D");
    Serial.print("Position:   ");
    Serial.print(lat);
    Serial.print(", ");
    Serial.println(lon);

    formatFixed(text, sizeof(text), fix->altitudeMm, 3U);
    Serial.print("Altitude:   ");
    Serial.print(text);
    Serial.println(" m");

    formatFixed(text, sizeof(text), static_cast<int32_t>(fix->horizontalAccuracyMm), 3U);
    Serial.print("Accuracy:   ");
    Serial.print(text);
    Serial.println(" m horizontal");

    Serial.print("Satellites: ");
    Serial.print(static_cast<unsigned int>(fix->satellites));
    formatFixed(text, sizeof(text), static_cast<int32_t>(fix->pdop), 2U);
    Serial.print(" (PDOP ");
    Serial.print(text);
    Serial.println(")");

    if (fix->timeValid == true)
    {
        snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u",
                 static_cast<unsigned int>(fix->year), static_cast<unsigned int>(fix->month),
                 static_cast<unsigned int>(fix->day), static_cast<unsigned int>(fix->hour),
                 static_cast<unsigned int>(fix->minute), static_cast<unsigned int>(fix->second));
        Serial.print("UTC:        ");
        Serial.println(text);
    }
}

/* Send the fix as text over SBD: one session, one attempt. Returns true
 * once it has been sent. */
static bool sendFix(const rb960xGnssFix_t *fix)
{
    char lat[16];
    char lon[16];
    char payload[64];
    rb960xSessionResult_t session;
    rb960xStatus_t status = RB960X_OK;
    uint8_t bars = 0;

    memset(&session, 0, sizeof(session));
    formatFixed(lat, sizeof(lat), fix->latitude, 7U);
    formatFixed(lon, sizeof(lon), fix->longitude, 7U);
    snprintf(payload, sizeof(payload), "%s,%s,%ld,%u,%lu", lat, lon,
             static_cast<long>(fix->altitudeMm / 1000L), static_cast<unsigned int>(fix->satellites),
             static_cast<unsigned long>(fix->horizontalAccuracyMm / 1000UL));

    /* Fresh signal reading (free), then the quick readiness check. */
    status = rb960xGetSignal(&rb, true, &bars);

    if (status == RB960X_OK)
    {
        status = rb960xSessionReady(&rb);
    }

    if (status == RB960X_OK)
    {
        status = rb960xWriteMoBuffer(&rb, payload, strlen(payload));
    }

    if (status == RB960X_OK)
    {
        Serial.print("Sending \"");
        Serial.print(payload);
        Serial.println("\" over SBD...");
        status = rb960xInitiateSession(&rb, false, RB960X_SBDIX_TIMEOUT_MS, &session);
    }

    if (status == RB960X_OK)
    {
        Serial.print("Sent (MOMSN ");
        Serial.print(static_cast<unsigned int>(session.momsn));
        Serial.println(")");
    }
    else if (status == RB960X_ERR_SESSION)
    {
        Serial.print("Session failed: ");
        Serial.println(rb960xMoStatusText(session.moResult));
    }
    else
    {
        Serial.print("Not sent yet (status ");
        Serial.print(static_cast<int>(status));
        Serial.println("), will try again with the next fix");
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

    /* No answer: the 9604 is powered but switched off. Pulse PWR_ON to
     * switch it on, then try again. */
    if (status == RB960X_ERR_TIMEOUT)
    {
        Serial.println("No answer: pulsing PWR_ON to switch the 9604 on...");
        digitalWrite(powerOnPin, powerOnPulseLevel);
        delay(powerOnPulseMs);
        digitalWrite(powerOnPin, powerOnIdleLevel);
        status = rb960xBegin(&rb, Serial1, debugHandler);
    }

    if ((status == RB960X_OK) && (rb.model != RB960X_MODEL_9604))
    {
        Serial.println("GNSS needs a RockBLOCK 9604");
        status = RB960X_ERR_INVALID_MODEL;
    }

    /* Sending needs Satellite (SBD) mode. Switch before turning GNSS on:
     * a RAT switch resets the module, which turns the receiver off. */
    if ((status == RB960X_OK) && (sendFixOverSbd == true) && (rb.ratMode != RB960X_RAT_SBD))
    {
        Serial.println("Switching to SBD mode...");
        status = rb960xSwitchRat(&rb, RB960X_RAT_SBD);
    }

    if (status == RB960X_OK)
    {
        /* GNSS works in either RAT mode. */
        status = rb960xGnssPowerOn(&rb);
    }

    if (status == RB960X_OK)
    {
        gnssOn = true;
        gnssOnMs = millis();
        lastPollMs = gnssOnMs;
        Serial.println("GNSS on: waiting for a fix (needs a clear view of the sky)...");
    }
    else
    {
        Serial.print("Set-up failed: ");
        Serial.println(static_cast<int>(status));
    }
}

void loop()
{
    rb960xGnssFix_t fix;
    rb960xStatus_t status = RB960X_OK;

    if ((gnssOn != true) || ((millis() - lastPollMs) < pollIntervalMs))
    {
        /* Not time to poll yet: the rest of your program runs here. */
        return;
    }

    lastPollMs = millis();
    /* Returns at once with the receiver's latest solution. */
    status = rb960xGnssGetFix(&rb, &fix);

    if ((status == RB960X_OK) && (fix.valid == true))
    {
        if (firstFixReported != true)
        {
            Serial.print("First fix after ");
            Serial.print((lastPollMs - gnssOnMs) / 1000UL);
            Serial.println(" s");
            firstFixReported = true;
        }

        printFix(&fix);

        if ((sendFixOverSbd == true) && (fixSent != true))
        {
            fixSent = sendFix(&fix);
        }
    }
    else if (status == RB960X_OK)
    {
        Serial.print("No fix yet, ");
        Serial.print(static_cast<unsigned int>(fix.satellites));
        Serial.println(" satellite(s) used");
    }
    else if ((status == RB960X_ERR_PROTOCOL) || (status == RB960X_ERR_TIMEOUT))
    {
        /* Just after power-on the receiver may not answer the first polls:
         * treat it as no fix yet. */
        Serial.println("Receiver not answering yet");
    }
    else
    {
        Serial.print("GNSS poll failed: ");
        Serial.println(static_cast<int>(status));
    }
}
