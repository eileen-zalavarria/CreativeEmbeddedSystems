/* This program uses Open Meteo API, an opensource weather API, with an ESP32 to control a servo horn
 * that points to one of four icons on an ESP32 3d printed stand: a sun, cloud, rain drop or snowflake. These show
 * the weather outside. */

#include "TFT_eSPI.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>

const char* ssid = "Barnard Guest";
const char* password = "";

TFT_eSPI tft = TFT_eSPI();
Servo myservo;

// API urls along w/ Parameters used
const char* url =
  "https://api.open-meteo.com/v1/forecast?latitude=40.7143&longitude=-74.006"
  "&hourly=direct_normal_irradiance_instant,precipitation_probability,thunderstorm_probability,"
  "ice_pellets_probability,snowfall_probability"
  "&models=ncep_gfs_seamless"
  "&current=temperature_2m,is_day,rain,showers,snowfall,cloud_cover,weather_code"
  "&minutely_15=visibility,sunshine_duration,direct_normal_irradiance_instant"
  "&temperature_unit=fahrenheit"
  "&timezone=America%2FNew_York"
  "&forecast_days=1";

// Servo angle for each icon on the stand.
const int SUN_ANGLE   = 80;
const int CLOUD_ANGLE = 65;
const int RAIN_ANGLE  = 45;
const int SNOW_ANGLE  = 30;

// Claude: Thresholds for display
const float COLD_TEMP = 36.0;     // at or below this (F), show snow chance
const float CLOUDY_COVER = 62.5;  // above this (%), show thunderstorm chance

// Claude: Cute colors (RGB565)
#define SKY_DAY    0x5D1C   // soft blue
#define SKY_NIGHT  0x10A6   // deep navy
#define SUN_YELLOW 0xFEA0
#define MOON_CREAM 0xFFDA
#define CHEEK_PINK 0xFB56
#define RAIN_BLUE  0x4D7F
#define SNOW_WHITE 0xDFFF
#define STORM_PURP 0xA41F
#define CARD_DARK  0x18E3

// Function declarations
int setCodeToAngle(int code, float cloudCover);
int findTimeIndex(JsonArray times, const char* now, int matchLength);
void drawDisplay(float temp, bool isDay, bool raining, float rainProb, float snowProb, float thunderstormProb, float cloudCover);
void drawSun(int x, int y, int r);
void drawMoon(int x, int y, int r, uint16_t bg);
void drawFace(int x, int y, int r);
void drawStatLine(int y, uint16_t dotColor, const char* label, float value, uint16_t bg);
void fetchWeather();


// Demo Mode to display in class
// Left button: turn demo mode on/off
// Right button: move through fake weather
#define BTN_LEFT  0
#define BTN_RIGHT 35

struct FakeWeather {
  const char* name;
  int weatherCode;
  float temp;
  float cloudCover;
  bool isDay;
  bool raining;
  float rainProb;
  float snowProb;
  float thunderstormProb;
};

FakeWeather scenarios[] = {
  {"sunny",            0,   72,   10,    true,  false,   5,   0,   0},
  {"partly cloudy",    2,   60,   50,    true,  false,  20,   0,   0},
  {"stormy clouds",    3,   68,   90,    true,  false,  45,   0,  35},
  {"rain",            63,   50,  100,    true,  true,   90,   0,  20},
  {"freezing rain",   66,   31,  100,    true,  true,   80,  40,   0},
  {"snowy night",     73,   28,  100,    false, false,  10,  85,   0},
  {"clear night",      0,   45,    5,    false, false,   0,   0,   0},
};
const int NUM_SCENARIOS = sizeof(scenarios) / sizeof(scenarios[0]);

bool demoMode = false;
int scenarioIndex = 0;
unsigned long lastFetch = 0;
const unsigned long FETCH_INTERVAL = 15UL * 60UL * 1000UL;  // 15 minutes

void showScenario(int i) {
  FakeWeather w = scenarios[i];
  Serial.printf("DEMO: %s\n", w.name);
  myservo.write(setCodeToAngle(w.weatherCode, w.cloudCover));
  drawDisplay(w.temp, w.isDay, w.raining, w.rainProb, w.snowProb, w.thunderstormProb, w.cloudCover);

  // small label for demo
  tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE);
  tft.setTextDatum(BR_DATUM);
  tft.drawString(w.name, tft.width() - 4, tft.height() - 4);
  tft.setTextDatum(TL_DATUM);
}

bool pressed(int pin) {
  if (digitalRead(pin) == LOW) {
    delay(30);                                
    if (digitalRead(pin) == LOW) {
      while (digitalRead(pin) == LOW) delay(5); 
      return true;
    }
  }
  return false;
}


void setup() {
  Serial.begin(115200);

  myservo.setPeriodHertz(50);
  myservo.attach(26);        // pin 26
  myservo.write(CLOUD_ANGLE);

  tft.init();              
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  tft.setCursor(0, 0);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextSize(2);
  tft.println("Connecting to WiFi...");

  // Connecting to Wifi
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    Serial.println("Connecting to WiFi...");
  }

  Serial.print("Connected to WiFi. ");
  Serial.println(WiFi.localIP());
  tft.println("Connected!");

  pinMode(BTN_LEFT, INPUT_PULLUP);
  pinMode(BTN_RIGHT, INPUT);

  fetchWeather();
  lastFetch = millis();
}


void loop() {
  if (pressed(BTN_LEFT)) {
    demoMode = !demoMode;
    if (demoMode) {
      scenarioIndex = 0;
      showScenario(scenarioIndex);
    } else {
      fetchWeather();         
      lastFetch = millis();
    }
  }

  if (demoMode && pressed(BTN_RIGHT)) {
    scenarioIndex = (scenarioIndex + 1) % NUM_SCENARIOS;
    showScenario(scenarioIndex);
  }

  // real weather every 15 minutes, without blocking buttons
  if (!demoMode && millis() - lastFetch >= FETCH_INTERVAL) {
    fetchWeather();
    lastFetch = millis();
  }
}


void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi not connected, retrying...");
    WiFi.reconnect();
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, url);
  int httpResponseCode = http.GET();

  if (httpResponseCode == HTTP_CODE_OK) {
    JsonDocument responseJSON;
    // Only call getString() once. A second call comes back empty.
    DeserializationError err = deserializeJson(responseJSON, http.getString());

    if (!err) {
      
      int weatherCode  = responseJSON["current"]["weather_code"];
      float temp       = responseJSON["current"]["temperature_2m"];
      float cloudCover = responseJSON["current"]["cloud_cover"];
      bool isDay       = responseJSON["current"]["is_day"] == 1;
      float rainNow    = responseJSON["current"]["rain"];
      float showersNow = responseJSON["current"]["showers"];
      const char* now  = responseJSON["current"]["time"];   

      // "hourly" and "minutely_15" values are arrays, one entry per slot,
      // this finds the slot that matches right now
      int h = findTimeIndex(responseJSON["hourly"]["time"].as<JsonArray>(), now, 13);       
      int m = findTimeIndex(responseJSON["minutely_15"]["time"].as<JsonArray>(), now, 16); 

      // "| -1" means: if the value is missing or null, use -1 instead
      float sunlight         = responseJSON["minutely_15"]["direct_normal_irradiance_instant"][m] | -1.0;
      float rainProb         = responseJSON["hourly"]["precipitation_probability"][h] | -1.0;
      float snowProb         = responseJSON["hourly"]["snowfall_probability"][h] | -1.0;
      float iceProb          = responseJSON["hourly"]["ice_pellets_probability"][h] | -1.0;
      float thunderstormProb = responseJSON["hourly"]["thunderstorm_probability"][h] | -1.0;

      bool raining = (rainNow > 0 || showersNow > 0);

      Serial.printf("Time %s | code %d | %.1fF | cloud %.0f%% | day %d | sun %.0f\n",
                    now, weatherCode, temp, cloudCover, isDay, sunlight);
      Serial.printf("rain %.0f%% | snow %.0f%% | ice %.0f%% | storm %.0f%%\n",
                    rainProb, snowProb, iceProb, thunderstormProb);

      int angle = setCodeToAngle(weatherCode, cloudCover);
      myservo.write(angle);

      drawDisplay(temp, isDay, raining, rainProb, snowProb, thunderstormProb, cloudCover);
    }
    else {
      Serial.print("JSON error: ");
      Serial.println(err.c_str());
    }
  } else {
    Serial.printf("HTTP error: %d\n", httpResponseCode);
  }

  http.end();
}


// Claude: Finds which array slot matches the current time.
// Compares only the first matchLength characters of the time strings.
int findTimeIndex(JsonArray times, const char* now, int matchLength) {
  if (now == nullptr) return 0;
  for (int i = 0; i < (int)times.size(); i++) {
    const char* t = times[i];
    if (t != nullptr && strncmp(t, now, matchLength) == 0) return i;
  }
  return 0;
}


// Open-Meteo uses these WMO codes:
// 0-3 clear to overcast, 45/48 fog, 51-57 drizzle, 61-67 rain, 71-77 snow,
// 80-82 rain showers, 85-86 snow showers, 95-99 thunderstorm
int setCodeToAngle(int code, float cloudCover) {
  // no precipitation: use cloud cover to decide sunny / partly / cloudy
  if (code <= 3) {
    if (cloudCover <= 37.5) return SUN_ANGLE;                  // sunny
    if (cloudCover <= 62.5) return (SUN_ANGLE + CLOUD_ANGLE) / 2;  // partly: between sun and cloud
    return CLOUD_ANGLE;                                        // cloudy
  }
  // fog
  if (code == 45 || code == 48) return CLOUD_ANGLE;

  // freezing drizzle / freezing rain: between rain and snow
  if (code == 56 || code == 57 || code == 66 || code == 67) return (RAIN_ANGLE + SNOW_ANGLE) / 2;

  // drizzle, rain, rain showers, thunderstorms
  if ((code >= 51 && code <= 65) || (code >= 80 && code <= 82) || code == 95) return RAIN_ANGLE;

  // thunderstorm with hail
  if (code == 96 || code == 99) return (RAIN_ANGLE + SNOW_ANGLE) / 2;

  // snow, snow grains, snow showers
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return SNOW_ANGLE;

  return CLOUD_ANGLE;  // if there's something unexpected, point at the cloud
}


// ---------- Display ----------
// Cladue: 

void drawDisplay(float temp, bool isDay, bool raining, float rainProb, float snowProb, float thunderstormProb, float cloudCover) {
  int W = tft.width();
  int H = tft.height();
  uint16_t bg = isDay ? SKY_DAY : SKY_NIGHT;

  tft.fillScreen(bg);

  // Sun or moon with a little face, top right
  int iconR = 22;
  int iconX = W - iconR - 14;
  int iconY = iconR + 14;
  if (isDay) drawSun(iconX, iconY, iconR);
  else       drawMoon(iconX, iconY, iconR, bg);

  // Day / night label under the icon
  tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE, bg);
  tft.setTextDatum(TC_DATUM);
  tft.drawString(isDay ? "good day!" : "good night", iconX, iconY + iconR + 14);
  tft.setTextDatum(TL_DATUM);

  // Big temperature, top left
  tft.setTextSize(4);
  tft.setTextColor(TFT_WHITE, bg);
  tft.setCursor(12, 12);
  tft.print((int)round(temp));
  int degX = tft.getCursorX() + 5;
  tft.drawCircle(degX, 16, 4, TFT_WHITE);   // degree symbol
  tft.drawCircle(degX, 16, 3, TFT_WHITE);
  tft.setCursor(degX + 8, 12);
  tft.print("F");

  // Card for the extra stats
  int cardY = 56;
  tft.fillRoundRect(8, cardY, W - 16 - (iconR * 2 + 30), H - cardY - 8, 10, CARD_DARK);

  int lineY = cardY + 8;
  int lineGap = 22;

  // Rain: probability if it's not raining, a note if it is
  if (raining) {
    tft.fillCircle(22, lineY + 7, 5, RAIN_BLUE);
    tft.setTextSize(2);
    tft.setTextColor(RAIN_BLUE, CARD_DARK);
    tft.setCursor(34, lineY);
    tft.print("raining!");
  } else {
    drawStatLine(lineY, RAIN_BLUE, "rain", rainProb, CARD_DARK);
  }
  lineY += lineGap;

  // Snow: only when it's cold
  if (temp <= COLD_TEMP) {
    drawStatLine(lineY, SNOW_WHITE, "snow", snowProb, CARD_DARK);
    lineY += lineGap;
  }

  // Thunderstorm: only when it's cloudy
  if (cloudCover > CLOUDY_COVER && lineY < H - 20) {
    drawStatLine(lineY, STORM_PURP, "storm", thunderstormProb, CARD_DARK);
  }
}

void drawStatLine(int y, uint16_t dotColor, const char* label, float value, uint16_t bg) {
  tft.fillCircle(22, y + 7, 5, dotColor);
  tft.setTextSize(2);
  tft.setTextColor(TFT_WHITE, bg);
  tft.setCursor(34, y);
  tft.print(label);
  tft.print(" ");
  tft.setTextColor(dotColor, bg);
  if (value < 0) tft.print("--");          // API didn't send a value
  else {
    tft.print((int)round(value));
    tft.print("%");
  }
}

void drawSun(int x, int y, int r) {
  // rays
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4;
    int x1 = x + cos(a) * (r + 4);
    int y1 = y + sin(a) * (r + 4);
    int x2 = x + cos(a) * (r + 10);
    int y2 = y + sin(a) * (r + 10);
    tft.drawLine(x1, y1, x2, y2, SUN_YELLOW);
    tft.drawLine(x1 + 1, y1, x2 + 1, y2, SUN_YELLOW);
  }
  tft.fillCircle(x, y, r, SUN_YELLOW);
  drawFace(x, y, r);
}

void drawMoon(int x, int y, int r, uint16_t bg) {
  tft.fillCircle(x, y, r, MOON_CREAM);
  tft.fillCircle(x + r / 2 + 2, y - r / 3, r - 3, bg);   // bite out of it for a crescent
  // sleepy eyes and a small smile on the lit side
  tft.drawLine(x - r / 2 - 4, y - 2, x - r / 2, y - 2, TFT_BLACK);
  tft.drawLine(x - r / 4 - 2, y + 1, x - r / 4 + 2, y + 1, TFT_BLACK);
  tft.fillCircle(x - r / 2 - 2, y + 6, 2, CHEEK_PINK);
  // a couple of stars
  tft.fillCircle(x - r - 10, y - r, 1, TFT_WHITE);
  tft.fillCircle(x + r, y + r - 2, 1, TFT_WHITE);
  tft.fillCircle(x - r - 4, y + r + 2, 1, TFT_WHITE);
}

void drawFace(int x, int y, int r) {
  // eyes
  tft.fillCircle(x - r / 3, y - r / 5, 2, TFT_BLACK);
  tft.fillCircle(x + r / 3, y - r / 5, 2, TFT_BLACK);
  // cheeks
  tft.fillCircle(x - r / 2 - 1, y + r / 5, 3, CHEEK_PINK);
  tft.fillCircle(x + r / 2 + 1, y + r / 5, 3, CHEEK_PINK);
  // smile (bottom half of a small circle)
  tft.drawCircleHelper(x, y + 1, r / 3, 0x4 | 0x8, TFT_BLACK);
}
