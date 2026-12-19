# Room1 and PineBuds: one Thoth

Set THOTH_GATEWAY_URL to the owner's Edge Brain origin, THOTH_GATEWAY_TOKEN to a
dedicated credential with thoth:read and thoth:chat, and THOTH_DEVICE_ID to
the room node's ID. Prefer HTTPS; trusted local HTTP requires explicit
THOTH_GATEWAY_ALLOW_HTTP=1. Room1 uses the Brain for conversation, non-recording
transcription and persona speech. No independent chat or automatic fallback
after a failed submission. For intentionally disconnected standalone operation,
leave gateway settings unset and set THOTH_ALLOW_OFFLINE_ASSISTANT=1; offline
answers are flagged, and their local memory is separate and not synced.

The existing thoth.wear/v1 BLE service carries gestures and session state.
The phone/DSP route carries audio; the Brain owns intelligence. Firmware
expires stale non-idle session state after three minutes; phone refreshes it
while a session is live. No BLE wire-format changes. Watch findings use the
existing PineTime Alert Notification Service through the phone.
Build and flash firmware only after target-specific validation.
