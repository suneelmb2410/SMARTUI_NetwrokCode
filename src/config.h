#pragma once

#include <Arduino.h>

namespace AppConfig {

// HiveMQ Cloud endpoint and credentials.
constexpr const char *kBroker = "6bb649cdf109417da73ca3f7eb30a997.s1.eu.hivemq.cloud";
constexpr uint16_t kBrokerPort = 8883;
constexpr const char *kBrokerUsername = "thealoneprogrammer";
constexpr const char *kBrokerPassword = "Lipop725981";

// Optional MQTT topic root. Leave empty to use only IMEI-based topics:
//   <device-id>/subscribe
//   <device-id>/publish
// Set a value (for example "fleet") for:
//   <kTopicRoot>/<device-id>/subscribe
//   <kTopicRoot>/<device-id>/publish
constexpr const char *kTopicRoot = "";

// Device availability payloads for MQTT status topic.
constexpr const char *kMqttOnlinePayload = "online";
constexpr const char *kMqttOfflinePayload = "offline";

// SIMCom internal MQTT client slot.
constexpr uint8_t kMqttClientId = 0;

// Leave empty if your operator does not require APN.
constexpr const char *kApn = "";

// Set true only if your SIM profile uses IPv6 PDP context.
constexpr bool kUseIpv6AccessPoint = false;

} // namespace AppConfig