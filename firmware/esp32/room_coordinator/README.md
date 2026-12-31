# Room1 appliance coordinator

Use a dedicated ESP32-C6 with its own USB serial port. Keep the radar, CSI and
passive Zigbee capture ports separate. The coordinator serves bound on/off
endpoints and optional Level Control. It cannot manage every Zigbee cluster.

1. Build this directory with Arduino-ESP32 3.3.5 and FQBN
   `esp32:esp32:esp32c6:ZigbeeMode=zczr,PartitionScheme=zigbee_zczr`.
   Flash only the designated coordinator, preserving its Zigbee NVS on upgrades.
2. In the Room1 Python environment, install the sibling Whispy checkout with
   `pip install ./packages/whispy './packages/whispy-sensor-zigbee[coordinator]'`
   from the Whispy repository root.
3. Set `THOTH_ZIGBEE_PORT=/dev/serial/by-id/<coordinator>` for the Room1 daemon.
   Give its service user serial access. Configure a nonempty Room1 local API
   token. Set `THOTH_ROOM_NODE_URL` (HTTPS or loopback tunnel) and
   `THOTH_ROOM_NODE_TOKEN` only on Edge Brain. Restart both services.
4. In Devices, open Room1, start discovery, and put a compatible appliance into
   pairing mode. Joining closes after 60 seconds. Refresh, read power, then
   exercise a power change and verify it. Test dimming only on supported lights.
   Removing a device sends a network leave request and requires pairing again.

The bearer-protected `/api/v1/appliances` route accepts GET for the binding
table and POST for `open`, `close`, `read`, `power`, `level`, `rename` or `remove`.
Device operations take `id` (IEEE address and endpoint). Power uses a boolean
`value`, brightness uses integer percentages 1–100, and rename uses `name`.
An unconfirmed operation returns an error. Read again before retrying.
