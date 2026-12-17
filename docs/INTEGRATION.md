# Events and local API

## AXIS Rules

The application declares two stateful properties under the `tnsaxis` namespace. Each has a Boolean data field called `active`.

| Camera condition | Topic path |
| --- | --- |
| Cat present | `CameraApplicationPlatform/PetDetectionLab/CatPresent` |
| Dog present | `CameraApplicationPlatform/PetDetectionLab/DogPresent` |

Each species is evaluated independently. A frame qualifies if at least one enabled detection meets the configured threshold. Consecutive qualifying frames start the event. A gap before confirmation resets that streak. Further sightings extend the event without adding another history entry.

When the last qualifying sighting ages past the hold interval the event clears. At 1 fps with a one-second hold, the detector allows up to 250 ms extra for frame jitter while the last observation was positive. A stalled feed clears both states after three seconds without a result, even during a longer hold. Disabling a species clears it immediately. Reopening the capture stream or reconnecting to larod resets the current state.

**Connected** indicates that both properties were registered and the current state is synchronized with the camera event service. It cannot verify that a recording, email, MQTT message or other downstream action was delivered. Configure and verify those actions separately in AXIS OS.

## Administration API

The ACAP manifest restricts the dashboard and FastCGI endpoint to camera administrators. Use the same authenticated HTTPS origin as the camera UI. The app creates no external TCP listener.

- `GET /local/pet_detection/api.cgi` returns a JSON snapshot.
- `POST /local/pet_detection/api.cgi` replaces all six settings and returns a snapshot on success. Send `Content-Type: application/json` and `X-Pet-Request: 1`. Maximum body size is 1,024 bytes. Cross-origin browser requests are rejected.

```json
{"cats":true,"dogs":true,"confidence":60,"confirm":2,"hold":5,"fps":4}
```

| Response field | Meaning |
| --- | --- |
| `ready`, `status`, `backend` | Fresh results, diagnostic text and configured larod device |
| `age_ms`, `fps` | Age of the most recent completed analysis, or −1 before a result, and measured throughput |
| `cats`, `dogs` | Latest frame counts above threshold |
| `active.cat`, `active.dog` | Confirmed state including hold time |
| `detections[]` | Species `label`, model `score` from 0 to 1, normalized top-left `x`, `y` and size `w`, `h` |
| `history[]` | Newest first. Species, best score, count at confirmation and Unix seconds in `time` |
| `events_ready` | Both AXEvent conditions registered and synchronized |
| `settings` | Last successfully persisted settings, or defaults on first use |

The dashboard uses the camera's channel 1 MJPEG preview. Boxes are browser overlays. They are not burned into the recording. The detected area should match the preview when both use the same 16:9 channel view. Check alignment after changing capture mode or rotation.

Invalid writes return HTTP 400, 403, 405, 413 or 415. A failure to persist settings returns 500 and leaves the running configuration unchanged. Writes go through a private temporary file followed by an atomic rename. Only the settings are persisted. No model input, credentials or detections are written by the app.
