#pragma once

#include <Arduino.h>
#include <stdint.h>

struct OtaGithubStatus {
  char state[24];    // "idle", "connecting", "downloading", "verifying", "rebooting", "error"
  uint32_t written;
  uint32_t total;
  uint8_t percent;
  char message[160];
};

// Start background HTTPS OTA download & flash from an official GitHub Releases .bin URL.
// Returns false with reason in err_out if busy, offline, or URL is not from OTA_GITHUB_REPO.
bool ota_github_start(const char *url, String &err_out);

// True while a GitHub OTA task is actively connecting/downloading/flashing.
bool ota_github_is_running();

// Thread-safe snapshot of current GitHub OTA status for GET /api/ota/status.
void ota_github_get_status(OtaGithubStatus *out);

// Check latest GitHub Release without using rate-limited api.github.com (uses /releases/latest redirect + release.json).
// Writes JSON object into json_out; returns true on success.
bool ota_github_check_latest(String &json_out);
