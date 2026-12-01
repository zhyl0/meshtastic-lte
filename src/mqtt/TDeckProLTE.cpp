#include "TDeckProLTE.h"

#ifdef T_DECK_PRO_LTE
#include "configuration.h"
#include <Arduino.h>
#include <TinyGsmClient.h>

#ifndef T_DECK_PRO_LTE_APN
#define T_DECK_PRO_LTE_APN "ice.net"
#endif

namespace
{
// GPS defaults to Serial1 in Meshtastic. The LilyGO example uses
// Serial1 for the modem in isolation, but that would collide here.
TinyGsm modem(Serial2);
TinyGsmClient modemClient(modem);
bool uartStarted = false;
bool powerKeySent = false;
bool initialized = false;
bool dataReady = false;
uint32_t lastAttempt = 0;
bool attempted = false;

void startUart()
{
    if (uartStarted)
        return;
    LOG_INFO("LTE: starting modem UART2 (115200 baud)");
    pinMode(MODEM_POWER_EN, OUTPUT);
    digitalWrite(MODEM_POWER_EN, HIGH);
    pinMode(MODEM_PWRKEY, OUTPUT);
    digitalWrite(MODEM_PWRKEY, LOW);
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);
    // The board's MODEM_TX/RX names refer to the modem, not the ESP32.
    // LilyGO's test_AT uses ESP RX=11, ESP TX=10.
    Serial2.setRxBufferSize(2048);
    Serial2.begin(115200, SERIAL_8N1, MODEM_TX, MODEM_RX);
    uartStarted = true;
}

void pulsePowerKey()
{
    // Active-high board-level PWRKEY, following LilyGO's test_AT example.
    digitalWrite(MODEM_PWRKEY, LOW);
    delay(10);
    digitalWrite(MODEM_PWRKEY, HIGH);
    delay(50);
    digitalWrite(MODEM_PWRKEY, LOW);
    powerKeySent = true;
}
}

namespace TDeckProLTE
{
bool ready()
{
    return dataReady;
}

Client &client()
{
    return modemClient;
}

void invalidate()
{
    dataReady = false;
}

bool ensureReady()
{
    // All modem operations are synchronous in this prototype. Bound the retry
    // frequency; do not poll registration or PDP context every MQTT iteration.
    const uint32_t now = millis();
    if (attempted && uint32_t(now - lastAttempt) < 30000)
        return dataReady;
    attempted = true;
    lastAttempt = now;
    startUart();
    LOG_INFO("LTE: checking A7682E AT response");

    if (!modem.testAT(1000)) {
        dataReady = false;
        initialized = false;
        if (!powerKeySent) {
            LOG_INFO("LTE: pulsing modem PWRKEY");
            pulsePowerKey();
            // Give the modem time to boot; try on the next scheduled attempt.
        } else {
            LOG_WARN("LTE: modem not responding (check battery and modem)");
        }
        return false;
    }

    if (!initialized) {
        LOG_INFO("LTE: initializing A7682E");
        initialized = modem.init();
        if (!initialized) {
            LOG_WARN("LTE: modem initialization failed");
            dataReady = false;
            return false;
        }
    }

    if (modem.getSimStatus() != SIM_READY) {
        LOG_WARN("LTE: SIM not ready; use an unlocked SIM for alpha");
        dataReady = false;
        return false;
    }
    if (!modem.isNetworkConnected()) {
        LOG_INFO("LTE: waiting for cellular registration");
        dataReady = false;
        return false;
    }

    if (!modem.isGprsConnected()) {
        LOG_INFO("LTE: opening PDP context");
        dataReady = modem.gprsConnect(T_DECK_PRO_LTE_APN, "", "");
    } else {
        dataReady = true;
    }
    if (dataReady) {
        LOG_INFO("LTE: cellular data ready");
    } else {
        LOG_WARN("LTE: PDP activation failed");
    }
    return dataReady;
}
}
#endif
