#pragma once
#include "cJSON.h"
void glass_io_init(void);
int glass_percent(void);
void glass_key_action(int action);
void glass_snapshot(cJSON *out);
