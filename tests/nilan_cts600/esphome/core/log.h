#pragma once
#include <cstdio>
extern int g_verbose;
#define ESP_LOGW(tag, ...) do { printf("[W] " __VA_ARGS__); printf("\n"); } while (0)
#define ESP_LOGI(tag, ...) do { if (g_verbose) { printf("[I] " __VA_ARGS__); printf("\n"); } } while (0)
#define ESP_LOGD(tag, ...) do { if (g_verbose) { printf("[D] " __VA_ARGS__); printf("\n"); } } while (0)
#define ESP_LOGV(tag, ...) do {} while (0)
#define ESP_LOGCONFIG(tag, ...) do {} while (0)
#define YESNO(b) ((b) ? "YES" : "NO")
#define LOG_PIN(a, b) do {} while (0)
