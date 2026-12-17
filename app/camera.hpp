#pragma once

#include "detector.hpp"

#include <atomic>
#include <functional>
#include <string>

// Run on one worker thread. Callbacks are synchronous. A device or model
// failure releases the stream and inference session, then throws runtime_error.
void run_camera(std::atomic_bool& stop,
                std::function<int()> fps,
                std::function<void(const RawFrame&)> on_frame,
                std::function<void(const std::string&)> on_status);
