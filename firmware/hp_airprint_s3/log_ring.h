#pragma once

#include <Arduino.h>
#include <stdarg.h>

void log_ring_init();
void log_printf(const char *tag, const char *fmt, ...);
String log_ring_dump();
void log_ring_clear();
