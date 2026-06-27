# System Response Flow Documentation

## UART Configuration
- **UART0 (Serial)**: Debug messages at 115200 baud - connected to USB for monitoring
- **UART2 (Serial2)**: STM32 communication at 115200 baud (RX: GPIO21, TX: GPIO22)

## Responses Sent to STM32 (via UART2)

### 1. Device Status Responses
| Response | When Sent | Trigger |
|----------|-----------|---------|
| `READY` | Device registration complete | MQTT message with status="registered" |
| `VERIFIED` | Authentication successful | Valid PIN, Fingerprint, or OTP |
| `UNAUTHORISED` | Authentication failed | Invalid PIN, Fingerprint, OTP, or MQTT disconnected |

### 2. Command Flow from STM32

#### PIN Validation
- **Input**: `PIN:<pin_value>`
- **Action**: Publishes `{"event":"pin","pin":"<value>"}` to MQTT
- **Response**: Waits for MQTT response, then sends `VERIFIED` or `UNAUTHORISED`
- **Security**: After 3 failed attempts, publishes security alert

#### Fingerprint Add
- **Input**: `FINGER:ADD:<finger_id>`
- **Action**: Publishes `{"event":"finger_add","fingerId":"<id>"}` to MQTT
- **Response**: Silent operation (no VERIFIED/UNAUTHORISED sent to STM32)
- **Security**: Tracks failed attempts

#### Fingerprint Delete
- **Input**: `FINGER:DELETE:<finger_id>`
- **Action**: Publishes `{"event":"finger_delete","fingerId":"<id>"}` to MQTT
- **Response**: Silent operation (no VERIFIED/UNAUTHORISED sent to STM32)
- **Security**: Tracks failed attempts

#### Fingerprint Auth
- **Input**: `FINGER:AUTH:<finger_id>`
- **Action**: Publishes `{"event":"finger_auth","fingerId":"<id>"}` to MQTT
- **Response**: Sends `VERIFIED` or `UNAUTHORISED` based on MQTT response
- **Security**: After 3 failed attempts, publishes security alert

#### OTP Request
- **Input**: `OTP:REQUEST`
- **Action**: Generates 6-digit OTP and publishes `{"event":"otp_generated","otp":"<otp>"}` to MQTT
- **Response**: No immediate STM32 response, waits for OTP verification

#### OTP Verification
- **Input**: `OTP:<otp_value>` or just `<otp_value>` (if OTP pending)
- **Action**: Verifies against generated OTP
- **Response**: Sends `VERIFIED` or `UNAUTHORISED`
- **Security**: After 3 failed attempts, publishes security alert and clears pending OTP

#### Lock/Unlock Control
- **Input**: `LOCK` or `UNLOCK`
- **Action**: Publishes `{"event":"lock/unlock","state":"locked/unlocked"}` to MQTT
- **Response**: No VERIFIED/UNAUTHORISED sent (silent operation)

## Debug Messages (UART0)

All operations are logged with `[DEBUG]` prefix for monitoring:

### System Initialization
```
[DEBUG] ====== System Starting ======
[DEBUG] UART2 initialized for STM32 (RX:21, TX:22, 9600 baud)
[DEBUG] Modem serial initialized
[DEBUG] Ensuring modem fresh boot...
[DEBUG] Pulsing power key to start modem...
[DEBUG] Starting modem...
[DEBUG] SIM card online
[DEBUG] Registered on home network
[DEBUG] Connecting to network with APN: <apn>
[DEBUG] Device ID: <imei/ccid/esp-chipid>
[DEBUG] Subscribe topic: <topic>
[DEBUG] Publish topic: <topic>
[DEBUG] Status topic: <topic>
[DEBUG] Clearing stale MQTT context...
[DEBUG] Initializing MQTT...
[DEBUG] Connecting to MQTT broker...
[DEBUG] MQTT connected successfully
[DEBUG] Subscribing to: <topic>
[DEBUG] Publishing online status
[DEBUG] ====== System Ready ======
```

### Runtime Operations
```
[DEBUG] Received command from STM32: <command>
[DEBUG] Sending to STM32: <response>
[DEBUG] Received MQTT message: <payload>
[DEBUG] Event type: <event>
[DEBUG] PIN validation request for: <pin>
[DEBUG] PIN validation response: <status>
[DEBUG] PIN validation successful, resetting fail counter
[DEBUG] OTP generated: <otp>
[DEBUG] OTP entered: <otp>
[DEBUG] OTP verified successfully
[DEBUG] Fingerprint <operation> response: <status>
[DEBUG] Lock state updated to: <state>
[DEBUG] Publishing to MQTT: <payload>
```

### Error Messages
```
[ERROR] Failed to bring modem online
[ERROR] SIM card not ready
[ERROR] Failed to set network mode
[ERROR] Network registration failed
[ERROR] Failed to activate network
[ERROR] MQTT connection failed
[DEBUG] MQTT not ready or disconnected, cannot publish
[DEBUG] No OTP pending
[DEBUG] OTP contains non-digits
[DEBUG] Unknown command
```

## Security Features

### Failed Attempt Tracking
- **PIN**: Max 3 attempts before security alert
- **Fingerprint**: Max 3 attempts before security alert
- **OTP**: Max 3 attempts before security alert and clearing pending state

### Security Alerts Published to MQTT
```json
{"event":"security_alert","reason":"pin_failed_attempts"}
{"event":"security_alert","reason":"finger_failed_attempts"}
{"event":"security_alert","reason":"otp_failed_attempts"}
```

## MQTT Topics Structure

If `kTopicRoot` is set:
- Subscribe: `<kTopicRoot>/<deviceId>/subscribe`
- Publish: `<kTopicRoot>/<deviceId>/publish`
- Status: `<kTopicRoot>/<deviceId>/status`

If `kTopicRoot` is empty:
- Subscribe: `<deviceId>/subscribe`
- Publish: `<deviceId>/publish`
- Status: `<deviceId>/status`

## Telemetry (Every 10 seconds when MQTT connected)
```json
{"state":"idle","lat":12.9716,"lon":77.5946}
```
