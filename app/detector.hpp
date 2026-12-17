#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// COCO SSD MobileNet V2 with the built-in TFLite postprocessor.
struct RawFrame {
    float boxes[20][4];  // ymin, xmin, ymax, xmax
    float classes[20];
    float scores[20];
    float count;
};

struct Settings {
    bool cats = true, dogs = true;
    int confidence = 60, hold = 5, confirm = 2, fps = 4;
};

enum Species { Cat, Dog };
inline const char* label(Species s) { return s == Cat ? "cat" : "dog"; }
struct Detection {
    Species species;
    float score, x, y, w, h;
};
struct Visit {
    Species species;
    float score;
    int count;
    int64_t time;
};

using Millis = int64_t;
std::vector<Detection> decode(const RawFrame& raw, const Settings& cfg);

class Detector {
    struct Presence {
        int hits = 0;
        bool active = false;
        Millis seen = -1;
    };
    std::array<Presence, 2> presence{};
    std::deque<Millis> timestamps;
public:
    Settings cfg;
    std::vector<Detection> detections;
    std::deque<Visit> history;
    Millis last = -1;
    void configure(const Settings& settings);
    void process(const RawFrame& raw, Millis now, int64_t epoch);
    void expire(Millis now);
    void reset();
    double fps() const;
    bool active(Species s) const { return presence[s].active; }
    bool fresh(Millis now) const { return last >= 0 && now - last < 3000; }
};
