# T-Deck Pro LTE — experimental alpha

Target: LilyGO T-Deck Pro A7682E (4G), SX1262 868 MHz, Ice Norway. Not for the PCM5102A voice board or T-Deck Pro MAX.

This branch adds the `t-deck-pro-lte` build environment and an experimental direct MQTT transport using the A7682E's TCP sockets. Standard LoRa, GPS, keyboard, e-paper and Bluetooth code is retained. Wi-Fi is preferred for new MQTT sessions. LTE is selected if Wi-Fi is disconnected, MQTT TLS is disabled. Alpha 2 forces direct MQTT on this target (ignores the phone proxy setting at boot and on configuration updates). No SMS/voice, LTE UI or full IP routing. TLS over LTE is not implemented; do not disable TLS for a broker that requires it. No automatic migration of an established connection when Wi-Fi returns.

## Build

```sh
git clone --recurse-submodules --branch t-deck-pro-lte-alpha https://github.com/zhyl0/meshtastic-lte.git
cd meshtastic-lte
python -m pip install -U platformio
pio run -e t-deck-pro-lte
```

For packaged binaries and manifests use the upstream ESP32 packaging script: `mkdir -p release && bash bin/build-esp32.sh t-deck-pro-lte`.

## Test procedure (hardware unverified)

1. Back up node configuration and keys securely before flashing. Keep stock firmware available for rollback.
2. Use a charged, functional battery, attached cellular and LoRa antennas, and an activated SIM with SIM PIN disabled. LilyGO requires a battery for the modem.
3. Set LoRa region EU_868. Keep your existing broker address, credentials, channel uplink/downlink and root topic. For 868.no use the exact regional topic prescribed by the operator.
4. Disable Wi-Fi for the first LTE test. Phone proxy is forced off on this alpha target, even if the mobile app displays otherwise. Enable MQTT and a channel uplink or map reporting. Only test plaintext MQTT against a broker that permits it; credentials and MQTT traffic are not protected by TLS. Do not expose secrets in logs.
5. Observe USB serial at 115200 baud for the 'LTE: alpha2 direct MQTT' boot message, LTE initialization, cellular registration, PDP activation and MQTT connection. Verify uplink/downlink with another node and verify GPS still works.
6. Test loss of cellular coverage and reboot recovery before relying on the device.

Default APN: ice.net (no credentials). Override via the build macro T_DECK_PRO_LTE_APN if needed. SIM PIN entry and power management are not implemented. UART1 is reserved for the modem and UART2 for GPS on Alpha 4. Leave the optional Serial module disabled. USB serial logging is independent of these UARTs. No audio variant.

Known risks: synchronous TinyGSM AT calls may stall the firmware or trigger a watchdog while registering or opening TCP/PDP. A7682E compatibility with the pinned SIM7672 driver is not hardware-verified. No automatic power cycling after failed startup. No tested battery life. Compile and hardware results are required before distributing or relying on this alpha.

References: LilyGO T-Deck Pro examples/A7682E/test_AT (UART and PWRKEY), lewisxhe/TinyGSM-fork (SIM7672 client), Ice official mobile data settings.

## Alpha 3 modem startup diagnostics

Uses the alternative non-MAX T-Deck Pro reset/PWRKEY sequence documented in [Meck](https://github.com/pelgraine/Meck/blob/HEAD/examples/companion_radio/ui-new/ModemManager.cpp) after an unsuccessful AT probe. Keeps RESET and PWRKEY high at idle, waits for the power rail, and logs raw UART byte counts. No repeated power-key pulsing within a boot. This is a hardware-unverified experiment; the vendor example uses a different PWRKEY pulse and board revision is not confirmed. The battery requirement remains unchanged.

## Alpha 4 UART assignment

Modem uses Serial1 and GPS uses Serial2, matching the Meck UART allocation. The GPIO assignments, baud rates, PWRKEY/reset timings and direct MQTT behavior remain unchanged from Alpha 3. This experiment isolates a UART allocation issue; success is not yet verified. Leave the optional Serial module disabled to avoid competing for the GPS UART. If AT still returns zero bytes, retest Meck using the same current battery/USB configuration before changing power circuitry or further software parameters.

## Alpha 5 diagnostics and on-device LTE page

BQ27220 provisioning is bypassed on the LTE target only. The BQ25896 charger settings are unchanged; every five seconds log VBUS, VSYS, VBAT and measured charging current. These are charger ADC readings, not proof of voltage at the modem. The GPIO readbacks are digital readings only. GPIO holds are released and GPIO10 is driven high briefly before UART assignment, matching Meck's initial peripheral enable. The first modem initialization and data attach attempts run on a dedicated FreeRTOS task; after first successful data setup ownership passes permanently to MQTT to avoid concurrent access to TinyGSM. MQTT socket operations and later reconnects remain synchronous. The LTE carousel page uses normal left/right navigation, SELECT opens actions: retry (only when disconnected), pause, resume. Pause prevents LTE MQTT and closes its active MQTT session, but does not physically power off the modem; changes are runtime-only. APN remains compiled in. Status is cached and UI never reads the UART. Signal/operator are sampled during registration, not continuously. Existing Wi-Fi precedence, LoRa, GPS and BLE remain unchanged. Build and hardware validation required.
