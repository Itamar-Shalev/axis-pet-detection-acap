#include "detector.hpp"
#include "runtime.hpp"
#include "json.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using nlohmann::json;
namespace fs = std::filesystem;

RawFrame animals() {
    RawFrame raw{};
    raw.count = 4;
    for (int i = 0; i < 4; ++i) {
        raw.classes[i] = i == 0 ? 16 : i == 3 ? 0 : 17;
        raw.scores[i] = .8f + i * .05f;
        raw.boxes[i][0] = .25f;
        raw.boxes[i][1] = .2f * i;
        raw.boxes[i][2] = .5f;
        raw.boxes[i][3] = .2f * i + .15f;
    }
    return raw;
}

void verify_decode() {
    auto raw = animals();
    auto boxes = decode(raw, {});
    assert(boxes.size() == 3 && boxes[0].species == Cat && boxes[2].species == Dog);
    assert(boxes[0].x == 0 && boxes[0].y == .25f && boxes[0].h == .25f);
    raw.scores[0] = .6f;
    raw.boxes[0][0] = -.1f;
    raw.boxes[0][3] = 1.01f;
    raw.scores[1] = .59f;
    raw.boxes[2][1] = NAN;
    boxes = decode(raw, {});
    assert(boxes.size() == 1 && boxes[0].w == 1 && boxes[0].y == 0);
    raw.boxes[0][3] = -.2f;
    assert(decode(raw, {}).empty());
    raw = animals();
    raw.scores[0] = INFINITY;
    raw.scores[1] = NAN;
    raw.classes[2] = 16.5f;
    assert(decode(raw, {}).empty());
    for (float count : {-1.f, 21.f, NAN, INFINITY, .5f}) {
        bool rejected = false;
        raw.count = count;
        try { decode(raw, {}); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
}

void verify_presence() {
    Detector d;
    d.process(animals(), 0, 90);
    assert(!d.active(Cat) && d.history.empty());
    d.process({}, 250, 90);
    d.process(animals(), 500, 91);
    assert(!d.active(Dog));
    d.process(animals(), 750, 91);
    assert(d.active(Cat) && d.active(Dog) && d.history.size() == 2);
    assert(d.history.front().count == 2 && d.history.front().species == Dog);
    assert(d.fps() == 4);
    auto cat = animals();
    cat.count = 1;
    for (int i = 1; i <= 20; ++i) d.process(cat, 750 + 250*i, 91+i/4);
    assert(d.active(Dog));
    d.expire(5751);
    assert(!d.active(Dog) && d.active(Cat) && d.history.size() == 2);
    d.expire(8750);
    assert(!d.active(Cat) && d.detections.empty() && !d.fresh(8750) && d.fps() == 0);
    d.configure({false,true,60,1,1,1});
    d.process(animals(), 9000, 100);
    d.process(animals(), 10050, 101);
    assert(d.history.size() == 3 && d.active(Dog) && !d.active(Cat));
    d.configure({true,false,60,1,1,4});
    assert(!d.active(Dog));
    for (int i = 0; i < 55; ++i) {
        d.process(animals(), 11000 + i*2000, 110+i);
        d.process({}, 12500 + i*2000, 111+i);
    }
    assert(d.history.size() == 50 && d.history.back().time == 115 && d.history.front().time == 164);
}

void verify_api(const fs::path& root) {
    const auto path = (root / "settings.json").string();
    Runtime state(path);
    auto get = [&] { return json::parse(state.snapshot(true)); };
    assert(!get()["ready"] && get()["age_ms"] == -1 && get()["events_ready"]);
    json cfg = get()["settings"];
    for (json bad : {json(-1), json(96), json(0), json(20.5), json(false), json("63"),
                     json(UINT64_MAX), json(nullptr)}) {
        cfg["confidence"] = bad;
        assert(state.update(cfg.dump()) == 400);
    }
    assert(state.update("{}") == 400 && state.update("invalid") == 400);
    assert(state.update(std::string(2000, '[')) == 400);
    assert(!fs::exists(path));
    cfg["confidence"] = 75;
    cfg["confirm"] = 1;
    cfg["dogs"] = false;
    assert(state.update(cfg.dump()) == 200);
    state.on_frame(animals());
    const auto current = get();
    assert(current["ready"] && current["active"]["cat"] && !current["active"]["dog"]);
    assert(current["detections"].size() == 1 && current["history"].size() == 1);
    Runtime restarted(path);
    const auto restored = json::parse(restarted.snapshot(false));
    assert(restored["settings"] == cfg && restored["history"].empty() && !restored["events_ready"]);
    assert(!fs::exists(path + ".tmp"));
    cfg["cats"] = false;
    assert(state.update(cfg.dump()) == 200 && !state.tick().first && state.requested_fps() == 0);
    Runtime unwritable((root / "missing" / "settings.json").string());
    assert(unwritable.update(cfg.dump()) == 500 && unwritable.requested_fps() == 4);
    state.on_status("Reconnecting");
    assert(!get()["ready"] && get()["history"].size() == 1);
}

int main() {
    char folder[] = "/tmp/pet-test-XXXXXX";
    if (!mkdtemp(folder)) return 1;
    verify_decode();
    verify_presence();
    verify_api(folder);
    fs::remove_all(folder);
    std::cout << "PASS  SSD decoding, input bounds, confirmation, hold, stale data, FIFO and settings\n";
}
