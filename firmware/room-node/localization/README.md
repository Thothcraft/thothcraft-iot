# Room1 radar localization

Room1 uses the existing [Whispy Example 2 implementation](/home/gad/Desktop/thothcraft/whispy/packages/whispy/whispy/sensors/radar/example2.py) at Whispy revision `b270783c261383cbbd89969d5b8c4ba858bd3736`. The upstream reference is [DreamRF DreamHAT+, example 2](https://github.com/DreamRF/mm-wave-DreamHat-radar#readme). Its downloadable MMW-HAT.zip contains the [tracking example vendored here](/home/gad/Desktop/thothcraft/thothcraft-iot/firmware/room-node/WS/MMW-HAT/MMW-HAT-Release/example_2_track/signal_proc.py). [Infineon’s beamforming application note](https://www.infineon.com/assets/row/public/documents/30/42/infineon-an155322-digital-beamforming-using-the-demo-bgt60tr13c-radar-sensor-applicationnotes-en.pdf) describes the array processing. No second radar detector runs on the Pi.

The driver opens the HAT once. Whispy removes static clutter using moving target indication, windows the samples, computes range and Doppler FFTs and digitally steers beams. It chooses one peak outside the near zone and tests its strength and consistency across frames. The driver copies each three-channel ADC frame and the existing detection result to a local, nonblocking Unix socket. If the consumer falls behind, it drops frames without blocking acquisition. The separate thoth-location service stores calibration and serves the authenticated node endpoint POST /api/v1/localization. The internal FastAPI socket is private to the node account.

## Parameters

| Parameter | Value | Meaning |
|---|---|---|
| Acquisition | config_3rx_3m, RX mask 7 | Three channels, 64 chirps, 128 samples each, 2 MHz sampling |
| Frequency and cadence | 58–60 GHz, 100.0074 ms per frame | About 10 frames/s. Phone and Electron poll at up to 5 Hz |
| Range | 2 GHz sweep, 1 m dead zone | Nominal 7.5 cm range resolution. The zero-padded bins are 3.75 cm apart, with a 4.8 m upper bound |
| Beamforming | 55 beams from −40° to +40° | About 1.48° between beam centres. This spacing does not establish accuracy |
| Clutter and detection | MTI coefficient 0.8, 8 dB threshold | Whispy compares the peak to the median beam-map floor |
| Validation window | 0.25 m and 10° | The port checks available bins around the peak, including near the map edges |
| Confirmation | 2 consecutive frames, 0.75 m maximum jump | The tracker keeps 10 frames with decay 0.8 and holds its previous result for up to 5 missed frames. Only detections from the current frame are displayed |
| Display map | 5 m forward, ±5 m lateral, 0.025 m grid, 0.1 m marker half-width | Rendering parameters only |
| Calibration | range offset in metres and angular offset in radians | Section 3 of the supplied brief runs unchanged with [SciPy least_squares](https://docs.scipy.org/doc/scipy/reference/generated/scipy.optimize.least_squares.html), soft_l1 loss, 0.2 m scale and zero initial offsets |

[Processing defaults](/home/gad/Documents/ChatGPT/thothcraft/room1/processing_config.json) mirror the upstream example. The live response reports the driver's effective processing settings. The driver accepts processing_config or processing_config_path at open. Acquisition or processing changes invalidate the stored fit on the next frame.

## Calibration and validation

1. Open **Room → Calibration → Radar position** on Android or **Devices → Radar position** on Linux Electron. Link Room1 first. Enter measured dimensions and radar pose. The bottom-left corner is the origin. X increases right, Y increases forward. Yaw is counterclockwise from +Y. The radar must be level. Height is metadata. Save and reset after any physical move, including one the software cannot detect.
2. Clear the room for a few seconds and select **Empty room**. This saves a separate baseline recording. Example 2 uses its own adaptive clutter removal. It does not subtract the saved recording.
3. Stand alone at three or more well-separated, measured positions within the beam sector. Allow a second at each point before marking it. The service saves up to ten recent frames, requires five frames and three confirmed detections, and takes the median detected position. Choose **Fit**. Whispy returns forward then lateral. The adapter puts lateral first and transforms the surveyed room points to the radar frame before fitting.
4. At previously unused positions, stand still and select **Validate stationary point**. The service rejects points within 10 cm of training marks. MAE, RMSE and p95 use observed Euclidean errors. Availability counts confirmed frames divided by all sampled frames. Stationary success counts frames within 50 cm divided by all sampled frames. Repeat at multiple locations. An empty set of observations has zero availability and no error estimate.
5. Enable **Relay to Brain** while the view is open. A Bluetooth write to a0630106 under a0630100 requests an authenticated LAN fetch. The relay sends at most one confirmed position per room per minute to /v1/local/timeline/observations. BLE carries no coordinates or Wi-Fi passwords. Linux requires BlueZ and PyGObject.

Room1 stores profile.json and raw NPZ recordings beneath ~/.thoth/localization on the Pi. Recordings retain ADC samples, pose, acquisition settings, detection diagnostics, range and azimuth when observed. The tracker does not report elevation, individual Doppler velocity, multi-person IDs or Kalman tracks. A motionless person can disappear as static clutter. Treat the single marker as an observation, never an identity.

## Deployment evidence

The isolated synthetic test ran the tracker directly from the card. An empty input produced no detection. A centred tone at range bin 50 returned 1.875 m forward and zero lateral displacement. Separate fixtures verified profile reload, rejecting reused validation points, suppressing held detections and invalidating a changed acquisition configuration. These checks cannot establish occupied-room accuracy or real-time throughput.

The flash installer restores normal boot arguments before installing, checks five original file hashes, preserves pre-v6 copies, and uses bundled ARM64 dependencies. Inspect thoth-v6.log on the boot partition after startup if Room1 remains offline. On the Pi check systemctl status thoth-location thoth ssh NetworkManager. Physical boot and live validation require the card in Room1.

A second synthetic survey rotated the mount by 90° and injected known biases of +0.08 m and −0.05 rad. The supplied fit recovered both within 0.000001 in their respective units. A host FastAPI smoke test also verified the private Unix socket, missing-frame error response, ADC delivery and pose configuration. The host test used the host CPU build of the same FastAPI/Uvicorn releases.
