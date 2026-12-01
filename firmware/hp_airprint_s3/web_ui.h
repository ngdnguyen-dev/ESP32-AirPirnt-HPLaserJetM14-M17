#pragma once

#include <Arduino.h>
#include "config_store.h"

void web_ui_init(AppConfig *cfg, bool ap_mode);
void web_ui_set_ap_mode(bool ap_mode);
void web_ui_loop();
