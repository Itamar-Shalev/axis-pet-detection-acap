#pragma once

// Initialize once, then update at 100 ms intervals on the default GLib context.
void events_init();
void events_update(bool cat, bool dog);
void events_stop();

// True after both Rules conditions have been registered and synchronized.
// Safe to read from the HTTP thread.
bool events_ready();
