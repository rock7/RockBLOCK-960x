// Get a position from the RockBLOCK 9604's built-in GNSS receiver and,
// with -s, send it over Iridium SBD.
//
// The fix is sent as one short line of text, e.g.
//   51.50740,-0.12780,35,9,3,20261127T150405Z
// latitude, longitude (degrees, 5 decimal places, about 1 m), altitude (m),
// satellites used, horizontal accuracy (m) and UTC time. At under 50 bytes
// it usually costs one credit, and it reads as-is in Cloudloop.
//
// 9604 only. Needs a clear view of the sky: the GNSS receiver shares the
// Iridium antenna.
#include "rockblock960x.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <getopt.h>
#include <errno.h>
#include <limits.h>
#include "crossplatform.h"

static char _serialDevice[PATH_MAX];
// The 9604 uses 115200 baud.
static uint32_t _baudRate = 115200;
static bool _debug = false;
static bool _send = false;
static bool _keepOn = false;
static uint32_t _timeoutS = RB960X_GNSS_FIX_TIMEOUT_MS / 1000U;

typedef enum
{
    SUCCESS = 0,
    INVALID_ARGUMENTS,
    FAILED_TO_INITIALISE_SERIAL_PORT,
    FAILED_TO_INITIALISE_RB_INSTANCE,
    NOT_A_9604,
    FAILED_TO_SWITCH_RAT,
    FAILED_TO_START_GNSS,
    FAILED_TO_GET_FIX,
    FAILED_TO_GET_SIGNAL,
    FAILED_TO_SEND_SBD,
    FAILED_TO_SBD_SESSION_FAILED
} returnCode_t;

static struct option _longOptions[] =
{
    {"device", required_argument, 0, 'd'},
    {"baud", required_argument, 0, 'b'},
    {"timeout", required_argument, 0, 't'},
    {"send", no_argument, 0, 's'},
    {"keep-on", no_argument, 0, 'k'},
    {"debug", no_argument, 0, 'D'},
    {"help", no_argument, 0, 'h'},
    {0, 0, 0, 0}
};

static void printHelp(const char * progName)
{
    printf("Usage: %s -d <device> [-t <seconds>] [-s] [-k] [-D] [-h]\n", progName);
    printf("  -d, --device   Serial device to use (mandatory)\n");
    printf("  -b, --baud     Serial baud rate, default 115200 bps\n");
    printf("  -t, --timeout  Seconds to wait for a fix, default %u\n", (unsigned int)(RB960X_GNSS_FIX_TIMEOUT_MS / 1000U));
    printf("  -s, --send     Send the fix over SBD (costs credits)\n");
    printf("  -k, --keep-on  Leave the GNSS receiver on afterwards\n");
    printf("  -D, --debug    Enable debug on the standard output\n");
    printf("  -h, --help     Display this help message\n");
}

static void debugHandler(atDebugDir_t dir, const char * data, size_t len, void * userData)
{
    (void)userData;
    printf("%s %.*s\n", (dir == AT_DEBUG_TX) ? "TX >" : "RX <", (int)len, data);
}

// Write degrees x 10^7 as decimal degrees with 5 decimal places, using only
// integer maths (as a microcontroller without floating point would).
static int formatDegrees(char * dst, size_t dstSize, int32_t degreesE7)
{
    // Round to 5 decimal places: units of 10^-5 degrees.
    long long value = (long long)degreesE7;
    long long e5 = (value >= 0) ? ((value + 50) / 100) : -((-value + 50) / 100);
    long long whole = (e5 < 0) ? -e5 : e5;

    return snprintf(dst, dstSize, "%s%lld.%05lld", (e5 < 0) ? "-" : "", whole / 100000, whole % 100000);
}

// The text sent with -s: lat,lon,alt,sats,accuracy,time.
static size_t formatFix(char * dst, size_t dstSize, const rb960xGnssFix_t * fix)
{
    char lat[16];
    char lon[16];
    long altitudeM = (long)(fix->altitudeMm / 1000);
    unsigned long accuracyM = (unsigned long)((fix->horizontalAccuracyMm + 500U) / 1000U);
    int n = 0;

    formatDegrees(lat, sizeof(lat), fix->latitude);
    formatDegrees(lon, sizeof(lon), fix->longitude);

    if (accuracyM > 999UL)
    {
        accuracyM = 999UL;
    }

    if (fix->timeValid == true)
    {
        n = snprintf(dst, dstSize, "%s,%s,%ld,%u,%lu,%04u%02u%02uT%02u%02u%02uZ", lat, lon, altitudeM,
                     (unsigned int)fix->satellites, accuracyM, (unsigned int)fix->year, (unsigned int)fix->month,
                     (unsigned int)fix->day, (unsigned int)fix->hour, (unsigned int)fix->minute,
                     (unsigned int)fix->second);
    }
    else
    {
        n = snprintf(dst, dstSize, "%s,%s,%ld,%u,%lu,", lat, lon, altitudeM, (unsigned int)fix->satellites, accuracyM);
    }

    return (n > 0) ? (size_t)n : 0U;
}

static void printFix(const rb960xGnssFix_t * fix)
{
    char lat[16];
    char lon[16];

    formatDegrees(lat, sizeof(lat), fix->latitude);
    formatDegrees(lon, sizeof(lon), fix->longitude);

    printf("Fix:        %s\n", (fix->fixType == RB960X_GNSS_FIX_3D) ? "3D" : "2D");
    printf("Position:   %s, %s\n", lat, lon);
    printf("Altitude:   %.1f m\n", (double)fix->altitudeMm / 1000.0);
    printf("Accuracy:   %.1f m horizontal, %.1f m vertical\n",
           (double)fix->horizontalAccuracyMm / 1000.0, (double)fix->verticalAccuracyMm / 1000.0);
    printf("Satellites: %u (PDOP %.2f)\n", (unsigned int)fix->satellites, (double)fix->pdop / 100.0);
    printf("Speed:      %.2f m/s, heading %.1f deg\n",
           (double)fix->groundSpeedMmPerS / 1000.0, (double)fix->heading / 100000.0);
    if (fix->timeValid == true)
    {
        printf("UTC:        %04u-%02u-%02u %02u:%02u:%02u\n", (unsigned int)fix->year, (unsigned int)fix->month,
               (unsigned int)fix->day, (unsigned int)fix->hour, (unsigned int)fix->minute, (unsigned int)fix->second);
    }
}

// Poll for a fix once a second, printing progress. rb960xGnssWaitForFix()
// does the same without the progress output.
static rb960xStatus_t waitForFix(rb960x_t * rb, uint32_t timeoutS, rb960xGnssFix_t * fix)
{
    rb960xStatus_t status = RB960X_OK;
    uint32_t elapsedS = 0;

    printf("Waiting up to %u seconds for a fix (needs a clear view of the sky)...\n", (unsigned int)timeoutS);

    while (true)
    {
        status = rb960xGnssGetFix(rb, fix);

        // Just after power-on the receiver may not answer the first polls
        // (RB960X_ERR_PROTOCOL or RB960X_ERR_TIMEOUT): treat that as no fix
        // yet. Give up on anything else.
        if ((status != RB960X_OK) && (status != RB960X_ERR_PROTOCOL) && (status != RB960X_ERR_TIMEOUT))
        {
            break;
        }

        if ((status == RB960X_OK) && (fix->valid == true))
        {
            break;
        }

        if (elapsedS >= timeoutS)
        {
            status = RB960X_ERR_NO_FIX;
            break;
        }

        if ((elapsedS % 5U) == 0U)
        {
            printf("  %3us: no fix yet, %u satellite(s) used\n", (unsigned int)elapsedS, (unsigned int)fix->satellites);
            fflush(stdout);
        }

        delay(1000);
        elapsedS++;
    }

    if (status == RB960X_OK)
    {
        printf("Got a fix after about %u second(s)\n", (unsigned int)elapsedS);
    }

    return status;
}

static bool waitForSignal(rb960x_t * rb)
{
    const uint32_t delayMs = 500;
    const size_t waitCountMax = (60000 / delayMs); // About 60 seconds
    size_t waitCount = 0;
    uint8_t bars = 0;
    rb960xStatus_t status = RB960X_OK;

    do
    {
        // A fresh reading (AT+CSQ): free, but takes a few seconds.
        status = rb960xGetSignal(rb, true, &bars);

        if ((status != RB960X_OK) || (bars >= RB960X_MIN_SIGNAL_BARS))
        {
            break;
        }

        delay(delayMs);
        waitCount++;
    } while (waitCount < waitCountMax);

    printf("Signal: %u/5\n", (unsigned int)bars);

    return ((status == RB960X_OK) && (bars >= RB960X_MIN_SIGNAL_BARS));
}

// One attempt: load the MO buffer, then run one session. No retry.
static int sendFix(rb960x_t * rb, const rb960xGnssFix_t * fix, const char * progName)
{
    int rVal = SUCCESS;
    char payload[64];
    size_t length = formatFix(payload, sizeof(payload), fix);
    rb960xSessionResult_t session = { 0 };
    rb960xStatus_t status = RB960X_OK;

    printf("Waiting for Iridium signal...\n");
    if (waitForSignal(rb) != true)
    {
        fprintf(stderr, "%s: timed out waiting for a usable Iridium signal\n", progName);
        return -FAILED_TO_GET_SIGNAL;
    }

    status = rb960xWriteMoBuffer(rb, payload, length);
    if (status == RB960X_OK)
    {
        printf("Sending \"%s\" (%zu bytes)...\n", payload, length);
        fflush(stdout);
        status = rb960xInitiateSession(rb, false, RB960X_SBDIX_TIMEOUT_MS, &session);
    }

    if (status == RB960X_OK)
    {
        printf("Sent (MOMSN %u)\n", (unsigned int)session.momsn);
    }
    else if (status == RB960X_ERR_SESSION)
    {
        printf("Session failed: %s\n", rb960xMoStatusText(session.moResult));
        rVal = -FAILED_TO_SBD_SESSION_FAILED;
    }
    else
    {
        fprintf(stderr, "%s: failed to send SBD message (status %d)\n", progName, (int)status);
        rVal = -FAILED_TO_SEND_SBD;
    }

    // Every session also checks for MT messages.
    if (session.mtStatus == 1U)
    {
        printf("An MT message (%u byte(s)) is waiting: read it with rb960xReadMtBuffer()\n",
               (unsigned int)session.mtLength);
    }

    return rVal;
}

int main(int argc, char * argv[])
{
    int rVal = SUCCESS;
    bool gotArgs = true;
    int opt = 0;
    rb960x_t rb;
    rb960xStatus_t status = RB960X_OK;
    rb960xGnssFix_t fix;

    _serialDevice[0] = '\0';

    while ((opt = getopt_long(argc, argv, "d:b:t:skDh", _longOptions, NULL)) != -1)
    {
        switch (opt)
        {
            case 'd':
                strncpy(_serialDevice, optarg, PATH_MAX - 1);
            break;

            case 'b':
                _baudRate = (uint32_t)strtol(optarg, NULL, 10);
            break;

            case 't':
                _timeoutS = (uint32_t)strtoul(optarg, NULL, 10);
            break;

            case 's':
                _send = true;
            break;

            case 'k':
                _keepOn = true;
            break;

            case 'D':
                _debug = true;
            break;

            case 'h':
                printHelp(argv[0]);
                gotArgs = false;
            break;

            case '?':
            // fall through
            default:
                printHelp(argv[0]);
                rVal = -INVALID_ARGUMENTS;
            break;
        }
    }

    if ((rVal != SUCCESS) || (gotArgs != true))
    {
        return rVal;
    }

    status = rb960xBegin(&rb, _serialDevice, _baudRate, _debug ? debugHandler : NULL, NULL);

    if (status == RB960X_ERR_PORT)
    {
        fprintf(stderr, "%s: failed to open %s at %u baud: %s\n", argv[0], _serialDevice, (unsigned int)_baudRate, strerror(errno));
        return -FAILED_TO_INITIALISE_SERIAL_PORT;
    }
    else if (status != RB960X_OK)
    {
        fprintf(stderr, "%s: failed to initialise rb960x instance (status %d)\n", argv[0], (int)status);
        rb960xEnd(&rb);
        return -FAILED_TO_INITIALISE_RB_INSTANCE;
    }

    if (rb.model != RB960X_MODEL_9604)
    {
        fprintf(stderr, "%s: GNSS needs a RockBLOCK 9604\n", argv[0]);
        rVal = -NOT_A_9604;
    }

    // Sending needs Satellite (SBD) mode. Switch before turning GNSS on:
    // the switch resets the module, which turns the receiver off again.
    if ((rVal == SUCCESS) && (_send == true) && (rb.ratMode != RB960X_RAT_SBD))
    {
        printf("Switching the 9604 to Satellite mode (the module reboots)...\n");
        status = rb960xSwitchRat(&rb, RB960X_RAT_SBD);
        if (status != RB960X_OK)
        {
            fprintf(stderr, "%s: failed to switch to Satellite mode (status %d)\n", argv[0], (int)status);
            rVal = -FAILED_TO_SWITCH_RAT;
        }
    }

    if (rVal == SUCCESS)
    {
        status = rb960xGnssPowerOn(&rb);
        if (status != RB960X_OK)
        {
            fprintf(stderr, "%s: failed to turn the GNSS receiver on (status %d)\n", argv[0], (int)status);
            rVal = -FAILED_TO_START_GNSS;
        }
    }

    if (rVal == SUCCESS)
    {
        status = waitForFix(&rb, _timeoutS, &fix);

        if (status == RB960X_OK)
        {
            printFix(&fix);
        }
        else if (status == RB960X_ERR_NO_FIX)
        {
            fprintf(stderr, "%s: no fix within %u seconds (%u satellite(s) used). Is the antenna outside, with a clear view of the sky?\n",
                    argv[0], (unsigned int)_timeoutS, (unsigned int)fix.satellites);
            rVal = -FAILED_TO_GET_FIX;
        }
        else
        {
            fprintf(stderr, "%s: failed to read the GNSS receiver (status %d)\n", argv[0], (int)status);
            rVal = -FAILED_TO_GET_FIX;
        }
    }

    if ((rVal == SUCCESS) && (_send == true))
    {
        rVal = sendFix(&rb, &fix, argv[0]);
    }

    // The receiver draws power while it runs: turn it off unless asked not to.
    if ((rb.model == RB960X_MODEL_9604) && (_keepOn != true))
    {
        (void)rb960xGnssPowerOff(&rb);
    }

    rb960xEnd(&rb);

    return rVal;
}
