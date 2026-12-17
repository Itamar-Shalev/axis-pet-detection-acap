#include "events.hpp"

#include <axsdk/axevent.h>
#include <syslog.h>

#include <algorithm>
#include <atomic>

namespace {
// AXEvent dispatches declaration callbacks on the default GLib context.
// Only the readiness indicator crosses thread boundaries.
std::atomic<bool> ready{false};
AXEventHandler* handler = nullptr;
bool running = false;
gint64 retry_handler_at = 0;

struct Condition {
    const char* topic;
    const char* name;
    guint id = 0;
    bool declared = false;
    bool registered = false;
    bool last_active = false;
    gint64 retry_at = 0;
    int delay = 1;

    void failed(const char* operation, GError* error) {
        syslog(LOG_WARNING, "AXEvent %s %s failed (%s), retry in %d s",
               topic, operation, error ? error->message : "no detail", delay);
        g_clear_error(&error);
        retry_at = g_get_monotonic_time() + delay * G_USEC_PER_SEC;
        delay = std::min(30, delay * 2);
    }

    static void on_registered(guint declaration, gpointer data) {
        auto& item = *static_cast<Condition*>(data);
        if (declaration != item.id) return;
        item.registered = true;
        item.retry_at = 0;
        item.delay = 1;
        syslog(LOG_INFO, "AXEvent %s registered", item.topic);
    }

    void start() {
        GError* error = nullptr;
        auto* set = ax_event_key_value_set_new();
        auto add_topic = [&](const char* key, const char* value) {
            return ax_event_key_value_set_add_key_value(
                set, key, "tnsaxis", value, AX_VALUE_TYPE_STRING, &error);
        };
        const gboolean initial = FALSE;
        declared = set &&
            add_topic("topic0", "CameraApplicationPlatform") &&
            add_topic("topic1", "PetDetectionLab") &&
            add_topic("topic2", topic) &&
            ax_event_key_value_set_add_nice_names(
                set, "topic1", "tnsaxis", "Application", "Pet Detection Lab", &error) &&
            ax_event_key_value_set_add_nice_names(
                set, "topic2", "tnsaxis", "Event", name, &error) &&
            ax_event_key_value_set_add_key_value(
                set, "active", nullptr, &initial, AX_VALUE_TYPE_BOOL, &error) &&
            ax_event_key_value_set_mark_as_data(set, "active", nullptr, &error) &&
            ax_event_handler_declare(handler, set, FALSE, &id, on_registered, this, &error);
        if (set) ax_event_key_value_set_free(set);
        if (!declared) failed("declaration", error);
        else if (!registered) retry_at = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
    }

    bool send(bool active) {
        GError* error = nullptr;
        const gboolean value = active;
        auto* set = ax_event_key_value_set_new();
        const bool added = set && ax_event_key_value_set_add_key_value(
            set, "active", nullptr, &value, AX_VALUE_TYPE_BOOL, &error);
        auto* event = added ? ax_event_new2(set, nullptr) : nullptr;
        if (set) ax_event_key_value_set_free(set);
        const bool ok = event && ax_event_handler_send_event(handler, id, event, &error);
        if (event) ax_event_free(event);
        if (!ok) {
            failed("send", error);
            return false;
        }
        last_active = active;
        retry_at = 0;
        delay = 1;
        return true;
    }

    bool update(bool desired, gint64 now) {
        // A property declaration carries the initial false value. Only send
        // changes, coalescing rapid transitions while the service is unavailable.
        if (registered && last_active == desired) return true;
        if (now < retry_at) return false;
        if (registered) return send(desired);
        if (declared) {
            GError* error = nullptr;
            if (ax_event_handler_undeclare(handler, id, &error)) {
                declared = false;
                failed("registration timeout", nullptr);
            } else {
                failed("undeclare", error);
            }
        } else {
            start();
        }
        return false;
    }

    void stop() {
        if (registered && last_active) send(false);
        if (declared && !ax_event_handler_undeclare(handler, id, nullptr))
            syslog(LOG_WARNING, "Could not undeclare AXEvent %s", topic);
        *this = Condition{topic, name};
    }
};

Condition cats{"CatPresent", "Cat present"};
Condition dogs{"DogPresent", "Dog present"};
}  // namespace

void events_init() {
    if (running) return;
    running = true;
    retry_handler_at = 0;
    events_update(false, false);
}

void events_update(bool cat, bool dog) {
    if (!running) return;
    const auto now = g_get_monotonic_time();
    if (!handler) {
        if (now < retry_handler_at) return;
        handler = ax_event_handler_new();
        if (!handler) {
            syslog(LOG_WARNING, "AXEvent unavailable, retry in 5 s");
            retry_handler_at = now + 5 * G_USEC_PER_SEC;
            return;
        }
    }
    const bool cat_ok = cats.update(cat, now);
    const bool dog_ok = dogs.update(dog, now);
    ready.store(cat_ok && dog_ok);
}

void events_stop() {
    running = false;
    ready.store(false);
    if (!handler) return;
    cats.stop();
    dogs.stop();
    ax_event_handler_free(handler);
    handler = nullptr;
}

bool events_ready() {
    return ready.load();
}
