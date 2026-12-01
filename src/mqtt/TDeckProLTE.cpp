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
bool bootWaiting = false;
uint32_t bootStarted = 0;
bool initialized = false;
bool dataReady = false;
uint32_t lastAttempt = 0;
bool attempted = false;

void startUart()
{
    if (uartStarted)
        return;
    LOG_INFO("LTE: alpha3 modem power sequence; EN=%d PWRKEY=%d RESET=%d DTR=%d",
             MODEM_POWER_EN, MODEM_PWRKEY, MODEM_RST, MODEM_DTR);
    pinMode(MODEM_PWRKEY, OUTPUT);
    digitalWrite(MODEM_PWRKEY, HIGH);
    pinMode(MODEM_RST, OUTPUT);
    digitalWrite(MODEM_RST, HIGH);
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);
    pinMode(MODEM_POWER_EN, OUTPUT);
    digitalWrite(MODEM_POWER_EN, HIGH);
    delay(500);
    LOG_INFO("LTE: starting UART2 RX=%d TX=%d baud=115200", MODEM_TX, MODEM_RX);
    // The board's MODEM_TX/RX names refer to the modem, not the ESP32.
    // LilyGO's test_AT uses ESP RX=11, ESP TX=10.
    Serial2.setRxBufferSize(2048);
    Serial2.begin(115200, SERIAL_8N1, MODEM_TX, MODEM_RX);
    uartStarted = true;
}

void pulsePowerKey()
{
    // Alternate startup sequence used in Meck's T-Deck Pro (non-MAX) driver.
    // Only attempt once per boot: repeated PWRKEY pulses can turn off a live modem.
    LOG_INFO("LTE: RESET low 200 ms, then high");
    digitalWrite(MODEM_RST, LOW);
    delay(200);
    digitalWrite(MODEM_RST, HIGH);
    delay(500);
    LOG_INFO("LTE: PWRKEY high/low 1500 ms/high; waiting for modem boot");
    digitalWrite(MODEM_PWRKEY, HIGH);
    delay(100);
    digitalWrite(MODEM_PWRKEY, LOW);
    delay(1500);
    digitalWrite(MODEM_PWRKEY, HIGH);
    digitalWrite(MODEM_DTR, LOW);
    powerKeySent = true;
    bootWaiting = true;
    bootStarted = millis();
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
    if (bootWaiting) {
        if (uint32_t(now - bootStarted) < 5000)
            return false;
        bootWaiting = false;
        attempted = false;
        LOG_INFO("LTE: modem boot wait finished");
    }
    if (attempted && uint32_t(now - lastAttempt) < 30000)
        return dataReady;
    attempted = true;
    lastAttempt = now;
    startUart();
    LOG_INFO("LTE: checking A7682E AT response");
    // Probe the UART directly before TinyGSM initialization. Log counts only,
    // not raw unsolicited messages, which may contain subscriber identifiers.
    unsigned int received = 0;
    bool gotOK = false;
    bool sawO = false;
    while (Serial2.available()) {
        Serial2.read();
    }
    Serial2.print("AT\r\n");
    const uint32_t probeStarted = millis();
    while (uint32_t(millis() - probeStarted) < 1500 && !gotOK) {
        while (Serial2.available()) {
            const int c = Serial2.read();
            ++received;
            if (sawO && c == 'K') {
                gotOK = true;
                break;
            }
            sawO = (c == 'O');
        }
        if (!gotOK)
            delay(10);
    }
    LOG_INFO("LTE: raw UART probe received=%u bytes, OK=%d", received, int(gotOK));

    if (!gotOK && !modem.testAT(1000)) {
        dataReady = false;
        initialized = false;
        if (!powerKeySent) {
            LOG_INFO("LTE: pulsing modem PWRKEY");
            pulsePowerKey();
            // Wait at least five seconds before probing, without a long blocking delay.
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
