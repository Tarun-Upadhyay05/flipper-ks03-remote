#pragma once
#include <stdint.h>
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
uint32_t furi_get_tick(void);
#define FURI_LOG_E(...) ((void)0)
#define FURI_LOG_W(...) ((void)0)
