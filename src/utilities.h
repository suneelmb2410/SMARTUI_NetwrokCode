#pragma once

// This standalone project is intentionally board-specific.
#ifndef LILYGO_SIM7600X
#error "Expected -DLILYGO_SIM7600X in build flags."
#endif

#define MODEM_BAUDRATE                  (115200)
#define MODEM_DTR_PIN                   (32)
#define MODEM_RX_PIN                    (26)
#define MODEM_TX_PIN                    (27)
#define MODEM_FLIGHT_PIN                (25)
#define MODEM_STATUS_PIN                (34)
#define MODEM_RING_PIN                  (33)

#define BOARD_PWRKEY_PIN                (4)
#define BOARD_LED_PIN                   (12)
#define LED_ON                          (HIGH)

#define BOARD_BAT_ADC_PIN               (35)
#define BOARD_SOLAR_ADC_PIN             (36)

#define SerialAT                        Serial1

#ifndef TINY_GSM_MODEM_SIM7600
#define TINY_GSM_MODEM_SIM7600
#endif

// 127 maps to AUXVDD index in SIM7600 firmware.
#define MODEM_GPS_ENABLE_GPIO           (127)
#define MODEM_GPS_ENABLE_LEVEL          (1)

#define PRODUCT_MODEL_NAME              "LilyGo-SIM7600X ESP32 Version"

// SIM7600 power sequence timings.
#define MODEM_POWERON_PULSE_WIDTH_MS    (500)
#define MODEM_POWEROFF_PULSE_WIDTH_MS   (3000)
#define MODEM_START_WAIT_MS             (15000)