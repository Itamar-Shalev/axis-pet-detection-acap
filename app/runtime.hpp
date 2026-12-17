#pragma once

#include "detector.hpp"
#include <atomic>
#include <mutex>
#include <string>
#include <utility>

Millis now_ms();

class Runtime {
    std::mutex lock;
    Detector detector;
    std::string status = "Starting camera";
    std::string path;
public:
    std::atomic_bool stop{false};
    explicit Runtime(std::string settings_path);
    void on_frame(const RawFrame& frame);
    void on_status(const std::string& message);
    int requested_fps();
    std::pair<bool, bool> tick();
    std::string snapshot(bool events_ready);
    int update(const std::string& body);
};
