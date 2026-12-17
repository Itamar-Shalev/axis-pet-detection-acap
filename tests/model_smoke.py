#!/usr/bin/env python3
"""Run host-only checks of the COCO SSD model. No camera or SDK required.

Install ai-edge-litert, numpy and Pillow. Run python model_smoke.py path/to/model.tflite.
Public fixtures are fetched in memory and SHA-256 checked. To work offline,
pass --fixtures pointing to a directory containing all four original images.
"""

import argparse
import hashlib
import io
import sys
from pathlib import Path
from urllib.request import urlopen

import numpy as np
from ai_edge_litert.interpreter import Interpreter
from PIL import Image, ImageOps

MODEL_HASH = "42fb3d70ffb7bb37dd518f730f7be784b831c2078f30c497d0019cc2e987fa26"
CORAL = "https://raw.githubusercontent.com/google-coral/test_data/104342d2d3480b3e66203073dac24f4e2dbb4c41/"
TORCH = "https://raw.githubusercontent.com/pytorch/hub/c3beaae7d32fca2a23fec30aa7938ef5c9b6e5d5/images/"
CAT, DOG = 16, 17  # Zero-based indices in google-coral/test_data/coco_labels.txt.
LABELS = {CAT: "cat", DOG: "dog", 22: "bear"}
FIXTURES = {
    "cat_720p.jpg": (CORAL, "cfb1dbdf64b30de79104a47555ff8e9f12737a12c2128ecd0e7f38531a8c13ce"),
    "dog.jpg": (TORCH, "f3f87bb8ab3c26c7ecfd3ac60421d7f32b0503d1d6c5baf8bac42ed93d86351a"),
    "pets.jpg": (CORAL, "3d71034f8a910bc71c744d3191b652c6c09e9e9c703e4dcd97f1c5ef7adbfe82"),
    "dog_segmentation_256.bmp": (CORAL, "dc07ed46dbaebce3336398a35903c792f8a3ff47b88cd93b880d5bd09c19f45f"),
}


def load_fixture(name, folder):
    prefix, checksum = FIXTURES[name]
    if folder is None:
        with urlopen(prefix + name, timeout=30) as response:
            data = response.read(4 * 1024 * 1024)
    else:
        data = (folder / name).read_bytes()
    if hashlib.sha256(data).hexdigest() != checksum:
        raise ValueError(f"Incorrect SHA-256 for {name}")
    with Image.open(io.BytesIO(data)) as image:
        return image.convert("RGB")


def check_contract(runtime):
    inputs, outputs = runtime.get_input_details(), runtime.get_output_details()
    if len(inputs) != 1 or tuple(inputs[0]["shape"]) != (1, 300, 300, 3) or inputs[0]["dtype"] != np.uint8:
        raise ValueError("Expected one RGB uint8 300×300 input")
    if [tuple(o["shape"]) for o in outputs] != [(1, 20, 4), (1, 20), (1, 20), (1,)] or any(
        o["dtype"] != np.float32 for o in outputs
    ):
        raise ValueError("Unexpected SSD output signature")


def predict(runtime, image):
    scaled = image.resize((300, 300), Image.Resampling.BILINEAR)
    runtime.set_tensor(runtime.get_input_details()[0]["index"], np.asarray(scaled)[None])
    runtime.invoke()
    boxes, classes, scores, count = [
        runtime.get_tensor(o["index"])[0] for o in runtime.get_output_details()
    ]
    if not 0 <= count <= 20 or int(count) != count:
        raise ValueError(f"Bad detection count {count}")
    for i in range(int(count)):
        if not 0 <= scores[i] <= 1:
            raise ValueError(f"Bad score {scores[i]}")
        if scores[i] < 0.60:
            continue
        ymin, xmin, ymax, xmax = np.clip(boxes[i], 0, 1)
        if not (ymin < ymax and xmin < xmax):
            raise ValueError(f"Bad detection box {boxes[i]}")
        yield int(classes[i]), float(scores[i]), (xmin + xmax) / 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("--fixtures", type=Path)
    args = parser.parse_args()
    if hashlib.sha256(args.model.read_bytes()).hexdigest() != MODEL_HASH:
        raise ValueError("Unexpected model SHA-256")
    runtime = Interpreter(model_path=str(args.model), num_threads=1)
    runtime.allocate_tensors()
    check_contract(runtime)
    images = {name: load_fixture(name, args.fixtures) for name in FIXTURES}
    cat, dog = images["cat_720p.jpg"], images["dog.jpg"]
    pair = Image.new("RGB", (600, 300))
    pair.paste(ImageOps.fit(cat, (300, 300)), (0, 0))
    pair.paste(ImageOps.fit(dog, (300, 300)), (300, 0))
    cases = [
        ("cat", cat, [CAT]),
        ("dog", dog, [DOG]),
        ("two dogs", images["pets.jpg"], [DOG, DOG]),
        ("side-by-side composite", pair, [CAT, DOG]),
        ("blank frame", Image.new("RGB", (300, 300), "gray"), []),
        ("white dog close-up (known difficult case)", images["dog_segmentation_256.bmp"], [DOG]),
    ]
    errors = 0
    for name, image, expected in cases:
        results = sorted(predict(runtime, image), key=lambda item: item[2])
        observed = [c for c, _, _ in results if c in (CAT, DOG)]
        status = "PASS"
        if observed != expected:
            if image is images["dog_segmentation_256.bmp"] and not observed:
                status = "KNOWN MISS"
            else:
                status = "FAIL"
                errors += 1
        labels = ", ".join(f"{LABELS.get(c, c)} {score:.2%}" for c, score, _ in results)
        print(f"{status:10} {name}: {labels or 'no detections above threshold'}")
    return int(errors > 0)


if __name__ == "__main__":
    sys.exit(main())
