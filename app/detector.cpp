#include "detector.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

std::vector<Detection> decode(const RawFrame& raw, const Settings& cfg) {
    if (!std::isfinite(raw.count) || raw.count < 0 || raw.count > 20 ||
        std::trunc(raw.count) != raw.count)
        throw std::runtime_error("Invalid SSD detection count");

    std::vector<Detection> out;
    for (int i = 0; i < static_cast<int>(raw.count); ++i) {
        // These are zero-based COCO label-map offsets, not category IDs.
        Species species;
        if (raw.classes[i] == 16 && cfg.cats) species = Cat;
        else if (raw.classes[i] == 17 && cfg.dogs) species = Dog;
        else continue;
        const float score = raw.scores[i];
        if (!std::isfinite(score) || score < cfg.confidence / 100.f || score > 1.f) continue;
        const auto& box = raw.boxes[i];
        if (!std::all_of(box, box + 4, [](float v) { return std::isfinite(v); })) continue;
        const float x = std::max(0.f, box[1]), y = std::max(0.f, box[0]);
        const float w = std::min(1.f, box[3]) - x, h = std::min(1.f, box[2]) - y;
        if (w > 0 && h > 0) out.push_back({species, score, x, y, w, h});
    }
    return out;
}

void Detector::configure(const Settings& settings) {
    if (cfg.cats != settings.cats) presence[Cat] = {};
    if (cfg.dogs != settings.dogs) presence[Dog] = {};
    if (cfg.confidence != settings.confidence || cfg.confirm != settings.confirm) {
        for (auto& p : presence) p.hits = 0;
    }
    if (cfg.fps != settings.fps) timestamps.clear();
    cfg = settings;
    detections.clear();
}

void Detector::reset() {
    last = -1;
    presence = {};
    detections.clear();
    timestamps.clear();
}

void Detector::expire(Millis now) {
    // A stalled pipeline must not leave a Rules event latched indefinitely.
    if (!fresh(now)) {
        presence = {};
        detections.clear();
        timestamps.clear();
        return;
    }
    // At one frame per second allow a small scheduling margin before
    // declaring a one-second hold expired, unless we saw an empty frame.
    for (auto& p : presence) {
        const int margin = (p.hits && cfg.fps == 1 && cfg.hold == 1) ? 250 : 0;
        if (p.active && now - p.seen > cfg.hold * 1000 + margin) p = {};
    }
}

void Detector::process(const RawFrame& raw, Millis now, int64_t epoch) {
    auto next = decode(raw, cfg);
    expire(now);
    last = now;
    detections = std::move(next);
    timestamps.push_back(now);
    while (timestamps.size() > 2 && timestamps[1] < now - 3000) timestamps.pop_front();
    for (Species s : {Cat, Dog}) {
        int count = 0;
        float best = 0;
        for (const auto& d : detections) {
            if (d.species != s) continue;
            ++count;
            best = std::max(best, d.score);
        }
        auto& p = presence[s];
        if (!count) {
            p.hits = 0;
            continue;
        }
        p.seen = now;
        p.hits = std::min(p.hits + 1, cfg.confirm);
        if (!p.active && p.hits >= cfg.confirm) {
            p.active = true;
            history.push_front({s, best, count, epoch});
            if (history.size() > 50) history.pop_back();
        }
    }
}

double Detector::fps() const {
    if (timestamps.size() < 2 || timestamps.back() == timestamps.front()) return 0;
    return (timestamps.size() - 1) * 1000.0 / (timestamps.back() - timestamps.front());
}
