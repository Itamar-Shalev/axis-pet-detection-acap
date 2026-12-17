# Pet Detection Lab

[![Verify ACAP](https://github.com/Itamar-Shalev/axis-pet-detection-acap/actions/workflows/verify.yml/badge.svg)](https://github.com/Itamar-Shalev/axis-pet-detection-acap/actions/workflows/verify.yml)

**Cat and dog detection on an AXIS Q1728, with separate camera rules for each species.**

[Itamar Shalev](https://github.com/Itamar-Shalev) · [התקנה ובדיקה בעברית](docs/QUICKSTART_HE.md) · [Build](#build-an-eap) · [Validation](docs/VALIDATION.md) · [API and events](docs/INTEGRATION.md)

**v0.1.0 · Developer preview** &nbsp; | &nbsp; ARTPEC-9 · aarch64 · AXIS OS 13.0.114 through 13.x

The app analyzes channel 1 on the camera. Use it to trigger a recording when a dog enters the garden, for example, while ignoring visits from cats. Closing the dashboard leaves detection and AXIS Rules running.

![Pet Detection Lab dashboard showing a cat detected in a public test image](docs/host-preview.png)

*Desktop preview with a real model prediction on a Google Coral test image. The camera feed and event service are simulated. Q1728 hardware validation is pending.*

## What runs on the camera

- **Live view** shows a box, species and score for each current detection. The cat and dog counters represent the latest analyzed frame.
- **Separate conditions** named **Cat present** and **Dog present** have independent confirmation and release state. Enable either species or both.
- **Recent activity** lists up to 50 confirmed arrivals in memory. Multiple animals of the same species in a frame share a single presence condition.
- **Local operation** needs no external inference server, cloud account or saved camera password. The app saves settings under its own `localdata/`. It writes no photos or video.
- **Status** shows analysis rate, result age and the state of the connection to AXIS Rules. Video and inference update independently, so boxes can lag fast movement.

The model classifies cats and dogs. It cannot identify an individual pet, breed or owner, or distinguish a pet from a stray. Partial views and small or distant animals may be missed. Test on your actual scene before relying on any rule.

## Install and try it

1. Obtain an EAP built for your developer account. For normal installation on AXIS OS 13, sign it with the [AXIS signing service](https://developer.axis.com/acap/how-to-guides/service-portal/acap-application-signing/). For a development camera, use [Developer Mode](https://developer.axis.com/acap/get-started/set-up-developer-environment/set-up-device-advanced/) with the matching vendor ID.
2. In the camera web interface, select **Apps → Add app**, choose the EAP, start **Pet Detection Lab** and select **Open**. Sign in as a camera administrator.
3. Allow time for initial DLPU model compilation. Wait for **Analyzing**, a changing frame age and **AXIS Rules** readiness. Confirm that one visible animal produces the correct box.
4. In **System → Events → Rules**, create a rule for **Cat present** or **Dog present**. Choose the action in AXIS OS. The app itself does not record video or send notifications.

| Setting | Default | Range |
| --- | --- | --- |
| Cats / Dogs | Both on | Independent switches |
| Minimum confidence | 60% | 20–95% |
| Confirmation | 2 consecutive frames | 1–5 frames |
| Hold time | 5 seconds | 1–60 seconds |
| Analysis rate | 4 fps | 1–10 fps requested |

Start with the defaults when sharing the DLPU with other analytics. Compare the measured rate with and without the other apps. Lower the analysis rate if the camera is busy. Turning off both species pauses analysis.

## Build an EAP

Use Python 3.10+ and Docker with Linux containers. On Windows, run these commands from PowerShell after starting Docker Desktop.

```powershell
git clone https://github.com/Itamar-Shalev/axis-pet-detection-acap.git
cd axis-pet-detection-acap
py scripts/build.py --vendor-id YOUR_VENDOR_ID --vendor "Exact vendor from AXIS"
```

On Linux use `python3` in place of `py`. The vendor ID is the ten-character hexadecimal value from AXIS. The build stages a temporary manifest. It leaves the tracked placeholder untouched. Do not commit your account details or EAP to the public repository.

The build checks SHA-256 hashes for the model, JSON header and licenses, runs the pinned **ACAP Native SDK 13.0.0** image offline after downloading dependencies, and verifies the ARM64 executable, model, manifest and web assets inside the EAP. Output goes to `dist/` with a `SHA256SUMS` file. With an already sourced SDK, pass `--sdk-env` to skip Docker. The CI build always uses a placeholder ID and discards its output.

## Implementation

| Path | Purpose |
| --- | --- |
| [camera.cpp](app/camera.cpp) | VDO RGB capture, stride-aware resizing and larod inference on `a9-dlpu-tflite` |
| [detector.cpp](app/detector.cpp) | COCO decoding, bounded boxes, per-species confirmation, hold and stale-state reset |
| [events.cpp](app/events.cpp) | Stateful AXEvent declarations and retry handling |
| [runtime.cpp](app/runtime.cpp) and [http.cpp](app/http.cpp) | Local settings, session state and administrator-only FastCGI API |
| [html](app/html) | Self-contained dashboard with no remote scripts or fonts |
| [tests](tests) | Host-side logic and real-model checks |

This independent project uses a quantized SSD MobileNet V2 COCO model with built-in postprocessing. VDO captures 640 × 360 RGB, with a 1280 × 720 fallback if opening the smaller stream fails. The CPU resizes frames to 300 × 300 and filters predictions. Inference targets the ARTPEC-9 DLPU. It will report a failure and retry if the accelerator is unavailable. There is no hidden CPU inference fallback.

[Third-party notices](NOTICE.md) · [Project rights](LICENSE) · [Report an issue](https://github.com/Itamar-Shalev/axis-pet-detection-acap/issues)
