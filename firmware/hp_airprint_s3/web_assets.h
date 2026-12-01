#pragma once
#include <stddef.h>
#include <stdint.h>

struct WebAsset {
  const char *path;
  const char *content_type;
  const char *etag;
  const uint8_t *data;
  size_t len;
};

const WebAsset *web_asset_find(const char *path);
