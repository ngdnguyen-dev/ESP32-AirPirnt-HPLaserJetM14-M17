#pragma once

#include <Arduino.h>
#include <stdint.h>

#define PROXY_MAX_JOBS 8

struct ProxyJob {
  uint32_t id;
  char name[64];
  char user[32];
  char state[16];  // "processing", "completed", "aborted", "canceled"
  char reason[48];
  uint32_t bytes;
  uint32_t pages;
  uint32_t time;   // Unix epoch seconds when SNTP synced, else 0
};

struct ProxyStats {
  uint32_t total_requests;
  uint32_t print_requests;
  uint64_t bytes_sent_to_printer;
  uint32_t errors;
  uint32_t active_connections;
  uint32_t active_job_id;
};

bool ipp_proxy_start(uint16_t port = 631, const char *printer_name = nullptr);
void ipp_proxy_set_printer_name(const char *printer_name);
void ipp_proxy_set_dry_run(bool on);
bool ipp_proxy_get_dry_run();
void ipp_proxy_get_stats(ProxyStats *out);
size_t ipp_proxy_get_jobs(ProxyJob *out, size_t max_jobs);
void ipp_proxy_record_job(const char *name, const char *user, bool ok, uint32_t bytes, uint32_t pages);
