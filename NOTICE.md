# Third-party notices

The application is an independent project by Itamar Shalev, unaffiliated with
Axis Communications AB. AXIS and ARTPEC are trademarks of their respective owners.

The build verifies the following components by SHA-256 and adds their license
texts to the application's packaged LICENSE file.

| Component | Source | Terms |
| --- | --- | --- |
| SSD MobileNet V2 COCO, quantized, with postprocessing | [Google Coral test data](https://github.com/google-coral/test_data/tree/104342d2d3480b3e66203073dac24f4e2dbb4c41) | [Apache 2.0](https://github.com/google-coral/test_data/blob/104342d2d3480b3e66203073dac24f4e2dbb4c41/LICENSE) |
| JSON for Modern C++ 3.12.0 | [Niels Lohmann](https://github.com/nlohmann/json/tree/v3.12.0) | [MIT](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT) |

Runtime libraries provided by AXIS OS include VDO, larod, AXEvent, GLib and
FastCGI. They are dynamically linked and are not redistributed in this package.
The video and inference implementation follows the public SDK interfaces
illustrated in the [Axis object detection example](https://github.com/AxisCommunications/acap-native-sdk-examples/tree/main/object-detection).

The optional host smoke test fetches individual images from Google Coral test
data and [PyTorch Hub](https://github.com/pytorch/hub) into memory. They are
excluded from the EAP. Fixture names, source revisions and hashes are recorded
in the test.

The dashboard preview displays the [cat test image](https://github.com/google-coral/test_data/blob/104342d2d3480b3e66203073dac24f4e2dbb4c41/cat_720p.jpg)
from Google Coral test data, scaled into the live view with a detection overlay.
The fixture is covered by the project's [Apache 2.0 license](docs/Apache-2.0.txt).
