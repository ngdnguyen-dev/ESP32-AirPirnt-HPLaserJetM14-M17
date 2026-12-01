#pragma once

#include <Arduino.h>

bool airprint_mdns_start(const char *hostname, const char *printer_name);
void airprint_mdns_update(const char *hostname, const char *printer_name);
void airprint_mdns_stop();
