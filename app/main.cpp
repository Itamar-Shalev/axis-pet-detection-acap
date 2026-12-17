#include "camera.hpp"
#include "events.hpp"
#include "http.hpp"
#include "runtime.hpp"

#include <glib-unix.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;

namespace {
volatile std::sig_atomic_t stopping = 0;
void stop_handler(int) { stopping = 1; }

void analyze(Runtime& state) {
    while (!state.stop) {
        try {
            if (!state.requested_fps()) {
                state.on_status("Detection paused");
                while (!state.stop && !state.requested_fps()) std::this_thread::sleep_for(200ms);
                continue;
            }
            run_camera(state.stop, [&] { return state.requested_fps(); },
                       [&](const RawFrame& f) { state.on_frame(f); },
                       [&](const std::string& msg) { state.on_status(msg); });
            if (!state.stop) throw std::runtime_error("Camera pipeline stopped");
        } catch (const std::exception& e) {
            syslog(LOG_ERR, "Video analysis: %s", e.what());
            state.on_status(std::string(e.what()).substr(0,200) + ". Retrying in 5 seconds.");
            for (int i = 0; !state.stop && i < 50; ++i) std::this_thread::sleep_for(100ms);
        }
    }
}
} // namespace

int main() {
    openlog("pet_detection", LOG_PID, LOG_USER);
    std::signal(SIGTERM, stop_handler);
    std::signal(SIGINT, stop_handler);
    std::signal(SIGPIPE, SIG_IGN);
    try {
        if (mkdir("localdata", 0700) != 0 && errno != EEXIST)
            throw std::runtime_error("Could not open local application storage");
        Runtime state("localdata/settings.json");
        const int listener = open_api();
        std::atomic_bool api_done{false}, camera_done{false};
        std::thread http([&] { serve_api(listener, state); api_done = true; });
        std::thread camera([&] { analyze(state); camera_done = true; });
        events_init();
        syslog(LOG_INFO, "Pet Detection Lab started");
        while (!stopping && !state.stop) {
            for (int i = 0; i < 32 && g_main_context_iteration(nullptr, FALSE); ++i) {}
            auto [cat,dog] = state.tick();
            events_update(cat, dog);
            std::this_thread::sleep_for(100ms);
        }
        state.stop = true;
        shutdown(listener, SHUT_RDWR);
        events_stop();
        // Do not wait indefinitely for a client or for the first DLPU compilation.
        const int result = stopping ? EXIT_SUCCESS : EXIT_FAILURE;
        for (int i = 0; i < 40 && (!api_done || !camera_done); ++i)
            std::this_thread::sleep_for(50ms);
        if (!api_done || !camera_done) std::_Exit(result);
        http.join();
        camera.join();
        close(listener);
        return result;
    } catch (const std::exception& e) {
        syslog(LOG_ERR, "Startup failed: %s", e.what());
        return EXIT_FAILURE;
    }
}
