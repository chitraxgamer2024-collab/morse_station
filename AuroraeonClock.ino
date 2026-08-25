#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include <AnimatedGIF.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <Fonts/FreeSerifBold24pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeMonoBold24pt7b.h>
#include "GlowTypes.h"
#include "OrnateEngraved.h"
#include "ModSwash.h"
#include "RetroLines.h"
#include "CurvedDidot.h"
#include "BladeDisplay.h"
#include "SculptedSerif.h"
#include "OGSculptedSerif.h"

// Original ESP32 Dev Module / ESP-WROOM-32 wiring.
// Every signal is on the single header row containing GPIO23 through GPIO4.
static const int PIN_MOSI = 23;
static const int PIN_SCLK = 18;
static const int PIN_DC = 22;
static const int PIN_RST = 21;
static const int PIN_BL = -1; // Seven-pin modules have no separate BL connection.
static const int DISPLAY_CS[5] = {19, 5, 17, 16, 4};
static const uint32_t DISPLAY_SPI_HZ = 8000000; // Proven by DisplayDiagnostic on the physical weather module.

// Do not use Arduino's global SPI object here. Its default setup uses GPIO19
// (MISO) and GPIO5 (SS), which are display CS pins in the single-row harness.
// A dedicated VSPI object keeps the chosen GPIO23/18 bus and all CS lines intact.
SPIClass displaySPI(VSPI);
Adafruit_GC9A01A display0(&displaySPI, PIN_DC, DISPLAY_CS[0], -1);
Adafruit_GC9A01A display1(&displaySPI, PIN_DC, DISPLAY_CS[1], -1);
Adafruit_GC9A01A display2(&displaySPI, PIN_DC, DISPLAY_CS[2], -1);
Adafruit_GC9A01A display3(&displaySPI, PIN_DC, DISPLAY_CS[3], -1);
Adafruit_GC9A01A display4(&displaySPI, PIN_DC, DISPLAY_CS[4], -1);
Adafruit_GC9A01A *screens[5] = {&display0, &display1, &display2, &display3, &display4};

struct ScreenStyle {
  String font = "OG Sculpted Serif";
  uint16_t primary = 0xFFFF;
  uint16_t secondary = 0xBDF7;
  uint16_t accent = 0xFE68;
  uint16_t background = 0x0000;
  bool gifMode = false;
};

ScreenStyle styles[5];
Preferences preferences;
AnimatedGIF gif;
File gifFile;
File incomingFile;
String commandLine;
size_t incomingRemaining = 0;
int incomingScreen = -1;
uint32_t lastGifByteAt = 0;
int activeGifScreen = -1;
uint16_t gifLine[240];
int64_t lastRenderedMinuteKey = -1;
int weatherTempC = 29;
int weatherAqi = 78;
int weatherIconCode = 1;
String weatherCondition = "LOADING";
int brightnessPercent = 78;
long timezoneOffsetSeconds = 0;
String wifiSsid;
String wifiPassword;
uint32_t lastWifiAttempt = 0;
bool wifiConnectedReported = false;
bool ntpSyncedReported = false;
uint32_t lastWeatherAttempt = 0;
volatile bool weatherFetchInProgress = false;
volatile bool weatherResultReady = false;
volatile bool weatherResultSuccess = false;
volatile int pendingWeatherTempC = 0;
volatile int pendingWeatherAqi = 0;
volatile int pendingWeatherWmo = 0;
volatile bool pendingWeatherIsDay = true;

static const uint32_t WIFI_RETRY_MS = 20000;
static const uint32_t WEATHER_REFRESH_MS = 15UL * 60UL * 1000UL;
static const char *GHAZIABAD_WEATHER_URL =
  "https://api.open-meteo.com/v1/forecast?latitude=28.6692&longitude=77.4538&current=temperature_2m,weather_code,is_day&timezone=Asia%2FKolkata";
static const char *GHAZIABAD_AQI_URL =
  "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=28.6692&longitude=77.4538&current=us_aqi";

static void reportWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
    Serial.println("WIFI_EVENT|ASSOCIATED");
  } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    Serial.println("WIFI_EVENT|GOT_IP|" + WiFi.localIP().toString());
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    // ESP-IDF reason is the useful evidence: e.g. no access point vs. auth failure.
    Serial.printf("WIFI_EVENT|DISCONNECTED|REASON|%u\n", info.wifi_sta_disconnected.reason);
  }
}

static uint16_t htmlTo565(const String &html) {
  if (html.length() != 7 || html[0] != '#') return 0xFFFF;
  uint32_t rgb = strtoul(html.substring(1).c_str(), nullptr, 16);
  uint8_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

static String gifPath(int screen) { return "/display" + String(screen) + ".gif"; }

static void abortGifUpload(const char *reason) {
  if (incomingFile) incomingFile.close();
  if (incomingScreen >= 0 && incomingScreen < 5) LittleFS.remove(gifPath(incomingScreen));
  incomingRemaining = 0;
  incomingScreen = -1;
  Serial.println(reason);
}

static int hexValue(char value) {
  if (value >= '0' && value <= '9') return value - '0';
  if (value >= 'A' && value <= 'F') return value - 'A' + 10;
  if (value >= 'a' && value <= 'f') return value - 'a' + 10;
  return -1;
}

static bool decodeHex(const String &hex, String &decoded, size_t maximumBytes) {
  if ((hex.length() & 1) != 0 || hex.length() / 2 > maximumBytes) return false;
  decoded = "";
  decoded.reserve(hex.length() / 2);
  for (size_t i = 0; i < hex.length(); i += 2) {
    int high = hexValue(hex[i]), low = hexValue(hex[i + 1]);
    if (high < 0 || low < 0) { decoded = ""; return false; }
    char value = (char)((high << 4) | low);
    if (value == '\0') { decoded = ""; return false; }
    decoded += value;
  }
  return true;
}

static void loadWifiCredentials() {
  preferences.begin("aurora-wifi", true);
  wifiSsid = preferences.getString("ssid", "");
  wifiPassword = preferences.getString("password", "");
  preferences.end();
}

static void saveWifiCredentials() {
  preferences.begin("aurora-wifi", false);
  preferences.putString("ssid", wifiSsid);
  preferences.putString("password", wifiPassword);
  preferences.end();
}

static void clearWifiCredentials() {
  preferences.begin("aurora-wifi", false);
  preferences.remove("ssid");
  preferences.remove("password");
  preferences.end();
  wifiSsid = "";
  wifiPassword = "";
}

static void beginWifiConnection(bool resetRadio = false) {
  if (wifiSsid.length() == 0) return;
  if (WiFi.status() == WL_CONNECTED) return;
  // Never call WiFi.begin() while the driver is still in CONNECTING state.
  // The ESP32 then emits "wifi:sta is connecting, cannot set config" and
  // ignores the new credentials. A timed-out attempt gets a clean restart.
  if (resetRadio) {
    WiFi.disconnect(false, false);
    WiFi.mode(WIFI_OFF);
    delay(100);
  }
  WiFi.mode(WIFI_STA);
  delay(50);
  WiFi.begin(wifiSsid.c_str(), wifiPassword.c_str());
  lastWifiAttempt = millis();
  wifiConnectedReported = false;
  ntpSyncedReported = false;
}

static void reportWifiStatus() {
  if (wifiSsid.length() == 0) Serial.println("WIFI_STATUS|NOT_CONFIGURED");
  else if (WiFi.status() == WL_CONNECTED) Serial.println("WIFI_STATUS|CONNECTED|" + WiFi.localIP().toString());
  else Serial.println("WIFI_STATUS|CONNECTING");
}

static void serviceWifi() {
  if (wifiSsid.length() == 0) return;
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiConnectedReported) {
      wifiConnectedReported = true;
      Serial.println("WIFI_CONNECTED|" + WiFi.localIP().toString());
      configTime(0, 0, "pool.ntp.org", "time.nist.gov");
      Serial.println("NTP_SYNCING");
    }
    if (!ntpSyncedReported && time(nullptr) > 100000) {
      ntpSyncedReported = true;
      Serial.println("NTP_SYNCED|" + String((uint32_t)time(nullptr)));
    }
    return;
  }
  if (wifiConnectedReported) {
    wifiConnectedReported = false;
    ntpSyncedReported = false;
    Serial.println("WIFI_DISCONNECTED");
  }
  if (millis() - lastWifiAttempt >= WIFI_RETRY_MS) {
    Serial.println("WIFI_RETRY");
    beginWifiConnection(true);
  }
}

static bool jsonNumber(const String &json, const char *key, float &value) {
  String needle = String('"') + key + "\":";
  // Open-Meteo returns current_units before current. Start after the live
  // current object so we never attempt to parse unit labels such as "°C".
  int currentObject = json.indexOf("\"current\":{");
  int start = json.indexOf(needle, currentObject < 0 ? 0 : currentObject);
  if (start < 0) return false;
  start += needle.length();
  char *end = nullptr;
  value = strtof(json.c_str() + start, &end);
  return end != json.c_str() + start;
}

static void setWeatherFromWmo(int code, bool isDay) {
  if (code == 0) {
    weatherIconCode = isDay ? 1 : 33;
    weatherCondition = isDay ? "CLEAR" : "NIGHT";
  } else if (code <= 3) {
    weatherIconCode = 7;
    weatherCondition = code == 1 ? "PARTLY CLOUDY" : "CLOUDY";
  } else if (code == 45 || code == 48) {
    weatherIconCode = 11;
    weatherCondition = "FOG";
  } else if ((code >= 51 && code <= 57)) {
    weatherIconCode = 12;
    weatherCondition = "DRIZZLE";
  } else if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) {
    weatherIconCode = 12;
    weatherCondition = "RAIN";
  } else if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) {
    weatherIconCode = 19;
    weatherCondition = "SNOW";
  } else if (code >= 95) {
    weatherIconCode = 15;
    weatherCondition = "STORM";
  } else {
    weatherIconCode = 7;
    weatherCondition = "WEATHER";
  }
}

static bool fetchGhaziabadWeather(int &outTempC, int &outAqi, int &outWmoCode, bool &outIsDay) {
  WiFiClientSecure client;
  client.setInsecure(); // Public no-auth API; avoids requiring a stored CA certificate.
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, GHAZIABAD_WEATHER_URL)) return false;
  int weatherStatus = http.GET();
  String weatherJson = weatherStatus == HTTP_CODE_OK ? http.getString() : "";
  http.end();

  float temperature, wmoCode, isDay;
  if (weatherStatus != HTTP_CODE_OK || !jsonNumber(weatherJson, "temperature_2m", temperature) ||
      !jsonNumber(weatherJson, "weather_code", wmoCode) || !jsonNumber(weatherJson, "is_day", isDay)) return false;

  HTTPClient aqiHttp;
  aqiHttp.setTimeout(8000);
  if (!aqiHttp.begin(client, GHAZIABAD_AQI_URL)) return false;
  int aqiStatus = aqiHttp.GET();
  String aqiJson = aqiStatus == HTTP_CODE_OK ? aqiHttp.getString() : "";
  aqiHttp.end();
  float aqiValue = weatherAqi;
  if (aqiStatus == HTTP_CODE_OK) jsonNumber(aqiJson, "us_aqi", aqiValue);

  outTempC = (int)lroundf(temperature);
  outAqi = max(0, (int)lroundf(aqiValue));
  outWmoCode = (int)lroundf(wmoCode);
  outIsDay = isDay >= 0.5f;
  return true;
}

static void weatherFetchTask(void *) {
  int temperature = 0, aqi = 0, wmoCode = 0;
  bool isDay = true;
  bool success = fetchGhaziabadWeather(temperature, aqi, wmoCode, isDay);
  if (success) {
    pendingWeatherTempC = temperature;
    pendingWeatherAqi = aqi;
    pendingWeatherWmo = wmoCode;
    pendingWeatherIsDay = isDay;
  }
  weatherResultSuccess = success;
  weatherResultReady = true;
  weatherFetchInProgress = false;
  vTaskDelete(nullptr);
}

static void serviceWeather() {
  // Apply completed network work in the main task, where TFT drawing is safe.
  if (weatherResultReady) {
    bool success = weatherResultSuccess;
    weatherResultReady = false;
    if (success) {
      weatherTempC = pendingWeatherTempC;
      weatherAqi = pendingWeatherAqi;
      setWeatherFromWmo(pendingWeatherWmo, pendingWeatherIsDay);
      if (!styles[0].gifMode) drawWeather();
      Serial.println("WEATHER_UPDATED|GHAZIABAD|" + String(weatherTempC) + "|" + String(weatherAqi) + "|" + weatherCondition);
    } else {
      Serial.println("WEATHER_ERROR|GHAZIABAD");
    }
  }
  if (WiFi.status() != WL_CONNECTED) return;
  if (lastWeatherAttempt != 0 && millis() - lastWeatherAttempt < WEATHER_REFRESH_MS) return;
  if (weatherFetchInProgress) return;
  lastWeatherAttempt = millis();
  weatherFetchInProgress = true;
  if (xTaskCreate(weatherFetchTask, "weatherFetch", 8192, nullptr, 1, nullptr) != pdPASS) {
    weatherFetchInProgress = false;
    Serial.println("WEATHER_ERROR|TASK");
  }
}

static void selectFont(Adafruit_GC9A01A &tft, const String &name) {
  if (name == "OG Sculpted Serif") tft.setFont(&OGSculptedSerif);
  else if (name == "Ornate Engraved") tft.setFont(&OrnateEngraved);
  else if (name == "Mod Swash") tft.setFont(&ModSwash);
  else if (name == "Retro Lines") tft.setFont(&RetroLines);
  else if (name == "Curved Didot") tft.setFont(&CurvedDidot);
  else if (name == "Blade Display") tft.setFont(&BladeDisplay);
  else if (name == "Sculpted Serif") tft.setFont(&SculptedSerif);
  else if (name == "Auroraeon Serif" || name == "Serif Display") tft.setFont(&FreeSerifBold24pt7b);
  else if (name == "Sans Bold") tft.setFont(&FreeSansBold24pt7b);
  else if (name == "Matrix Mono" || name == "Digital") tft.setFont(&FreeMonoBold24pt7b);
  else tft.setFont(&FreeSerifBold24pt7b);
}

static void thickLine(Adafruit_GC9A01A &tft, int x0, int y0, int x1, int y1, int width, uint16_t color) {
  float dx = x1 - x0, dy = y1 - y0;
  float length = sqrtf(dx * dx + dy * dy);
  if (length < 1.0f) { tft.fillCircle(x0, y0, max(1, width / 2), color); return; }
  float nx = -dy / length, ny = dx / length;
  int radius = max(0, width / 2);
  for (int offset = -radius; offset <= radius; offset++)
    tft.drawLine(x0 + nx * offset, y0 + ny * offset, x1 + nx * offset, y1 + ny * offset, color);
  tft.fillCircle(x0, y0, radius, color); tft.fillCircle(x1, y1, radius, color);
}

static void nixieWire(Adafruit_GC9A01A &tft, int x0, int y0, int x1, int y1) {
  thickLine(tft, x0, y0, x1, y1, 13, 0x2800); // deep amber halo
  thickLine(tft, x0, y0, x1, y1, 7, 0xA980);  // orange bloom
  thickLine(tft, x0, y0, x1, y1, 3, 0xFB20);  // hot orange wire
  thickLine(tft, x0, y0, x1, y1, 1, 0xFFD2);  // yellow-white core
}

static void nixiePolyline(Adafruit_GC9A01A &tft, const GlowPoint *points, int count) {
  for (int i = 1; i < count; i++) nixieWire(tft, points[i-1].x, points[i-1].y, points[i].x, points[i].y);
}

static void nixieEllipse(Adafruit_GC9A01A &tft, int cx, int cy, int rx, int ry) {
  const int steps = 56;
  int previousX = cx + rx, previousY = cy;
  for (int i = 1; i <= steps; i++) {
    float angle = 2.0f * PI * i / steps;
    int x = cx + cosf(angle) * rx, y = cy + sinf(angle) * ry;
    nixieWire(tft, previousX, previousY, x, y);
    previousX = x; previousY = y;
  }
}

static void drawNixieDigit(Adafruit_GC9A01A &tft, int digit) {
  // Hand-drawn monoline cathode geometry; deliberately different from seven-segment digits.
  switch (digit) {
    case 0: nixieEllipse(tft, 120, 120, 48, 78); break;
    case 1: { const GlowPoint p[]={{88,72},{120,43},{120,197}}; nixiePolyline(tft,p,3); break; }
    case 2: { const GlowPoint p[]={{74,74},{94,45},{145,43},{163,69},{151,96},{77,176},{166,176}}; nixiePolyline(tft,p,7); break; }
    case 3: { const GlowPoint p[]={{76,62},{111,42},{154,51},{157,81},{125,112},{160,133},{157,171},{119,193},{75,174}}; nixiePolyline(tft,p,9); break; }
    case 4: { const GlowPoint a[]={{146,42},{146,195}}; const GlowPoint b[]={{143,43},{75,137},{170,137}}; nixiePolyline(tft,a,2); nixiePolyline(tft,b,3); break; }
    case 5: { const GlowPoint p[]={{164,48},{82,48},{76,111},{126,101},{160,118},{162,157},{139,185},{94,187},{73,170}}; nixiePolyline(tft,p,9); break; }
    case 6: { const GlowPoint p[]={{153,53},{111,57},{78,91},{75,145}}; nixiePolyline(tft,p,4); nixieEllipse(tft,119,148,47,45); break; }
    case 7: { const GlowPoint p[]={{72,50},{168,50},{100,194}}; nixiePolyline(tft,p,3); break; }
    case 8: nixieEllipse(tft,120,84,39,39); nixieEllipse(tft,120,153,46,44); break;
    default: { nixieEllipse(tft,119,91,47,46); const GlowPoint p[]={{162,91},{155,143},{135,181},{91,193}}; nixiePolyline(tft,p,4); break; }
  }
  tft.drawLine(70, 207, 170, 207, 0x3000);
}

static void drawVfdDigit(Adafruit_GC9A01A &tft, int digit) {
  const GlowPoint segments[7][2] = {
    {{86,48},{153,48}}, {{161,57},{154,112}}, {{153,128},{147,184}},
    {{82,193},{143,193}}, {{74,128},{70,184}}, {{81,57},{76,112}}, {{82,120},{151,120}}
  };
  const uint8_t masks[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
  uint8_t mask = masks[constrain(digit,0,9)];
  for (int i=0;i<7;i++) {
    thickLine(tft,segments[i][0].x,segments[i][0].y,segments[i][1].x,segments[i][1].y,11,0x00E4);
    if (!(mask & (1 << i))) continue;
    thickLine(tft,segments[i][0].x,segments[i][0].y,segments[i][1].x,segments[i][1].y,23,0x020C);
    thickLine(tft,segments[i][0].x,segments[i][0].y,segments[i][1].x,segments[i][1].y,13,0x05B2);
    thickLine(tft,segments[i][0].x,segments[i][0].y,segments[i][1].x,segments[i][1].y,7,0x27DA);
    thickLine(tft,segments[i][0].x,segments[i][0].y,segments[i][1].x,segments[i][1].y,2,0xBFFF);
  }
}

static void drawCenteredDigit(int screen, char value) {
  Adafruit_GC9A01A &tft = *screens[screen];
  ScreenStyle &style = styles[screen];
  tft.fillScreen(style.background);
  if (style.font == "Nixie Orange Glow") { drawNixieDigit(tft, value - '0'); return; }
  if (style.font == "VFD Cyan 7-Segment") { drawVfdDigit(tft, value - '0'); return; }
  selectFont(tft, style.font);
  tft.setTextColor(style.primary);
  bool bitmapPreset = style.font == "Ornate Engraved" || style.font == "Mod Swash" ||
    style.font == "Retro Lines" || style.font == "Curved Didot" ||
    style.font == "Blade Display" || style.font == "Sculpted Serif" || style.font == "OG Sculpted Serif" ||
    style.font == "Auroraeon Serif" || style.font == "Serif Display";
  tft.setTextSize(bitmapPreset ? 1 : 2);
  char text[2] = {value, 0};
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor((240 - (int)w) / 2 - x1, (240 - (int)h) / 2 - y1);
  tft.print(text);
  tft.setTextSize(1);
}

static void matrixDot(Adafruit_GC9A01A &tft, int x, int y, uint16_t color, int radius = 2) {
  tft.fillCircle(x, y, radius, color);
}

static void drawMatrixSun(Adafruit_GC9A01A &tft, uint16_t color) {
  const int cx = 120, cy = 70, spacing = 6;
  for (int row = -5; row <= 5; row++) {
    for (int col = -5; col <= 5; col++) {
      int distance = row * row + col * col;
      if (distance <= 25) tft.fillCircle(cx + col * spacing, cy + row * spacing, 2, color);
    }
  }
  const int rays[8][2] = {{0,-42},{30,-30},{42,0},{30,30},{0,42},{-30,30},{-42,0},{-30,-30}};
  for (int i = 0; i < 8; i++) tft.fillCircle(cx + rays[i][0], cy + rays[i][1], 3, color);
}

static void drawMatrixCloud(Adafruit_GC9A01A &tft, uint16_t color, int yOffset = 0) {
  // Nothing-inspired cloud made from a strict 6 px dot grid.
  for (int row = 0; row < 7; row++) {
    int left = row < 2 ? 4 - row : (row < 5 ? 1 : 2);
    int right = row < 2 ? 8 + row : (row < 5 ? 12 : 11);
    for (int col = left; col <= right; col++) {
      if ((row == 0 && col != 6 && col != 7) || (row == 6 && (col < 3 || col > 10))) continue;
      matrixDot(tft, 78 + col * 6, 48 + yOffset + row * 6, color);
    }
  }
}

static void drawMatrixWeatherIcon(Adafruit_GC9A01A &tft, int iconCode, uint16_t accent, uint16_t primary) {
  bool night = iconCode >= 33;
  bool rain = (iconCode >= 12 && iconCode <= 18) || (iconCode >= 39 && iconCode <= 42);
  bool snow = (iconCode >= 19 && iconCode <= 29) || iconCode == 43 || iconCode == 44;
  bool storm = iconCode == 15 || iconCode == 16 || iconCode == 17 || iconCode == 41 || iconCode == 42;
  bool cloudy = (iconCode >= 6 && iconCode <= 18) || iconCode >= 38;

  if (!cloudy && !rain && !snow && !night) { drawMatrixSun(tft, accent); return; }
  if (night && !rain && !snow) {
    // Crescent composed only of coloured dots.
    for (int row = -6; row <= 6; row++) for (int col = -6; col <= 6; col++) {
      int outer = row * row + col * col;
      int cutout = row * row + (col - 3) * (col - 3);
      if (outer <= 36 && cutout > 27) matrixDot(tft, 120 + col * 5, 70 + row * 5, accent);
    }
    return;
  }

  drawMatrixCloud(tft, primary, -8);
  if (storm) {
    const int bolt[6][2] = {{0,0},{-1,1},{0,1},{-1,2},{0,2},{-1,3}};
    for (int i = 0; i < 6; i++) matrixDot(tft, 123 + bolt[i][0] * 6, 92 + bolt[i][1] * 6, accent, 3);
  } else if (rain) {
    for (int i = -3; i <= 3; i += 2) {
      matrixDot(tft, 120 + i * 10, 96, 0x4D9F); matrixDot(tft, 116 + i * 10, 105, 0x4D9F);
    }
  } else if (snow) {
    for (int i = -2; i <= 2; i += 2) {
      int cx = 120 + i * 16;
      matrixDot(tft, cx, 101, 0xBFFF); matrixDot(tft, cx - 5, 96, 0xBFFF, 1);
      matrixDot(tft, cx + 5, 96, 0xBFFF, 1); matrixDot(tft, cx - 5, 106, 0xBFFF, 1);
      matrixDot(tft, cx + 5, 106, 0xBFFF, 1);
    }
  }
}

static void drawWeather() {
  Adafruit_GC9A01A &tft = *screens[0];
  ScreenStyle &s = styles[0];
  tft.fillScreen(s.background);
  drawMatrixWeatherIcon(tft, weatherIconCode, s.accent, s.primary);
  tft.setFont(&FreeMonoBold24pt7b);
  tft.setTextSize(1);
  tft.setTextColor(s.primary);
  String temp = String(weatherTempC) + " C";
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(temp, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor((240 - (int)w) / 2, 154);
  tft.print(temp);
  tft.setFont();
  tft.setTextSize(2);
  tft.setTextColor(s.secondary);
  int conditionWidth = weatherCondition.length() * 12;
  tft.setCursor(max(3, (240 - conditionWidth) / 2), 174); tft.print(weatherCondition);
  tft.setTextColor(s.accent);
  tft.setCursor(76, 198); tft.print("AQI "); tft.print(weatherAqi);
  tft.setTextSize(1);
  char dateText[16] = "NO DATE";
  time_t utcNow = time(nullptr);
  if (utcNow > 100000) {
    time_t localEpoch = utcNow + timezoneOffsetSeconds;
    struct tm localDate;
    gmtime_r(&localEpoch, &localDate);
    strftime(dateText, sizeof(dateText), "%a %d %b", &localDate);
    for (size_t i = 0; dateText[i]; i++) dateText[i] = toupper((unsigned char)dateText[i]);
  }
  tft.setTextColor(s.secondary);
  int dateWidth = strlen(dateText) * 6;
  tft.setCursor((240 - dateWidth) / 2, 216);
  tft.print(dateText);
}

static void drawClock() {
  time_t utcNow = time(nullptr);
  char digits[5];
  if (utcNow < 100000) {
    // Keep the station visibly alive before USB/Wi-Fi time is configured.
    snprintf(digits, sizeof(digits), "0000");
  } else {
    time_t localEpoch = utcNow + timezoneOffsetSeconds;
    struct tm localTime;
    gmtime_r(&localEpoch, &localTime);
    snprintf(digits, sizeof(digits), "%02d%02d", localTime.tm_hour, localTime.tm_min);
  }
  if (!styles[0].gifMode) drawWeather();
  for (int i = 1; i < 5; i++) if (!styles[i].gifMode) drawCenteredDigit(i, digits[i - 1]);
  lastRenderedMinuteKey = utcNow < 100000 ? -1 : (int64_t)(utcNow + timezoneOffsetSeconds) / 60;
}

static int64_t currentMinuteKey() {
  time_t utcNow = time(nullptr);
  return utcNow < 100000 ? -1 : (int64_t)(utcNow + timezoneOffsetSeconds) / 60;
}

// Used for controller changes between minute ticks. Redraw only the edited
// panel so the four untouched displays do not flash.
static void redrawScreenNow(int screen) {
  if (screen < 0 || screen > 4 || styles[screen].gifMode) return;
  if (screen == 0) {
    drawWeather();
    return;
  }
  time_t utcNow = time(nullptr);
  char digits[5];
  if (utcNow < 100000) {
    snprintf(digits, sizeof(digits), "0000");
  } else {
    time_t localEpoch = utcNow + timezoneOffsetSeconds;
    struct tm localTime;
    gmtime_r(&localEpoch, &localTime);
    snprintf(digits, sizeof(digits), "%02d%02d", localTime.tm_hour, localTime.tm_min);
  }
  drawCenteredDigit(screen, digits[screen - 1]);
}

// Hook for the existing AccuWeather request code.
void updateWeatherValues(int temperatureC, int aqi) {
  weatherTempC = temperatureC;
  weatherAqi = aqi;
  if (!styles[0].gifMode) drawWeather();
}

void updateWeatherValues(int temperatureC, int aqi, int accuWeatherIconCode) {
  weatherTempC = temperatureC;
  weatherAqi = aqi;
  weatherIconCode = constrain(accuWeatherIconCode, 1, 44);
  if (!styles[0].gifMode) drawWeather();
}

static void saveSettings() {
  preferences.begin("aurora-clock", false);
  preferences.putInt("brightness", brightnessPercent);
  preferences.putLong("tzOffset", timezoneOffsetSeconds);
  for (int i = 0; i < 5; i++) {
    String prefix = "s" + String(i);
    preferences.putString((prefix + "font").c_str(), styles[i].font);
    preferences.putUShort((prefix + "pri").c_str(), styles[i].primary);
    preferences.putUShort((prefix + "sec").c_str(), styles[i].secondary);
    preferences.putUShort((prefix + "acc").c_str(), styles[i].accent);
    preferences.putUShort((prefix + "bg").c_str(), styles[i].background);
    preferences.putBool((prefix + "gif").c_str(), styles[i].gifMode);
  }
  preferences.end();
}

static void loadSettings() {
  preferences.begin("aurora-clock", true);
  brightnessPercent = preferences.getInt("brightness", 78);
  timezoneOffsetSeconds = preferences.getLong("tzOffset", 0);
  for (int i = 0; i < 5; i++) {
    String prefix = "s" + String(i);
    styles[i].font = preferences.getString((prefix + "font").c_str(), "OG Sculpted Serif");
    styles[i].primary = preferences.getUShort((prefix + "pri").c_str(), 0xFFFF);
    styles[i].secondary = preferences.getUShort((prefix + "sec").c_str(), 0xBDF7);
    styles[i].accent = preferences.getUShort((prefix + "acc").c_str(), 0xFE68);
    styles[i].background = preferences.getUShort((prefix + "bg").c_str(), 0x0000);
    styles[i].gifMode = preferences.getBool((prefix + "gif").c_str(), false);
  }
  preferences.end();
}

static void applyBrightness() {
  if (PIN_BL >= 0) analogWrite(PIN_BL, map(constrain(brightnessPercent, 5, 100), 0, 100, 0, 255));
}

static void *gifOpen(const char *filename, int32_t *size) {
  gifFile = LittleFS.open(filename, "r");
  if (!gifFile) return nullptr;
  *size = gifFile.size();
  return (void *)&gifFile;
}

static void gifClose(void *handle) {
  File *file = static_cast<File *>(handle);
  if (file) file->close();
}

static int32_t gifRead(GIFFILE *file, uint8_t *buffer, int32_t length) {
  File *source = static_cast<File *>(file->fHandle);
  if (!source) return 0;
  // AnimatedGIF can seek again after the final read. Leave the last byte
  // unread on a short read, following the library's LittleFS/SD examples.
  if ((file->iSize - file->iPos) < length) length = file->iSize - file->iPos - 1;
  if (length <= 0) return 0;
  int32_t count = source->read(buffer, length);
  file->iPos = source->position();
  return count;
}

static int32_t gifSeek(GIFFILE *file, int32_t position) {
  File *source = static_cast<File *>(file->fHandle);
  if (!source) return 0;
  source->seek(position);
  file->iPos = source->position();
  return file->iPos;
}

static void gifDraw(GIFDRAW *draw) {
  if (activeGifScreen < 0 || activeGifScreen > 4) return;
  int width = min(draw->iWidth, 240);
  uint8_t *pixels = draw->pPixels;
  uint16_t *palette = draw->pPalette;
  for (int x = 0; x < width; x++) gifLine[x] = palette[pixels[x]];
  int x = max(0, (240 - gif.getCanvasWidth()) / 2 + draw->iX);
  int y = max(0, (240 - gif.getCanvasHeight()) / 2 + draw->iY + draw->y);
  if (y < 240) screens[activeGifScreen]->drawRGBBitmap(x, y, gifLine, min(width, 240 - x), 1);
}

static bool startGif(int screen) {
  if (screen < 0 || screen > 4 || !LittleFS.exists(gifPath(screen))) return false;
  gif.close();
  activeGifScreen = screen;
  styles[screen].gifMode = true;
  screens[screen]->fillScreen(styles[screen].background);
  if (!gif.open(gifPath(screen).c_str(), gifOpen, gifClose, gifRead, gifSeek, gifDraw)) {
    activeGifScreen = -1;
    styles[screen].gifMode = false;
    return false;
  }
  int delayMs = 0;
  if (!gif.playFrame(true, &delayMs)) {
    gif.close();
    activeGifScreen = -1;
    styles[screen].gifMode = false;
    return false;
  }
  return true;
}

static String fieldAt(const String &line, int index) {
  int start = 0;
  for (int current = 0; current < index; current++) {
    start = line.indexOf('|', start) + 1;
    if (start == 0) return "";
  }
  int end = line.indexOf('|', start);
  return end < 0 ? line.substring(start) : line.substring(start, end);
}

static void handleCommand(const String &line) {
  if (line == "HELLO") {
    Serial.println("AURORA_READY|2|5|GC9A01");
  } else if (line == "PING") {
    Serial.println("PONG");
  } else if (line.startsWith("WIFI_SET|")) {
    String newSsid, newPassword;
    if (!decodeHex(fieldAt(line, 1), newSsid, 32) || newSsid.length() == 0 ||
        !decodeHex(fieldAt(line, 2), newPassword, 63)) {
      Serial.println("ERR|WIFI_CREDENTIALS"); return;
    }
    wifiSsid = newSsid;
    wifiPassword = newPassword;
    saveWifiCredentials();
    beginWifiConnection(true);
    Serial.println("OK|WIFI_SAVED");
    Serial.println("WIFI_STATUS|CONNECTING");
  } else if (line == "WIFI_STATUS") {
    reportWifiStatus();
  } else if (line == "WIFI_CLEAR") {
    WiFi.disconnect(true, false);
    clearWifiCredentials();
    wifiConnectedReported = false;
    ntpSyncedReported = false;
    Serial.println("OK|WIFI_CLEARED");
  } else if (line.startsWith("SET|")) {
    int screen = fieldAt(line, 1).toInt();
    String key = fieldAt(line, 2), value = fieldAt(line, 3);
    if (screen < 0 || screen > 4) { Serial.println("ERR|SCREEN"); return; }
    if (key == "font") styles[screen].font = value;
    else if (key == "primary") styles[screen].primary = htmlTo565(value);
    else if (key == "secondary") styles[screen].secondary = htmlTo565(value);
    else if (key == "accent") styles[screen].accent = htmlTo565(value);
    else if (key == "background") styles[screen].background = htmlTo565(value);
    else { Serial.println("ERR|SET_KEY"); return; }
    redrawScreenNow(screen);
    Serial.println("OK|SET|" + String(screen) + "|" + key);
  } else if (line.startsWith("MODE|")) {
    int screen = fieldAt(line, 1).toInt();
    String mode = fieldAt(line, 2);
    if (screen >= 0 && screen < 5) {
      styles[screen].gifMode = mode == "GIF";
      if (!styles[screen].gifMode) redrawScreenNow(screen);
    }
    Serial.println("OK|MODE");
  } else if (line.startsWith("BRIGHTNESS|")) {
    brightnessPercent = fieldAt(line, 1).toInt(); applyBrightness(); Serial.println("OK|BRIGHTNESS");
  } else if (line.startsWith("TIME_SYNC|")) {
    timeval now = {(time_t)fieldAt(line, 1).toInt(), 0};
    timezoneOffsetSeconds = fieldAt(line, 2).toInt() * 60L;
    settimeofday(&now, nullptr); drawClock(); Serial.println("OK|TIME");
  } else if (line == "SAVE") {
    saveSettings(); Serial.println("OK|SAVED");
  } else if (line.startsWith("GIF_BEGIN|")) {
    incomingScreen = fieldAt(line, 1).toInt();
    incomingRemaining = (size_t)fieldAt(line, 2).toInt();
    if (incomingScreen < 0 || incomingScreen > 4 || incomingRemaining == 0) { Serial.println("ERR|GIF_HEADER"); return; }
    incomingFile = LittleFS.open(gifPath(incomingScreen), "w");
    if (!incomingFile) { incomingRemaining = 0; Serial.println("ERR|GIF_FILE"); return; }
    lastGifByteAt = millis();
    Serial.println("READY_BINARY");
  } else if (line.startsWith("GIF_PLAY|")) {
    int screen = fieldAt(line, 1).toInt();
    Serial.println(startGif(screen) ? "OK|GIF_PLAY" : "ERR|GIF_MISSING");
  } else if (line.startsWith("GIF_STOP|")) {
    int screen = fieldAt(line, 1).toInt();
    if (activeGifScreen == screen) { gif.close(); activeGifScreen = -1; }
    if (screen >= 0 && screen < 5) styles[screen].gifMode = false;
    redrawScreenNow(screen); Serial.println("OK|GIF_STOP");
  } else {
    Serial.println("ERR|UNKNOWN|" + line);
  }
}

static void serviceUsb() {
  if (incomingRemaining > 0) {
    // A failed PC upload must never trap the command parser permanently.
    if (millis() - lastGifByteAt > 5000) {
      abortGifUpload("ERR|GIF_TIMEOUT");
      return;
    }
    uint8_t buffer[1024];
    int available = Serial.available();
    if (available <= 0) return;
    size_t count = min((size_t)available, min((size_t)sizeof(buffer), incomingRemaining));
    size_t read = Serial.readBytes(buffer, count);
    if (incomingFile.write(buffer, read) != read) {
      abortGifUpload("ERR|GIF_WRITE");
      return;
    }
    incomingRemaining -= read;
    lastGifByteAt = millis();
    if (incomingRemaining == 0) {
      incomingFile.close();
      File storedFile = LittleFS.open(gifPath(incomingScreen), "r");
      size_t storedSize = storedFile ? storedFile.size() : 0;
      if (storedFile) storedFile.close();
      Serial.println("OK|GIF_STORED|" + String(incomingScreen) + "|" + String(storedSize));
      incomingScreen = -1;
    }
    return;
  }
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') {
      commandLine.trim();
      if (commandLine.length()) handleCommand(commandLine);
      commandLine = "";
    } else if (c != '\r' && commandLine.length() < 512) commandLine += c;
  }
}

void setup() {
  Serial.begin(921600);
  if (PIN_BL >= 0) pinMode(PIN_BL, OUTPUT);
  for (int i = 0; i < 5; i++) { pinMode(DISPLAY_CS[i], OUTPUT); digitalWrite(DISPLAY_CS[i], HIGH); }
  pinMode(PIN_RST, OUTPUT); digitalWrite(PIN_RST, LOW); delay(30); digitalWrite(PIN_RST, HIGH); delay(120);
  displaySPI.begin(PIN_SCLK, -1, PIN_MOSI, -1);
  // Bring the shared-bus screens up exactly like the working diagnostic:
  // one selected screen at a time, all peers explicitly deselected, at 8 MHz.
  for (int i = 0; i < 5; i++) {
    for (int j = 0; j < 5; j++) digitalWrite(DISPLAY_CS[j], HIGH);
    screens[i]->begin(DISPLAY_SPI_HZ);
    screens[i]->setRotation(0);
    screens[i]->fillScreen(GC9A01A_BLACK);
    delay(120);
  }
  LittleFS.begin(true);
  gif.begin(GIF_PALETTE_RGB565_LE);
  loadSettings(); applyBrightness();
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent(reportWiFiEvent);
  loadWifiCredentials();
  if (wifiSsid.length()) beginWifiConnection();
  drawClock();
  Serial.println("AURORA_READY|2|5|GC9A01");
  reportWifiStatus();
}

void loop() {
  serviceUsb();
  serviceWifi();
  serviceWeather();
  if (activeGifScreen >= 0) {
    int delayMs = 0;
    if (!gif.playFrame(true, &delayMs)) { gif.reset(); }
  }
  // This station has no seconds display. Avoid a full five-screen clear and
  // redraw every second; redraw only when the displayed minute changes.
  if (currentMinuteKey() != lastRenderedMinuteKey) drawClock();
  delay(1);
}
