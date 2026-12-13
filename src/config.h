#pragma once
#include <Arduino.h>

struct AppConfig {
    char ssid[64];
    char pass[64];
    char indoorIp[40];
    char outdoorIp[40];
    char indoorName[24];
    char outdoorName[24];
    char lat[20];
    char lon[20];
};

void configInit(AppConfig& cfg);

// Blocks: opens AP portal, waits for config, saves to NVS, reboots.
void configRunPortal(AppConfig& cfg);
