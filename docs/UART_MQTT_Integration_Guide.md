# UART and MQTT Integration Guide

## Purpose
This document defines the command contract between:
- UART user input to device
- Device to broker MQTT messages
- Broker response messages back to device

It is intended for software developers and testers.

## Topic Model
The device uses IMEI as device ID.

If topic root is empty (current configuration), topics are:
- Subscribe topic: <imei>/subscribe
- Publish topic: <imei>/publish
- Status topic: <imei>/status

If topic root is configured, topics are:
- Subscribe topic: <root>/<imei>/subscribe
- Publish topic: <root>/<imei>/publish
- Status topic: <root>/<imei>/status

Current firmware prints all topic values on UART during startup.

## Status and LWT
- On successful MQTT connection, device publishes to status topic: online
- MQTT Last Will is configured to publish to status topic: offline
- offline is broker-generated on unexpected disconnect

## UART Command Contract
Each UART command must end with newline.

Supported commands:
1. help
2. pin:<digits>
3. finger:add:<id>
4. finger:delete:<id>
5. finger:auth:<id>
6. otp:request
7. otp:<6-digit>
8. lock
9. unlock

Command matching is case-insensitive for command text.

## Device Outbound MQTT Messages
All event messages below are published to publish topic.

1. Periodic telemetry:
{"state":"idle","lat":12.971600,"lon":77.594600}

2. PIN validation request from UART pin:<digits>:
{"event":"pin","pin":"123456"}

3. Finger add request from UART finger:add:<id>:
{"event":"finger_add","fingerId":"12"}

4. Finger delete request from UART finger:delete:<id>:
{"event":"finger_delete","fingerId":"12"}

5. Finger auth request from UART finger:auth:<id>:
{"event":"finger_auth","fingerId":"12"}

6. OTP generation request from UART otp:request:
{"event":"otp_generated","otp":"654321"}

7. OTP verification result after UART otp:<value>:
Success: {"event":"otp_verify","status":"ok"}
Failure: {"event":"otp_verify","status":"failed"}

8. Lock and unlock events:
From lock: {"event":"lock","state":"locked"}
From unlock: {"event":"unlock","state":"unlocked"}

9. Security alerts on repeated failures:
PIN threshold: {"event":"security_alert","reason":"pin_failed_attempts"}
Finger threshold: {"event":"security_alert","reason":"finger_failed_attempts"}
OTP threshold: {"event":"security_alert","reason":"otp_failed_attempts"}

## Broker Response Contract
Broker must publish response JSON to subscribe topic.

Required fields:
- event (or type)
- status for pin and finger events
- state for lock state updates
- fingerId or finger_id for finger events (optional but recommended)

OTP response behavior:
- OTP verification is currently done locally on device from UART input and generated OTP.
- Broker response for OTP is optional and intended for backend logging/UI synchronization.

Accepted success status values are:
- ok
- success
- verified
- true

Anything else is treated as failure.

Recommended response payloads:
1. PIN accepted:
{"event":"pin","status":"ok"}

2. PIN rejected:
{"event":"pin","status":"failed"}

3. Finger add result:
{"event":"finger_add","fingerId":"12","status":"ok"}

4. Finger delete result:
{"event":"finger_delete","fingerId":"12","status":"failed"}

5. Finger auth result:
{"event":"finger_auth","fingerId":"12","status":"ok"}

6. Lock state update:
{"event":"lock_state","state":"locked"}

7. Unlock state update:
{"event":"lock_state","state":"unlocked"}

8. OTP generated acknowledgement (optional):
{"event":"otp_generated","status":"accepted"}

9. OTP verify acknowledgement (optional):
{"event":"otp_verify","status":"ok"}

10. OTP verify rejection (optional):
{"event":"otp_verify","status":"failed","reason":"expired_or_mismatch"}

## Failure Counters and Thresholds
Current limits:
- PIN failures: 3
- Finger failures: 3
- OTP failures: 3

Behavior:
- On success for PIN or finger, corresponding counter resets to 0
- On threshold reached, device publishes security_alert event
- OTP flow is local verification; on threshold reached, OTP pending state is cleared

## Tester Checklist
1. Start monitor and note printed topics.
2. Verify periodic telemetry JSON appears on publish topic.
3. Send UART pin command and publish broker pin response to subscribe topic.
4. Repeat failed pin responses 3 times and verify security_alert message.
5. Send UART finger add/delete/auth commands and verify response handling.
6. Repeat failed finger responses 3 times and verify security_alert message.
7. Send UART otp:request and read generated OTP from publish topic.
8. Send wrong otp:<value> 3 times and verify otp_verify failed messages plus security_alert.
9. Send new otp:request, then correct otp:<value>, verify otp_verify ok.
10. Send UART lock and unlock, verify corresponding events.
11. Test LWT by forced disconnect and confirm status topic gets offline.

## Notes
- If MQTT is disconnected, event publish attempts are rejected locally.
- Unknown broker event values are ignored after logging.
- OTP broker responses are optional in current firmware and are not required for local OTP pass/fail.
- Unknown UART commands print help guidance.
