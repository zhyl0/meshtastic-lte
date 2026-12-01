#include "TDeckProLTE.h"

#ifdef T_DECK_PRO_LTE
#include "configuration.h"
#include <Arduino.h>
#include <TinyGsmClient.h>
#include <atomic>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#ifndef T_DECK_PRO_LTE_APN
#define T_DECK_PRO_LTE_APN "ice.net"
#endif

namespace
{
// Match the UART assignment in Meck and LilyGO's modem example.
// The LTE-specific build flags move Meshtastic GPS to Serial2.
TinyGsm modem(Serial1);
TinyGsmClient modemClient(modem);
bool uartStarted = false;
bool powerKeySent = false;
bool bootWaiting = false;
uint32_t bootStarted = 0;
bool initialized = false;
std::atomic<bool> dataReady{false};
std::atomic<bool> enabled{true}, workerRunning{false}, retryRequested{false}, mqttConnected{false};
std::atomic<TDeckProLTE::State> state{TDeckProLTE::State::Idle};
std::atomic<int> csq{-1}, vbus{-1}, vsys{-1}, battery{-1}, charge{-1};
std::atomic<unsigned int> uartBytes{0};
portMUX_TYPE operatorLock = portMUX_INITIALIZER_UNLOCKED;
char operatorName[24] = {};
std::atomic<bool> handedOff{false};
using TDeckProLTE::State;
uint32_t lastAttempt = 0;
bool attempted = false;

void startUart()
{
    if (uartStarted)
        return;
    state = State::Starting;
    LOG_INFO("LTE: alpha5 modem power sequence; EN=%d PWRKEY=%d RESET=%d DTR=%d",
             MODEM_POWER_EN, MODEM_PWRKEY, MODEM_RST, MODEM_DTR);
    // Release any pad holds left by previous sleep. Meck also drives GPIO10
    // high for peripheral power before assigning it to the modem TX UART.
    for (int pin : {MODEM_POWER_EN, MODEM_PWRKEY, MODEM_RST, MODEM_DTR, MODEM_RX, MODEM_TX})
        gpio_hold_dis(static_cast<gpio_num_t>(pin));
    pinMode(MODEM_RX, OUTPUT);
    digitalWrite(MODEM_RX, HIGH);
    delay(50);
    pinMode(MODEM_PWRKEY, OUTPUT);
    digitalWrite(MODEM_PWRKEY, HIGH);
    pinMode(MODEM_RST, OUTPUT);
    digitalWrite(MODEM_RST, HIGH);
    pinMode(MODEM_DTR, OUTPUT);
    digitalWrite(MODEM_DTR, LOW);
    pinMode(MODEM_POWER_EN, OUTPUT);
    digitalWrite(MODEM_POWER_EN, HIGH);
    delay(500);
    LOG_INFO("LTE: starting UART1 RX=%d TX=%d baud=115200", MODEM_TX, MODEM_RX);
    // The board's MODEM_TX/RX names refer to the modem, not the ESP32.
    // LilyGO's test_AT uses ESP RX=11, ESP TX=10.
    Serial1.setRxBufferSize(2048);
    Serial1.begin(115200, SERIAL_8N1, MODEM_TX, MODEM_RX);
    uartStarted = true;
    LOG_INFO("LTE: GPIO readback EN=%d KEY=%d RESET=%d DTR=%d (not a rail measurement)",
             digitalRead(MODEM_POWER_EN), digitalRead(MODEM_PWRKEY), digitalRead(MODEM_RST), digitalRead(MODEM_DTR));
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
    state = State::Starting;
}
}

namespace TDeckProLTE
{
Status status()
{
    Status s{};
    s.state = state.load();
    s.enabled = enabled.load();
    s.worker = workerRunning.load();
    s.mqtt = mqttConnected.load();
    s.csq = csq.load();
    s.uartBytes = uartBytes.load();
    portENTER_CRITICAL(&operatorLock);
    memcpy(s.operatorName, operatorName, sizeof(s.operatorName));
    portEXIT_CRITICAL(&operatorLock);
    s.vbusMv = vbus.load(); s.vsysMv = vsys.load(); s.batteryMv = battery.load(); s.chargeMa = charge.load();
    return s;
}
const char *stateText(State s)
{
    switch (s) {
        case State::Idle: return "Idle";
        case State::Starting: return "Starting";
        case State::NoAT: return "No AT response";
        case State::Initializing: return "Initializing";
        case State::InitFailed: return "Init failed";
        case State::SimNotReady: return "SIM not ready";
        case State::Registering: return "Registering";
        case State::PDP: return "Opening data";
        case State::PDPFailed: return "Data failed";
        case State::Ready: return "Data ready";
    }
    return "Unknown";
}
const char *apn() { return T_DECK_PRO_LTE_APN; }
void setEnabled(bool value) { enabled = value; if (value) retryRequested = true; }
bool isEnabled() { return enabled.load(); }
void requestRetry() { retryRequested = true; }
void setMqttConnected(bool value) { mqttConnected = value; }
void updatePower(int vb, int vs, int bat, int ma) { vbus = vb; vsys = vs; battery = bat; charge = ma; }
bool ready()
{
    return enabled.load() && handedOff.load() && !workerRunning.load() && dataReady.load();
}

Client &client()
{
    return modemClient;
}

void invalidate()
{
    dataReady = false;
    mqttConnected = false;
}

static bool probe()
{
    // Only one owner accesses the UART: startup worker before first data-ready,
    // then MQTT thread for the remainder of this boot.
    if (retryRequested.exchange(false))
        attempted = false;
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
    while (Serial1.available()) {
        Serial1.read();
    }
    Serial1.print("AT\r\n");
    const uint32_t probeStarted = millis();
    while (uint32_t(millis() - probeStarted) < 1500 && !gotOK) {
        while (Serial1.available()) {
            const int c = Serial1.read();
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
    uartBytes = received;
    LOG_INFO("LTE: raw UART probe received=%u bytes, OK=%d", received, int(gotOK));

    if (!gotOK && !modem.testAT(1000)) {
        dataReady = false;
        initialized = false;
        state = State::NoAT;
        csq = -1;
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
        state = State::Initializing;
        LOG_INFO("LTE: initializing A7682E");
        initialized = modem.init();
        if (!initialized) {
            state = State::InitFailed;
            LOG_WARN("LTE: modem initialization failed");
            dataReady = false;
            return false;
        }
    }

    if (modem.getSimStatus() != SIM_READY) {
        state = State::SimNotReady;
        LOG_WARN("LTE: SIM not ready; use an unlocked SIM for alpha");
        dataReady = false;
        return false;
    }
    if (!modem.isNetworkConnected()) {
        state = State::Registering;
        LOG_INFO("LTE: waiting for cellular registration");
        dataReady = false;
        return false;
    }

    csq = modem.getSignalQuality();
    const String op = modem.getOperator();
    portENTER_CRITICAL(&operatorLock);
    snprintf(operatorName, sizeof(operatorName), "%s", op.c_str());
    portEXIT_CRITICAL(&operatorLock);
    LOG_INFO("LTE: network registered, CSQ=%d", csq.load());
    if (!modem.isGprsConnected()) {
        state = State::PDP;
        LOG_INFO("LTE: opening PDP context");
        dataReady = modem.gprsConnect(T_DECK_PRO_LTE_APN, "", "");
    } else {
        dataReady = true;
    }
    if (dataReady) {
        state = State::Ready;
        LOG_INFO("LTE: cellular data ready");
    } else {
        state = State::PDPFailed;
        LOG_WARN("LTE: PDP activation failed");
    }
    return dataReady.load();
}

static void startupTask(void *)
{
    probe();
    // From this point no modem or UART access occurs on this task.
    workerRunning.store(false);
    vTaskDelete(nullptr);
}

bool ensureReady()
{
    if (!enabled.load() || workerRunning.load())
        return false;
    if (dataReady.load()) {
        handedOff = true;
        return true;
    }
    if (handedOff)
        return probe(); // Never race the MQTT client on an already-used UART.
    // Avoid creating a task on every scheduler tick while waiting for retry.
    if (attempted && !retryRequested.load() &&
        !(bootWaiting && uint32_t(millis() - bootStarted) >= 5000) &&
        uint32_t(millis() - lastAttempt) < 30000)
        return false;
    workerRunning.store(true);
    if (xTaskCreatePinnedToCore(startupTask, "lte-init", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
        workerRunning.store(false);
        LOG_WARN("LTE: failed to create startup task");
    }
    return false;
}
}
#endif
