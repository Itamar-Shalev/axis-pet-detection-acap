#include "runtime.hpp"
#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <stdexcept>
#include <syslog.h>
#include <unistd.h>

using json = nlohmann::json;

Millis now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

namespace {
json encode(const Settings& s) {
    return {{"cats",s.cats},{"dogs",s.dogs},{"confidence",s.confidence},
            {"hold",s.hold},{"confirm",s.confirm},{"fps",s.fps}};
}

Settings parse(const std::string& text) {
    // The settings schema is flat. Reject nesting before running a full JSON parser.
    if (text.empty() || text.size() > 1024 || text.find('[') != std::string::npos ||
        std::count(text.begin(), text.end(), '{') != 1)
        throw std::invalid_argument("Invalid settings");
    const auto j = json::parse(text);
    if (!j.is_object() || j.size() != 6 || !j.at("cats").is_boolean() || !j.at("dogs").is_boolean())
        throw std::invalid_argument("Full settings required");
    auto integer = [&](const char* key, int low, int high) {
        const auto& v = j.at(key);
        if (!v.is_number_integer() || v < low || v > high)
            throw std::invalid_argument("Settings out of range");
        return v.get<int>();
    };
    return {j.at("cats").get<bool>(), j.at("dogs").get<bool>(), integer("confidence",20,95),
            integer("hold",1,60), integer("confirm",1,5), integer("fps",1,10)};
}

bool persist(const std::string& path, const std::string& data) {
    const std::string tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size()) && fsync(fd) == 0;
    if (close(fd) != 0) ok = false;
    if (ok && rename(tmp.c_str(), path.c_str()) == 0) return true;
    unlink(tmp.c_str());
    return false;
}
} // namespace

Runtime::Runtime(std::string settings_path) : path(std::move(settings_path)) {
    std::ifstream in(path);
    if (!in) return;
    std::string text(1025, ' ');
    in.read(text.data(), text.size());
    text.resize(in.gcount());
    try {
        detector.configure(parse(text));
    } catch (const std::exception&) {
        syslog(LOG_WARNING, "Invalid settings. Using defaults until the next save.");
    }
}

int Runtime::update(const std::string& body) {
    Settings next;
    try { next = parse(body); }
    catch (const std::exception&) { return 400; }
    // There is a single FastCGI writer. Keep flash I/O outside the detector lock.
    if (!persist(path, encode(next).dump())) return 500;
    std::lock_guard guard(lock);
    detector.configure(next);
    return 200;
}

void Runtime::on_status(const std::string& message) {
    std::lock_guard guard(lock);
    status = message;
    detector.reset();
}

void Runtime::on_frame(const RawFrame& frame) {
    std::lock_guard guard(lock);
    detector.process(frame, now_ms(), std::time(nullptr));
    status.clear();
}

int Runtime::requested_fps() {
    std::lock_guard guard(lock);
    return (detector.cfg.cats || detector.cfg.dogs) ? detector.cfg.fps : 0;
}

std::pair<bool, bool> Runtime::tick() {
    std::lock_guard guard(lock);
    detector.expire(now_ms());
    return {detector.active(Cat), detector.active(Dog)};
}

std::string Runtime::snapshot(bool events_ready) {
    Detector d;
    std::string message;
    Millis now;
    {
        std::lock_guard guard(lock);
        d = detector;
        message = status;
        now = now_ms();
    }
    d.expire(now);
    const bool ready = d.fresh(now);
    int cats = 0, dogs = 0;
    auto boxes = json::array(), visits = json::array();
    for (const auto& b : d.detections) {
        if (b.species == Cat) ++cats;
        else ++dogs;
        boxes.push_back({{"label",label(b.species)},{"score",b.score},{"x",b.x},{"y",b.y},
                         {"w",b.w},{"h",b.h}});
    }
    for (const auto& v : d.history)
        visits.push_back({{"label",label(v.species)},{"score",v.score},{"time",v.time},{"count",v.count}});
    if (message.empty()) message = ready ? "Running" : "Waiting for fresh frames";
    json result = {{"ready",ready},{"status",message},{"backend","a9-dlpu-tflite"},
                   {"fps",d.fps()},{"age_ms",d.last < 0 ? -1 : now-d.last},
                   {"cats",cats},{"dogs",dogs},{"events_ready",events_ready},
                   {"active",{{"cat",d.active(Cat)},{"dog",d.active(Dog)}}},
                   {"detections",std::move(boxes)},{"history",std::move(visits)},
                   {"settings",encode(d.cfg)}};
    return result.dump(-1,' ',false,json::error_handler_t::replace);
}
