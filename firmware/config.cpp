#include "config.h"

// Wi-Fi & NTP
const char *WIFI_SSID     = "Aditya's Galaxy F23 5G";
const char *WIFI_PASSWORD = "12345678";
const long GMT_OFFSET_SEC = 19800; // IST (UTC+5:30)

// Telegram Bot API
String botToken = "7656805521:AAGqQntMP961l-2sPejrOwI1Sd_i8ynaVro";
String chatID   = "6837514414";

// Authorized SKU container tags & employee user badges (4-byte MIFARE UIDs)
const byte AUTH_SKUS[NUM_AUTH_SKUS][4] = {
  {0x53, 0xA7, 0x06, 0x2F},
  {0x83, 0x06, 0x3D, 0x1C}
};

const byte AUTH_USERS[NUM_AUTH_USERS][4] = {
  {0x13, 0x6B, 0x9B, 0xFA},
  {0x13, 0x35, 0x63, 0xFA},
  {0x94, 0x65, 0x92, 0x49}
};
