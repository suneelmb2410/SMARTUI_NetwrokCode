#include <Arduino.h>

#define TINY_GSM_RX_BUFFER 1024

// Enable with build flag -DENABLE_AT_DEBUG_LOG when AT trace is needed.
#if defined(ENABLE_AT_DEBUG_LOG)
#define DUMP_AT_COMMANDS
#endif

// UART0 (Serial) - Debug output
// UART2 (Serial2) - STM32 communication (already defined in ESP32 framework)
static HardwareSerial &stm32Uart = Serial2;

#include "utilities.h"
#include "config.h"
#include "HivemqRootCA.h"
#include <TinyGsmClient.h>
#include <ESP.h>
#include <ctype.h>

#ifdef DUMP_AT_COMMANDS
#include <StreamDebugger.h>
StreamDebugger debugger(SerialAT, Serial);
TinyGsm modem(debugger);
#else
TinyGsm modem(SerialAT);
#endif

namespace {
uint32_t nextMqttCheckMs = 0;
bool mqttReady = false;
String apn = AppConfig::kApn;
String deviceId;
String mqttClientId;
String subscribeTopic;
String publishTopic;
String statusTopic;
String serialLineBuffer;
String lockState = "unknown";

constexpr const char *kTelemetryState = "idle";
constexpr double kTelemetryLat = 12.9716;
constexpr double kTelemetryLon = 77.5946;
constexpr uint8_t kMaxPinFailedAttempts = 3;
constexpr uint8_t kMaxFingerFailedAttempts = 3;
constexpr uint8_t kMaxOtpFailedAttempts = 3;

uint8_t pinFailedAttempts = 0;
uint8_t fingerFailedAttempts = 0;
uint8_t otpFailedAttempts = 0;
bool otpPending = false;
uint32_t generatedOtp = 0;
bool deviceReadyNotified = false;
} // namespace

static String buildTelemetryJson()
{
    String payload = "{\"state\":\"";
    payload += kTelemetryState;
    payload += "\",\"lat\":";
    payload += String(kTelemetryLat, 6);
    payload += ",\"lon\":";
    payload += String(kTelemetryLon, 6);
    payload += "}";
    return payload;
}

static void sendStm32Line(const String &line)
{
    Serial.print("[DEBUG] Sending to STM32: ");
    Serial.println(line);
    stm32Uart.println(line);
}

static void sendDeviceReady()
{
    Serial.println("[DEBUG] Device is ready - sending READY (waiting for OK from STM32)");

    String ackBuffer;
    uint32_t lastSendMs = 0;
    const uint32_t kResendIntervalMs = 2000;

    sendStm32Line("READY");
    lastSendMs = millis();

    while (true) {
        while (stm32Uart.available()) {
            char c = static_cast<char>(stm32Uart.read());
            if (c == '\r' || c == '\n') {
                if (ackBuffer.length() > 0) {
                    ackBuffer.trim();
                    Serial.print("[DEBUG] STM32 ack candidate: ");
                    Serial.println(ackBuffer);
                    if (ackBuffer.equalsIgnoreCase("ok")) {
                        Serial.println("[DEBUG] Got OK from STM32, READY handshake complete");
                        return;
                    }
                    ackBuffer = "";
                }
            } else if (ackBuffer.length() < 64) {
                ackBuffer += c;
            } else {
                ackBuffer = "";
            }
        }

        if (millis() - lastSendMs >= kResendIntervalMs) {
            sendStm32Line("READY");
            lastSendMs = millis();
        }

        delay(5);
    }
}

static void sendVerified()
{
    Serial.println("[DEBUG] Verification successful - sending VERIFIED");
    sendStm32Line("VERIFIED");
}

static void sendUnauthorized()
{
    Serial.println("[DEBUG] Authentication failed - sending UNAUTHORISED");
    sendStm32Line("UNAUTHORISED");
}

static String toLowerAscii(String value)
{
    for (size_t i = 0; i < value.length(); ++i) {
        value[i] = static_cast<char>(tolower(static_cast<unsigned char>(value[i])));
    }
    return value;
}

static bool isAllDigits(const String &text)
{
    if (text.length() == 0) {
        return false;
    }
    for (size_t i = 0; i < text.length(); ++i) {
        if (!isDigit(text[i])) {
            return false;
        }
    }
    return true;
}

static bool isStatusOk(const String &status)
{
    String s = toLowerAscii(status);
    return s == "ok" || s == "success" || s == "verified" || s == "true";
}

static String jsonGetString(const String &json, const char *key)
{
    String needle = String("\"") + key + "\"";
    int keyPos = json.indexOf(needle);
    if (keyPos < 0) {
        return "";
    }

    int colonPos = json.indexOf(':', keyPos + needle.length());
    if (colonPos < 0) {
        return "";
    }

    int valuePos = colonPos + 1;
    while (valuePos < static_cast<int>(json.length()) && isspace(static_cast<unsigned char>(json[valuePos]))) {
        ++valuePos;
    }
    if (valuePos >= static_cast<int>(json.length())) {
        return "";
    }

    if (json[valuePos] == '"') {
        int end = json.indexOf('"', valuePos + 1);
        if (end < 0) {
            return "";
        }
        return json.substring(valuePos + 1, end);
    }

    int end = valuePos;
    while (end < static_cast<int>(json.length()) && json[end] != ',' && json[end] != '}') {
        ++end;
    }
    String value = json.substring(valuePos, end);
    value.trim();
    return value;
}

static bool publishEventPayload(const String &payload, bool emitUnauthorizedOnFailure = true)
{
    if (!mqttReady || !modem.mqtt_connected()) {
        Serial.println("[DEBUG] MQTT not ready or disconnected, cannot publish");
        if (emitUnauthorizedOnFailure) {
            sendUnauthorized();
        }
        return false;
    }
    Serial.print("[DEBUG] Publishing to MQTT: ");
    Serial.println(payload);
    return modem.mqtt_publish(AppConfig::kMqttClientId, publishTopic.c_str(), payload.c_str());
}

static void publishSecurityAlert(const String &reason)
{
    Serial.print("[DEBUG] Security alert: ");
    Serial.println(reason);
    String payload = "{\"event\":\"security_alert\",\"reason\":\"" + reason + "\"}";
    publishEventPayload(payload);
}

static void handlePinValidationResponse(const String &status)
{
    Serial.print("[DEBUG] PIN validation response: ");
    Serial.println(status);
    if (isStatusOk(status)) {
        Serial.println("[DEBUG] PIN validation successful, resetting fail counter");
        pinFailedAttempts = 0;
        sendVerified();
        return;
    }

    if (pinFailedAttempts < 255) {
        ++pinFailedAttempts;
    }
    Serial.print("[DEBUG] PIN validation failed, attempt count: ");
    Serial.println(pinFailedAttempts);
    sendUnauthorized();
    if (pinFailedAttempts >= kMaxPinFailedAttempts) {
        publishSecurityAlert("pin_failed_attempts");
    }
}

static void handleFingerValidationResponse(const String &status, const String &operation, const String &fingerId)
{
    (void)fingerId;
    bool isSilentOperation = (operation == "finger_add" || operation == "finger_delete");
    Serial.print("[DEBUG] Fingerprint ");
    Serial.print(operation);
    Serial.print(" response: ");
    Serial.println(status);

    if (isStatusOk(status)) {
        Serial.println("[DEBUG] Fingerprint validation successful, resetting fail counter");
        fingerFailedAttempts = 0;
        if (!isSilentOperation) {
            sendVerified();
        }
        return;
    }

    if (fingerFailedAttempts < 255) {
        ++fingerFailedAttempts;
    }
    Serial.print("[DEBUG] Fingerprint validation failed, attempt count: ");
    Serial.println(fingerFailedAttempts);
    if (!isSilentOperation) {
        sendUnauthorized();
    }
    if (fingerFailedAttempts >= kMaxFingerFailedAttempts) {
        publishSecurityAlert("finger_failed_attempts");
    }
}

static void handleDeviceStatusResponse(const String &status)
{
    String normalizedStatus = status;
    normalizedStatus.trim();
    normalizedStatus = toLowerAscii(normalizedStatus);
    Serial.print("[DEBUG] Device status response: ");
    Serial.println(normalizedStatus);

    if (normalizedStatus != "registered") {
        Serial.println("[DEBUG] Device not registered yet");
        return;
    }

    if (deviceReadyNotified) {
        Serial.println("[DEBUG] Device ready already notified");
        return;
    }

    sendDeviceReady();
    deviceReadyNotified = true;
}

static void handleBrokerMessage(const String &payload)
{
    Serial.print("[DEBUG] Received MQTT message: ");
    Serial.println(payload);
    String event = jsonGetString(payload, "event");
    if (event.length() == 0) {
        event = jsonGetString(payload, "type");
    }
    event = toLowerAscii(event);
    Serial.print("[DEBUG] Event type: ");
    Serial.println(event);

    String status = jsonGetString(payload, "status");
    String fingerId = jsonGetString(payload, "fingerId");
    if (fingerId.length() == 0) {
        fingerId = jsonGetString(payload, "finger_id");
    }

    if (event == "pin") {
        handlePinValidationResponse(status);
        return;
    }

    if (event == "finger_add" || event == "finger_delete" || event == "finger_auth") {
        handleFingerValidationResponse(status, event, fingerId);
        return;
    }

    if (event == "device" || event == "device_status") {
        handleDeviceStatusResponse(status);
        return;
    }

    if (event == "lock" || event == "unlock" || event == "lock_state") {
        String state = jsonGetString(payload, "state");
        if (state.length() > 0) {
            lockState = state;
        } else if (event == "lock") {
            lockState = "locked";
        } else if (event == "unlock") {
            lockState = "unlocked";
        }
        Serial.print("[DEBUG] Lock state updated to: ");
        Serial.println(lockState);
        return;
    }
}

static void handleOtpRequest()
{
    generatedOtp = 100000U + (esp_random() % 900000U);
    otpPending = true;
    otpFailedAttempts = 0;
    Serial.print("[DEBUG] OTP generated: ");
    Serial.println(generatedOtp);

    String payload = "{\"event\":\"otp_generated\",\"otp\":\"" + String(generatedOtp) + "\"}";
    publishEventPayload(payload);
}

static void verifyOtpInput(const String &otpText)
{
    Serial.print("[DEBUG] OTP entered: ");
    Serial.println(otpText);
    if (!otpPending) {
        Serial.println("[DEBUG] No OTP pending");
        sendUnauthorized();
        return;
    }

    if (!isAllDigits(otpText)) {
        Serial.println("[DEBUG] OTP contains non-digits");
        sendUnauthorized();
        return;
    }

    uint32_t enteredOtp = static_cast<uint32_t>(otpText.toInt());
    if (enteredOtp == generatedOtp) {
        Serial.println("[DEBUG] OTP verified successfully");
        otpPending = false;
        otpFailedAttempts = 0;
        sendVerified();
        publishEventPayload("{\"event\":\"otp_verify\",\"status\":\"ok\"}");
        return;
    }

    if (otpFailedAttempts < 255) {
        ++otpFailedAttempts;
    }
    Serial.print("[DEBUG] OTP verification failed, attempt count: ");
    Serial.println(otpFailedAttempts);
    sendUnauthorized();
    publishEventPayload("{\"event\":\"otp_verify\",\"status\":\"failed\"}");
    if (otpFailedAttempts >= kMaxOtpFailedAttempts) {
        publishSecurityAlert("otp_failed_attempts");
        otpPending = false;
    }
}

static void handleUartCommand(String line)
{
    line.trim();
    if (line.length() == 0) {
        return;
    }
    Serial.print("[DEBUG] Received command from STM32: ");
    Serial.println(line);

    String normalized = toLowerAscii(line);

    if (normalized == "help") {
        Serial.println("[DEBUG] Help requested");
        return;
    }

    if (normalized.startsWith("pin:")) {
        String pinValue = line.substring(4);
        pinValue.trim();
        Serial.print("[DEBUG] PIN validation request for: ");
        Serial.println(pinValue);
        String payload = "{\"event\":\"pin\",\"pin\":\"" + pinValue + "\"}";
        publishEventPayload(payload);
        return;
    }

    if (normalized.startsWith("finger:add:")) {
        String fingerId = line.substring(11);
        fingerId.trim();
        Serial.print("[DEBUG] Fingerprint add request for ID: ");
        Serial.println(fingerId);
        String payload = "{\"event\":\"finger_add\",\"fingerId\":\"" + fingerId + "\"}";
        publishEventPayload(payload, false);
        return;
    }

    if (normalized.startsWith("finger:delete:")) {
        String fingerId = line.substring(14);
        fingerId.trim();
        Serial.print("[DEBUG] Fingerprint delete request for ID: ");
        Serial.println(fingerId);
        String payload = "{\"event\":\"finger_delete\",\"fingerId\":\"" + fingerId + "\"}";
        publishEventPayload(payload, false);
        return;
    }

    if (normalized.startsWith("finger:auth:")) {
        String fingerId = line.substring(12);
        fingerId.trim();
        Serial.print("[DEBUG] Fingerprint auth request for ID: ");
        Serial.println(fingerId);
        String payload = "{\"event\":\"finger_auth\",\"fingerId\":\"" + fingerId + "\"}";
        publishEventPayload(payload);
        return;
    }

    if (normalized == "otp:request") {
        Serial.println("[DEBUG] OTP request received");
        handleOtpRequest();
        return;
    }

    if (normalized.startsWith("otp:")) {
        String otpInput = line.substring(4);
        otpInput.trim();
        verifyOtpInput(otpInput);
        return;
    }

    if (otpPending && isAllDigits(line)) {
        verifyOtpInput(line);
        return;
    }

    if (normalized == "lock" || normalized == "unlock") {
        lockState = (normalized == "lock") ? "locked" : "unlocked";
        Serial.print("[DEBUG] Lock command: ");
        Serial.println(lockState);
        String payload = "{\"event\":\"" + normalized + "\",\"state\":\"" + lockState + "\"}";
        publishEventPayload(payload, false);
        return;
    }
    Serial.println("[DEBUG] Unknown command");
}

static void pulsePwrKey(uint32_t pulseMs)
{
    digitalWrite(BOARD_PWRKEY_PIN, LOW);
    delay(100);
    digitalWrite(BOARD_PWRKEY_PIN, HIGH);
    delay(pulseMs);
    digitalWrite(BOARD_PWRKEY_PIN, LOW);
}

static void ensureModemFreshBoot()
{
    // If modem is still alive after ESP reset, force a clean modem power cycle.
    if (!modem.testAT(1000)) {
        return;
    }

    Serial.println("Modem already ON, forcing clean restart...");

    modem.sendAT("+CPOF");
    modem.waitResponse(10000);

    uint32_t start = millis();
    while (millis() - start < 8000) {
        if (!modem.testAT(500)) {
            break;
        }
        delay(300);
    }

    if (modem.testAT(500)) {
        Serial.println("Graceful shutdown failed, using PWRKEY power-off pulse...");
        pulsePwrKey(MODEM_POWEROFF_PULSE_WIDTH_MS);
        delay(3000);
    }
}

static bool waitForModemOnline()
{
    Serial.println("Starting modem...");

    int retry = 0;
    while (!modem.testAT(1000)) {
        Serial.println(".");
        if (retry++ > 30) {
            pulsePwrKey(MODEM_POWERON_PULSE_WIDTH_MS);
            retry = 0;
        }
    }
    Serial.println();
    return true;
}

static bool waitForSimReady()
{
    SimStatus sim = SIM_ERROR;
    while (sim != SIM_READY) {
        sim = modem.getSimStatus();
        switch (sim) {
        case SIM_READY:
            Serial.println("SIM card online");
            return true;
        case SIM_LOCKED:
            Serial.println("The SIM card is locked. Please unlock the SIM card first.");
            break;
        default:
            break;
        }
        delay(1000);
    }
    return false;
}

static bool waitForNetworkRegistration()
{
    int16_t signalQuality = 0;
    RegStatus status = REG_NO_RESULT;

    Serial.print("Waiting for network registration");
    while (status == REG_NO_RESULT || status == REG_SEARCHING || status == REG_UNREGISTERED) {
        status = modem.getRegistrationStatus();
        switch (status) {
        case REG_UNREGISTERED:
        case REG_SEARCHING:
            signalQuality = modem.getSignalQuality();
            Serial.printf("[%lu] Signal Quality:%d\n", millis() / 1000, signalQuality);
            delay(1000);
            break;
        case REG_DENIED:
            Serial.println("Network registration rejected, check APN/SIM settings.");
            return false;
        case REG_OK_HOME:
            Serial.println("Registered on home network");
            break;
        case REG_OK_ROAMING:
            Serial.println("Registered on roaming network");
            break;
        default:
            Serial.printf("Registration Status:%d\n", status);
            delay(1000);
            break;
        }
    }

#ifdef MODEM_REG_SMS_ONLY
    while (status == REG_SMS_ONLY) {
        Serial.println("Registered in SMS-only mode. Data network is unavailable.");
        delay(5000);
        status = modem.getRegistrationStatus();
    }
#endif

    Serial.printf("Registration Status:%d\n", status);
    return true;
}

static bool activateNetwork()
{
    Serial.print("Connecting to network with APN:");
    Serial.println(apn);
    Serial.print("Use IPv6 access point:");
    Serial.println(AppConfig::kUseIpv6AccessPoint ? "true" : "false");

    int retry = 3;
    while (retry--) {
        if (modem.setNetworkActive(apn, AppConfig::kUseIpv6AccessPoint)) {
            return true;
        }
        Serial.println("Enable network failed, retry after 3s...");
        delay(3000);
    }
    return false;
}

static void clearStaleMqttContext()
{
    modem.sendAT("+CMQTTREL=", AppConfig::kMqttClientId);
    modem.waitResponse(3000);
    modem.sendAT("+CMQTTSTOP");
    modem.waitResponse(5000);
}

static String extractNumericToken(const String &text, size_t minLen, size_t maxLen)
{
    String best;
    size_t start = 0;
    while (start < text.length()) {
        while (start < text.length() && !isDigit(text[start])) {
            ++start;
        }

        size_t end = start;
        while (end < text.length() && isDigit(text[end])) {
            ++end;
        }

        size_t len = end - start;
        if (len == 15) {
            return text.substring(start, end);
        }
        if (len >= minLen && len <= maxLen && len > best.length()) {
            best = text.substring(start, end);
        }

        start = end + 1;
    }
    return best;
}

static String readImeiFromCommand(const char *atCommand, uint32_t timeoutMs)
{
    String response;
    modem.sendAT(atCommand);
    if (modem.waitResponse(timeoutMs, response) != 1) {
        return "";
    }
    response.trim();
    return extractNumericToken(response, 14, 17);
}

static String readImeiFromSimcomAti()
{
    String response;
    modem.sendAT("+SIMCOMATI");
    if (modem.waitResponse(10000, response) != 1) {
        return "";
    }

    int imeiLabel = response.indexOf("IMEI:");
    if (imeiLabel < 0) {
        return "";
    }

    String imeiSection = response.substring(imeiLabel);
    return extractNumericToken(imeiSection, 14, 17);
}

static String readModemImei()
{
    String imei = readImeiFromSimcomAti();
    if (imei.length() > 0) {
        return imei;
    }

    imei = readImeiFromCommand("+GSN", 3000);
    if (imei.length() > 0) {
        return imei;
    }

    imei = readImeiFromCommand("+CGSN", 3000);
    return imei;
}

static String buildDeviceId()
{
    String imei = readModemImei();
    if (imei.length() > 0) {
        return imei;
    }

    String ccid = modem.getSimCCID();
    ccid.trim();
    if (ccid.length() >= 12) {
        return String("ccid-") + ccid.substring(ccid.length() - 12);
    }

    uint64_t chipId = ESP.getEfuseMac();
    char chipHex[17] = {0};
    snprintf(chipHex, sizeof(chipHex), "%08lX%08lX", (uint32_t)(chipId >> 32), (uint32_t)chipId);
    return String("esp-") + chipHex;
}

static void buildMqttTopics(const String &rawDeviceId)
{
    String topicPrefix;
    if (String(AppConfig::kTopicRoot).length() > 0) {
        topicPrefix = String(AppConfig::kTopicRoot) + "/" + rawDeviceId;
    } else {
        topicPrefix = rawDeviceId;
    }
    subscribeTopic = topicPrefix + "/subscribe";
    publishTopic = topicPrefix + "/publish";
    statusTopic = topicPrefix + "/status";
}

void mqttCallback(const char *topic, const uint8_t *payload, uint32_t len)
{
    (void)topic;
    String payloadText;
    payloadText.reserve(len);
    for (uint32_t i = 0; i < len; ++i) {
        payloadText += static_cast<char>(payload[i]);
    }

    handleBrokerMessage(payloadText);
}

bool mqttConnect()
{
    Serial.println("[DEBUG] Attempting MQTT connection...");
    // Configure LWT so broker marks device offline on unexpected disconnect.
    modem.setWillMessage(statusTopic.c_str(), AppConfig::kMqttOfflinePayload, 1);

    bool ok = modem.mqtt_connect(
        AppConfig::kMqttClientId,
        AppConfig::kBroker,
        AppConfig::kBrokerPort,
        mqttClientId.c_str(),
        AppConfig::kBrokerUsername,
        AppConfig::kBrokerPassword
    );
    if (!ok || !modem.mqtt_connected()) {
        Serial.println("[ERROR] MQTT connection failed");
        sendUnauthorized();
        return false;
    }

    Serial.println("[DEBUG] MQTT connected successfully");
    modem.mqtt_set_callback(mqttCallback);
    Serial.print("[DEBUG] Subscribing to: ");
    Serial.println(subscribeTopic);
    modem.mqtt_subscribe(AppConfig::kMqttClientId, subscribeTopic.c_str());
    Serial.println("[DEBUG] Publishing online status");
    modem.mqtt_publish(AppConfig::kMqttClientId, statusTopic.c_str(), AppConfig::kMqttOnlinePayload);
    return true;
}

void setup()
{
    // UART0 for debug output
    Serial.begin(115200);
    Serial.println("\n[DEBUG] ====== System Starting ======");
    
    // UART2 for STM32 communication
    Serial2.begin(115200, SERIAL_8N1, 21, 22);
    Serial.println("[DEBUG] UART2 initialized for STM32 (RX:21, TX:22, 115200 baud)");

    SerialAT.begin(MODEM_BAUDRATE, SERIAL_8N1, MODEM_RX_PIN, MODEM_TX_PIN);
    Serial.println("[DEBUG] Modem serial initialized");

#ifdef MODEM_FLIGHT_PIN
    pinMode(MODEM_FLIGHT_PIN, OUTPUT);
    digitalWrite(MODEM_FLIGHT_PIN, HIGH);
#endif

#ifdef MODEM_DTR_PIN
    pinMode(MODEM_DTR_PIN, OUTPUT);
    digitalWrite(MODEM_DTR_PIN, LOW);
#endif

    pinMode(BOARD_PWRKEY_PIN, OUTPUT);
    digitalWrite(BOARD_PWRKEY_PIN, LOW);

    Serial.println("[DEBUG] Ensuring modem fresh boot...");
    ensureModemFreshBoot();
    Serial.println("[DEBUG] Pulsing power key to start modem...");
    pulsePwrKey(MODEM_POWERON_PULSE_WIDTH_MS);
    delay(MODEM_START_WAIT_MS);

    if (!waitForModemOnline()) {
        Serial.println("[ERROR] Failed to bring modem online");
        return;
    }
    if (!waitForSimReady()) {
        Serial.println("[ERROR] SIM card not ready");
        return;
    }

    String version;
    modem.sendAT("+SIMCOMATI");
    modem.waitResponse(10000, version);
    Serial.print("[DEBUG] Modem version: ");
    Serial.println(version);

#ifdef TINY_GSM_MODEM_HAS_NETWORK_MODE
    Serial.println("[DEBUG] Setting network mode...");
    if (!modem.setNetworkMode(MODEM_NETWORK_AUTO)) {
        Serial.println("[ERROR] Failed to set network mode");
        sendUnauthorized();
    }
#endif

    if (AppConfig::kApn[0] != '\0') {
        Serial.print("[DEBUG] Setting APN: ");
        Serial.println(AppConfig::kApn);
        if (!modem.setNetworkAPN(AppConfig::kApn)) {
            Serial.println("[ERROR] Failed to set APN");
            sendUnauthorized();
        }
    }

    if (!waitForNetworkRegistration()) {
        Serial.println("[ERROR] Network registration failed");
        return;
    }

    String ueInfo;
    modem.getSystemInformation(ueInfo);
    Serial.print("[DEBUG] System info: ");
    Serial.println(ueInfo);

    if (!activateNetwork()) {
        Serial.println("[ERROR] Failed to activate network");
        sendUnauthorized();
        return;
    }

    Serial.println("[DEBUG] Waiting for network stability...");
    delay(5000);

    deviceId = buildDeviceId();
    mqttClientId = deviceId;
    Serial.print("[DEBUG] Device ID: ");
    Serial.println(deviceId);
    buildMqttTopics(deviceId);
    Serial.print("[DEBUG] Subscribe topic: ");
    Serial.println(subscribeTopic);
    Serial.print("[DEBUG] Publish topic: ");
    Serial.println(publishTopic);
    Serial.print("[DEBUG] Status topic: ");
    Serial.println(statusTopic);

    Serial.println("[DEBUG] Clearing stale MQTT context...");
    clearStaleMqttContext();
    Serial.println("[DEBUG] Initializing MQTT...");
    modem.mqtt_begin(true, true);
    modem.mqtt_set_certificate(HivemqRootCA);

    Serial.println("[DEBUG] Connecting to MQTT broker...");
    mqttReady = mqttConnect();
    if (mqttReady) {
        Serial.println("[DEBUG] ====== System Ready ======");
        sendDeviceReady();
    } else {
        Serial.println("[ERROR] MQTT connection failed");
    }
}

void loop()
{
    if (!mqttReady) {
        delay(1000);
        return;
    }

    if (millis() > nextMqttCheckMs) {
        nextMqttCheckMs = millis() + 10000UL;
        if (!modem.mqtt_connected()) {
            mqttReady = mqttConnect();
        } else {
            String payload = buildTelemetryJson();
            modem.mqtt_publish(AppConfig::kMqttClientId, publishTopic.c_str(), payload.c_str());
        }
    }

    modem.mqtt_handle();

    // Read from UART2 (STM32 communication)
    while (Serial2.available()) {
        char c = static_cast<char>(Serial2.read());
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            handleUartCommand(serialLineBuffer);
            serialLineBuffer = "";
            continue;
        }
        if (serialLineBuffer.length() < 200) {
            serialLineBuffer += c;
        } else {
            Serial.println("[DEBUG] Buffer overflow, clearing");
            serialLineBuffer = "";
        }
    }

#if defined(ENABLE_AT_DEBUG_LOG)
    while (SerialAT.available()) {
        Serial.write(SerialAT.read());
    }
#endif

    delay(5);
}

#ifndef TINY_GSM_FORK_LIBRARY
#error "This project requires the LilyGo TinyGSM fork from MQTTS/lib/TinyGSM"
#endif