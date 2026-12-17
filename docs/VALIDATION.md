# Validation record · v0.1.0

## Checks performed during development

- Cross-compiled with the AXIS ACAP Native SDK 13.0.0 for aarch64. The SDK validated the manifest and packaged the EAP.
- Rebuilt the same EAP from a clean source directory with identical SDK, settings and source timestamp. Both builds were byte-for-byte identical.
- Verified the executable architecture and runtime dependencies against the SDK sysroot. Checked the packaged file list, model hash, manifest and dashboard assets.
- Tested species filtering, malformed tensors, confirmation and hold, simultaneous species, stale-state reset, bounded history, settings limits, persistence and failed writes.
- Exercised 22 FastCGI requests in AArch64 emulation using Unix socket pairs, a substituted accept function and a simulated event status. These checks covered successful reads and writes, persistence and malformed or cross-origin requests. Binding to the camera's HTTP service still needs a device.
- Checked the browser UI with local test responses, including screen widths from 320 to 1400 pixels, MJPEG playback, disabled states, reconnect, save, undo, fullscreen and overlay cleanup.

## Model smoke tests

Host LiteRT with the packaged quantized model, RGB 300 × 300 input, threshold 0.60. The images are public fixtures. Scores are individual model outputs. These few examples do not establish accuracy or camera performance.

| Test input | Observed output |
| --- | --- |
| Cat | Cat 96.48% |
| Dog | Dog 95.70% |
| Two dogs | Dogs 98.83% and 96.48% |
| Cat and dog side by side | Cat 83.98% on the left and dog 80.47% on the right |
| Uniform gray frame | No pet |
| Close-up of a white dog | Missed. The model predicted bear at 72.27%, which the app filters out. |

Run the host checks on Linux with Python 3.10+, GCC with C++17 support and Node.js.

```sh
bash tests/run.sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install ai-edge-litert==2.5.0 numpy Pillow
python tests/model_smoke.py vendor/pets.tflite
```

The test downloads checksum-verified fixtures. Use `--fixtures PATH` to run with a local copy of all four source images. The known miss is reported separately. Any unexpected mismatch fails the test.

## Q1728 acceptance checklist

Target firmware is AXIS OS 13.0.122. These on-device checks are pending.

- [ ] Install with a matching Developer Mode vendor or a signed EAP. Start, open and restart the app.
- [ ] Check DLPU load, capture format, result age, stream alignment, throughput, memory and CPU over a 30-minute run.
- [ ] Try a full cat, a full dog, two dogs, both species together and an empty room. Repeat in low light and at the intended distances.
- [ ] Verify both state changes in AXIS Rules, including release, short gaps and simultaneous presence. Confirm the configured action runs with the browser closed.
- [ ] Save settings, restart and verify that settings persist and history clears.
- [ ] Pause detection and exercise stream loss and recovery. Check that stale events clear.
- [ ] Repeat with other camera analytics enabled. Record resource use, dropped frames, missed pets and false positives.
