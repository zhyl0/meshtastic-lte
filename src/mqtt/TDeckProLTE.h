#pragma once

#ifdef T_DECK_PRO_LTE
#include <Client.h>
#include <stdint.h>

namespace TDeckProLTE
{
enum class State : uint8_t { Idle, Starting, NoAT, Initializing, InitFailed, SimNotReady, Registering, PDP, PDPFailed, Ready };
struct Status {
    State state;
    bool enabled, worker, mqtt;
    int csq;
    unsigned int uartBytes;
    char operatorName[24];
    int vbusMv, vsysMv, batteryMv, chargeMa;
};
Status status();
const char *stateText(State state);
const char *apn();
void setEnabled(bool enabled);
bool isEnabled();
void requestRetry();
void setMqttConnected(bool connected);
void updatePower(int vbusMv, int vsysMv, int batteryMv, int chargeMa);
bool ready();
bool ensureReady();
void invalidate();
Client &client();
}
#endif
