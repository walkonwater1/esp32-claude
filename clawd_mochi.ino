/*
 * ╔══════════════════════════════════════════════════════════════╗
 *   CLAWD MOCHI — ESP32-C3 Super Mini + ST7789 1.54" 240×240
 *
 *   Wiring:
 *     SDA → GPIO 10  (hardware SPI MOSI)
 *     SCL → GPIO 8   (hardware SPI SCK)
 *     RST → GPIO 2
 *     DC  → GPIO 1
 *     CS  → GPIO 4
 *     BL  → GPIO 3
 *     VCC → 3V3
 *     GND → GND
 *
 *   WiFi: "ClaWD-Mochi"  pw: clawd1234  → http://192.168.4.1
 * ╚══════════════════════════════════════════════════════════════╝
 */

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <math.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>

// ── Pins ──────────────────────────────────────────────────────
#define TFT_CS  4
#define TFT_DC  1
#define TFT_RST 2
#define TFT_BLK 3

Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_RST);

// ── WiFi ──────────────────────────────────────────────────────
const char* AP_SSID = "ClaWD-Mochi";
const char* SETUP_AP_SSID = "Clawd-Mochi-Setup";
const unsigned long CONNECT_TIMEOUT_MS = 15000;
const int WIFI_TX_POWER_DBM = 11;
WebServer server(80);
Preferences preferences;

String cfgSSID;
String cfgPass;
bool inSetupMode = false;
bool rebootPending = false;
bool clearWifiPending = false;
unsigned long pendingRestartAt = 0;

#define MAX_SCAN_RESULTS 20
String scanSSID[MAX_SCAN_RESULTS];
int    scanRSSI[MAX_SCAN_RESULTS];
uint8_t scanCount = 0;

// ── Display ───────────────────────────────────────────────────
#define DISP_W 240
#define DISP_H 240

// ── Eye constants (shared by both eye views) ──────────────────
#define EYE_W   30
#define EYE_H   60
#define EYE_GAP 120
#define EYE_OX  0     // horizontal offset
#define EYE_OY  40    // vertical offset upward (subtracted from centre)

// ── Colours ───────────────────────────────────────────────────
uint16_t C_ORANGE, C_DARKBG, C_MUTED, C_GREEN, C_YELLOW, C_CYAN;
#define C_WHITE ST77XX_WHITE
#define C_BLACK ST77XX_BLACK

// ── State ─────────────────────────────────────────────────────
#define VIEW_EYES_NORMAL 0
#define VIEW_EYES_SQUISH 1
#define VIEW_CODE        2
#define VIEW_DRAW        3
#define VIEW_WEATHER     4

#define AI_MODE_NONE          0
#define AI_MODE_SESSION_START 1
#define AI_MODE_THINKING      2
#define AI_MODE_WAIT_AUTH     3
#define AI_MODE_EXECUTING     4
#define AI_MODE_DONE          5

uint8_t  currentView  = VIEW_EYES_NORMAL;
bool     busy         = false;
bool     backlightOn  = true;
uint8_t  animSpeed    = 1;   // 1=slow(default) 2=normal 3=fast
uint8_t  aiMode       = AI_MODE_NONE;
uint8_t  aiFrameIndex = 0;
unsigned long aiLastFrameAt = 0;
unsigned long aiLastStateAt = 0;
unsigned long lastUserActivityAt = 0;

const unsigned long AI_MODE_IDLE_TIMEOUT_MS = 10UL * 60UL * 1000UL;
const unsigned long SCREEN_IDLE_TIMEOUT_MS = 60UL * 60UL * 1000UL;

uint16_t animBgColor  = 0;   // background for eye/logo animations
uint16_t drawBgColor  = 0;   // background for canvas

void drawWeatherAiStatus();  // forward declaration

// ── Weather ───────────────────────────────────────────────────
// 默认坐标：上海。可通过 /weather/city?lat=..&lon=..&name=.. 修改并持久化。
float  weatherLat  = 31.2304f;
float  weatherLon  = 121.4737f;
String weatherCity = "Shanghai";
const unsigned long WEATHER_REFRESH_MS = 15UL * 60UL * 1000UL;
const unsigned long WEATHER_RETRY_MS   = 60UL * 1000UL;

struct WeatherData {
  bool   valid      = false;
  float  temperature = NAN;
  float  windspeed   = NAN;
  int    weatherCode = -1;
  String updatedAt   = "--";
  String error       = "";
};
WeatherData weather;
unsigned long lastWeatherFetchAt = 0;
bool          weatherFetching      = false;
bool          weatherRefreshPending = false;
// Claude 事件到来时是否自动切回表情视图（false = 天气视图不被 Claude 事件打断）
bool          autoClaudeView     = true;

// 由外部（如 RK3588）推送的两行系统状态
String sysLine1 = "RK3588 --";
String sysLine2 = "no data";

// ── Terminal ──────────────────────────────────────────────────
#define TERM_COLS      15
#define TERM_ROWS       8
#define TERM_CHAR_W    12
#define TERM_CHAR_H    20
#define TERM_PAD_X      8
#define TERM_PAD_Y     18

bool    termMode    = false;
String  termLines[TERM_ROWS];
uint8_t termRow     = 0;
uint8_t termCol     = 0;

// ── Logo data ─────────────────────────────────────────────────
#define LOGO_CX 120
#define LOGO_CY 105

#define LOGO_TRI_COUNT 162
static const int16_t LOGO_TRIS[][6] PROGMEM = {
  {120,105,65,134,100,114},{120,105,100,114,101,113},{120,105,101,113,100,112},
  {120,105,100,112,99,112},{120,105,99,112,93,111},{120,105,93,111,73,111},
  {120,105,73,111,55,110},{120,105,55,110,38,109},{120,105,38,109,34,108},
  {120,105,34,108,30,103},{120,105,30,103,30,100},{120,105,30,100,34,98},
  {120,105,34,98,39,98},{120,105,39,98,50,99},{120,105,50,99,67,100},
  {120,105,67,100,80,101},{120,105,80,101,98,103},{120,105,98,103,101,103},
  {120,105,101,103,101,102},{120,105,101,102,100,101},{120,105,100,101,100,100},
  {120,105,100,100,82,88},{120,105,82,88,63,76},{120,105,63,76,53,69},
  {120,105,53,69,48,65},{120,105,48,65,45,61},{120,105,45,61,44,54},
  {120,105,44,54,49,49},{120,105,49,49,55,49},{120,105,55,49,57,49},
  {120,105,57,49,64,55},{120,105,64,55,78,66},{120,105,78,66,96,79},
  {120,105,96,79,99,81},{120,105,99,81,100,81},{120,105,100,81,100,80},
  {120,105,100,80,99,78},{120,105,99,78,89,60},{120,105,89,60,78,41},
  {120,105,78,41,73,34},{120,105,73,34,72,29},{120,105,72,29,72,28},
  {120,105,72,28,72,27},{120,105,72,27,71,26},{120,105,71,26,71,25},
  {120,105,71,25,71,24},{120,105,71,24,77,16},{120,105,77,16,80,15},
  {120,105,80,15,87,16},{120,105,87,16,91,19},{120,105,91,19,95,29},
  {120,105,95,29,103,46},{120,105,103,46,114,68},{120,105,114,68,118,75},
  {120,105,118,75,119,81},{120,105,119,81,120,83},{120,105,120,83,121,83},
  {120,105,121,83,121,82},{120,105,121,82,122,69},{120,105,122,69,124,54},
  {120,105,124,54,126,34},{120,105,126,34,126,28},{120,105,126,28,129,21},
  {120,105,129,21,135,18},{120,105,135,18,139,20},{120,105,139,20,143,25},
  {120,105,143,25,142,28},{120,105,142,28,140,42},{120,105,140,42,136,64},
  {120,105,136,64,133,78},{120,105,133,78,135,78},{120,105,135,78,136,76},
  {120,105,136,76,144,67},{120,105,144,67,156,51},{120,105,156,51,162,45},
  {120,105,162,45,168,38},{120,105,168,38,172,35},{120,105,172,35,180,35},
  {120,105,180,35,185,43},{120,105,185,43,183,52},{120,105,183,52,175,62},
  {120,105,175,62,168,71},{120,105,168,71,159,83},{120,105,159,83,153,94},
  {120,105,153,94,154,94},{120,105,154,94,155,94},{120,105,155,94,176,90},
  {120,105,176,90,188,88},{120,105,188,88,201,85},{120,105,201,85,208,88},
  {120,105,208,88,208,91},{120,105,208,91,206,97},{120,105,206,97,191,101},
  {120,105,191,101,174,104},{120,105,174,104,148,110},{120,105,148,110,148,111},
  {120,105,148,111,148,111},{120,105,148,111,160,112},{120,105,160,112,165,112},
  {120,105,165,112,177,112},{120,105,177,112,200,114},{120,105,200,114,205,118},
  {120,105,205,118,209,123},{120,105,209,123,208,126},{120,105,208,126,199,131},
  {120,105,199,131,187,128},{120,105,187,128,159,121},{120,105,159,121,149,119},
  {120,105,149,119,147,119},{120,105,147,119,147,120},{120,105,147,120,156,128},
  {120,105,156,128,170,141},{120,105,170,141,189,158},{120,105,189,158,190,163},
  {120,105,190,163,188,166},{120,105,188,166,185,166},{120,105,185,166,169,153},
  {120,105,169,153,162,148},{120,105,162,148,148,136},{120,105,148,136,147,136},
  {120,105,147,136,147,137},{120,105,147,137,150,142},{120,105,150,142,168,168},
  {120,105,168,168,169,176},{120,105,169,176,168,179},{120,105,168,179,163,180},
  {120,105,163,180,158,179},{120,105,158,179,148,165},{120,105,148,165,137,149},
  {120,105,137,149,129,134},{120,105,129,134,128,135},{120,105,128,135,123,189},
  {120,105,123,189,120,192},{120,105,120,192,115,194},{120,105,115,194,110,191},
  {120,105,110,191,108,185},{120,105,108,185,110,174},{120,105,110,174,113,160},
  {120,105,113,160,116,148},{120,105,116,148,118,134},{120,105,118,134,119,129},
  {120,105,119,129,119,129},{120,105,119,129,118,129},{120,105,118,129,107,144},
  {120,105,107,144,91,166},{120,105,91,166,78,180},{120,105,78,180,75,181},
  {120,105,75,181,70,178},{120,105,70,178,70,173},{120,105,70,173,73,169},
  {120,105,73,169,91,146},{120,105,91,146,102,132},{120,105,102,132,109,124},
  {120,105,109,124,109,123},{120,105,109,123,108,123},{120,105,108,123,61,153},
  {120,105,61,153,52,155},{120,105,52,155,49,151},{120,105,49,151,49,146},
  {120,105,49,146,51,144},{120,105,51,144,65,134},{120,105,65,134,65,134},
};

#define LOGO_SEG_COUNT 162
static const int16_t LOGO_SEGS[][4] PROGMEM = {
  {65,134,100,114},{100,114,101,113},{101,113,100,112},{100,112,99,112},
  {99,112,93,111},{93,111,73,111},{73,111,55,110},{55,110,38,109},
  {38,109,34,108},{34,108,30,103},{30,103,30,100},{30,100,34,98},
  {34,98,39,98},{39,98,50,99},{50,99,67,100},{67,100,80,101},
  {80,101,98,103},{98,103,101,103},{101,103,101,102},{101,102,100,101},
  {100,101,100,100},{100,100,82,88},{82,88,63,76},{63,76,53,69},
  {53,69,48,65},{48,65,45,61},{45,61,44,54},{44,54,49,49},
  {49,49,55,49},{55,49,57,49},{57,49,64,55},{64,55,78,66},
  {78,66,96,79},{96,79,99,81},{99,81,100,81},{100,81,100,80},
  {100,80,99,78},{99,78,89,60},{89,60,78,41},{78,41,73,34},
  {73,34,72,29},{72,29,72,28},{72,28,72,27},{72,27,71,26},
  {71,26,71,25},{71,25,71,24},{71,24,77,16},{77,16,80,15},
  {80,15,87,16},{87,16,91,19},{91,19,95,29},{95,29,103,46},
  {103,46,114,68},{114,68,118,75},{118,75,119,81},{119,81,120,83},
  {120,83,121,83},{121,83,121,82},{121,82,122,69},{122,69,124,54},
  {124,54,126,34},{126,34,126,28},{126,28,129,21},{129,21,135,18},
  {135,18,139,20},{139,20,143,25},{143,25,142,28},{142,28,140,42},
  {140,42,136,64},{136,64,133,78},{133,78,135,78},{135,78,136,76},
  {136,76,144,67},{144,67,156,51},{156,51,162,45},{162,45,168,38},
  {168,38,172,35},{172,35,180,35},{180,35,185,43},{185,43,183,52},
  {183,52,175,62},{175,62,168,71},{168,71,159,83},{159,83,153,94},
  {153,94,154,94},{154,94,155,94},{155,94,176,90},{176,90,188,88},
  {188,88,201,85},{201,85,208,88},{208,88,208,91},{208,91,206,97},
  {206,97,191,101},{191,101,174,104},{174,104,148,110},{148,110,148,111},
  {148,111,148,111},{148,111,160,112},{160,112,165,112},{165,112,177,112},
  {177,112,200,114},{200,114,205,118},{205,118,209,123},{209,123,208,126},
  {208,126,199,131},{199,131,187,128},{187,128,159,121},{159,121,149,119},
  {149,119,147,119},{147,119,147,120},{147,120,156,128},{156,128,170,141},
  {170,141,189,158},{189,158,190,163},{190,163,188,166},{188,166,185,166},
  {185,166,169,153},{169,153,162,148},{162,148,148,136},{148,136,147,136},
  {147,136,147,137},{147,137,150,142},{150,142,168,168},{168,168,169,176},
  {169,176,168,179},{168,179,163,180},{163,180,158,179},{158,179,148,165},
  {148,165,137,149},{137,149,129,134},{129,134,128,135},{128,135,123,189},
  {123,189,120,192},{120,192,115,194},{115,194,110,191},{110,191,108,185},
  {108,185,110,174},{110,174,113,160},{113,160,116,148},{116,148,118,134},
  {118,134,119,129},{119,129,119,129},{119,129,118,129},{118,129,107,144},
  {107,144,91,166},{91,166,78,180},{78,180,75,181},{75,181,70,178},
  {70,178,70,173},{70,173,73,169},{73,169,91,146},{91,146,102,132},
  {102,132,109,124},{109,124,109,123},{109,123,108,123},{108,123,61,153},
  {61,153,52,155},{52,155,49,151},{49,151,49,146},{49,146,51,144},
  {51,144,65,134},{65,134,65,134},
};

// ═════════════════════════════════════════════════════════════
//  HELPERS
// ═════════════════════════════════════════════════════════════

int speedMs(int ms) {
  if (animSpeed == 3) return ms / 2;
  if (animSpeed == 1) return ms * 2;
  return ms;
}

uint16_t hexToRgb565(String color) {
  color.trim();
  color.toLowerCase();
  color.replace("#", "");

  if (color == "black")   return C_BLACK;
  if (color == "white")   return C_WHITE;
  if (color == "red")     return tft.color565(255, 0, 0);
  if (color == "green")   return tft.color565(0, 255, 0);
  if (color == "blue")    return tft.color565(0, 0, 255);
  if (color == "yellow")  return tft.color565(255, 255, 0);
  if (color == "orange")  return tft.color565(255, 165, 0);
  if (color == "purple")  return tft.color565(128, 0, 128);
  if (color == "pink")    return tft.color565(255, 105, 180);
  if (color == "cyan")    return tft.color565(0, 255, 255);
  if (color == "teal")    return tft.color565(0, 128, 128);
  if (color == "navy")    return tft.color565(0, 0, 128);
  if (color == "gray" || color == "grey") return tft.color565(128, 128, 128);

  if (color.length() != 6) return C_WHITE;
  long v = strtol(color.c_str(), nullptr, 16);
  return tft.color565((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

String normalizeCommandId(String cmd) {
  cmd.trim();
  cmd.toLowerCase();

  if (cmd == "ai-session-start" || cmd == "session-start") return "ai_session_start";
  if (cmd == "ai-thinking" || cmd == "thinking") return "ai_thinking";
  if (cmd == "ai-wait-auth" || cmd == "wait-auth") return "ai_wait_auth";
  if (cmd == "ai-executing" || cmd == "executing") return "ai_executing";
  if (cmd == "ai-done" || cmd == "done") return "ai_done";

  return cmd;
}

bool loadConfig() {
  preferences.begin("clawd", true);
  cfgSSID = preferences.getString("ssid", "");
  cfgPass = preferences.getString("pass", "");
  preferences.end();
  return cfgSSID.length() > 0;
}

void saveConfig(const String& ssid, const String& pass) {
  preferences.begin("clawd", false);
  preferences.putString("ssid", ssid);
  preferences.putString("pass", pass);
  preferences.end();
  cfgSSID = ssid;
  cfgPass = pass;
}

void clearConfig() {
  preferences.begin("clawd", false);
  preferences.clear();
  preferences.end();
  cfgSSID = "";
  cfgPass = "";
}

void scanWiFi() {
  scanCount = 0;
  WiFi.mode(inSetupMode ? WIFI_AP_STA : WIFI_STA);
  esp_wifi_set_max_tx_power(WIFI_TX_POWER_DBM * 4);
  const int n = WiFi.scanNetworks();
  for (int i = 0; i < n && scanCount < MAX_SCAN_RESULTS; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;
    bool dup = false;
    for (uint8_t j = 0; j < scanCount; j++) {
      if (scanSSID[j] == ssid) { dup = true; break; }
    }
    if (dup) continue;
    scanSSID[scanCount] = ssid;
    scanRSSI[scanCount] = WiFi.RSSI(i);
    scanCount++;
  }
  WiFi.scanDelete();
}

bool tryConnectWiFi() {
  if (cfgSSID.length() == 0) return false;

  WiFi.mode(WIFI_STA);
  esp_wifi_set_max_tx_power(WIFI_TX_POWER_DBM * 4);
  WiFi.begin(cfgSSID.c_str(), cfgPass.c_str());
  const unsigned long startAt = millis();
  while (millis() - startAt < CONNECT_TIMEOUT_MS) {
    if (WiFi.status() == WL_CONNECTED) return true;
    delay(250);
  }
  return false;
}

void showSetupScreen() {
  tft.fillScreen(C_DARKBG);
  tft.fillRect(0, 0, DISP_W, 4, C_ORANGE);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(12, 18); tft.print("WiFi Setup");
  tft.setCursor(12, 42); tft.print("Portal");
  tft.setTextSize(1); tft.setTextColor(C_MUTED);
  tft.setCursor(12, 78);  tft.print("1. Connect hotspot");
  tft.setCursor(12, 94);  tft.print("   Clawd-Mochi-Setup");
  tft.setCursor(12, 116); tft.print("2. Open browser:");
  tft.setTextSize(2); tft.setTextColor(C_ORANGE);
  tft.setCursor(12, 132); tft.print("   192.168.4.1");
  tft.setTextSize(1); tft.setTextColor(C_MUTED);
  tft.setCursor(12, 158); tft.print("3. Use Chinese setup page");
}

void showConnectingScreen() {
  tft.fillScreen(C_DARKBG);
  tft.fillRect(0, 0, DISP_W, 4, C_ORANGE);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(12, 28); tft.print("Connecting WiFi");
  tft.setTextColor(C_ORANGE); tft.setTextSize(2);
  tft.setCursor(12, 68); tft.print(cfgSSID);
}

void showConnectedScreen() {
  tft.fillScreen(C_DARKBG);
  tft.fillRect(0, 0, DISP_W, 4, C_ORANGE);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(12, 18); tft.print("WiFi Connected");
  tft.setTextColor(C_ORANGE); tft.setTextSize(3);
  tft.setCursor(12, 56); tft.print(cfgSSID);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(12, 112); tft.print(WiFi.localIP().toString());
}

void setBacklight(bool on) {
  backlightOn = on;
  digitalWrite(TFT_BLK, on ? HIGH : LOW);
}

void noteUserActivity(bool wakeScreen = true) {
  lastUserActivityAt = millis();
  if (wakeScreen && !backlightOn) setBacklight(true);
}

void initColours() {
  // C_ORANGE = tft.color565(170, 72, 28);
  C_ORANGE = tft.color565(218, 17, 0);
  C_DARKBG = tft.color565(10,  12,  16);
  C_MUTED  = tft.color565(90,  88,  86);
  C_GREEN  = tft.color565(80, 220, 130);
  C_YELLOW = tft.color565(255, 210, 50);
  C_CYAN   = tft.color565(90, 225, 240);
  animBgColor = C_ORANGE;
  drawBgColor = C_ORANGE;
}

// ═════════════════════════════════════════════════════════════
//  LOGO
// ═════════════════════════════════════════════════════════════

void drawLogoFilled(uint16_t bg, uint16_t fg) {
  tft.fillScreen(bg);
  for (uint16_t i = 0; i < LOGO_TRI_COUNT; i++) {
    tft.fillTriangle(
      pgm_read_word(&LOGO_TRIS[i][0]), pgm_read_word(&LOGO_TRIS[i][1]),
      pgm_read_word(&LOGO_TRIS[i][2]), pgm_read_word(&LOGO_TRIS[i][3]),
      pgm_read_word(&LOGO_TRIS[i][4]), pgm_read_word(&LOGO_TRIS[i][5]),
      fg);
  }
  tft.setTextColor(fg); tft.setTextSize(2);
  tft.setCursor(LOGO_CX - 54, 210); tft.print("Anthropic");
  tft.setCursor(LOGO_CX - 53, 210); tft.print("Anthropic");
}

// ═════════════════════════════════════════════════════════════
//  VIEWS
// ═════════════════════════════════════════════════════════════

// Eye helpers — shared constants via #define EYE_*
inline int16_t eyeLX(int16_t ox) {
  return (DISP_W - (EYE_W * 2 + EYE_GAP)) / 2 + EYE_OX + ox;
}
inline int16_t eyeRX(int16_t ox) { return eyeLX(ox) + EYE_W + EYE_GAP; }
inline int16_t eyeY()            { return (DISP_H - EYE_H) / 2 - EYE_OY; }
inline int16_t eyeCY()           { return eyeY() + EYE_H / 2; }

void drawNormalEyes(int16_t ox = 0, bool blink = false) {
  tft.fillScreen(animBgColor);
  const int16_t lx = eyeLX(ox), rx = eyeRX(ox), ey = eyeY();
  if (!blink) {
    tft.fillRect(lx, ey, EYE_W, EYE_H, C_BLACK);
    tft.fillRect(rx, ey, EYE_W, EYE_H, C_BLACK);
  } else {
    tft.fillRect(lx, ey + EYE_H / 2 - 3, EYE_W, 6, C_BLACK);
    tft.fillRect(rx, ey + EYE_H / 2 - 3, EYE_W, 6, C_BLACK);
  }
}

void drawChevron(int16_t cx, int16_t cy, int16_t arm, int16_t reach,
                 uint8_t thk, bool rightFacing, uint16_t col) {
  for (int8_t t = -(int8_t)thk; t <= (int8_t)thk; t++) {
    if (rightFacing) {
      tft.drawLine(cx - reach/2, cy - arm + t, cx + reach/2, cy + t,      col);
      tft.drawLine(cx + reach/2, cy + t,       cx - reach/2, cy + arm + t, col);
    } else {
      tft.drawLine(cx + reach/2, cy - arm + t, cx - reach/2, cy + t,      col);
      tft.drawLine(cx - reach/2, cy + t,       cx + reach/2, cy + arm + t, col);
    }
  }
}

void drawSquishEyes(bool closed = false) {
  tft.fillScreen(animBgColor);
  const int16_t lx = eyeLX(0), rx = eyeRX(0), cy = eyeCY();
  const int16_t arm   = EYE_H / 2;
  const int16_t reach = EYE_W / 2;
  const int16_t lcx   = lx + EYE_W / 2;
  const int16_t rcx   = rx + EYE_W / 2;
  if (!closed) {
    drawChevron(lcx, cy, arm, reach, 10, true,  C_BLACK);
    drawChevron(rcx, cy, arm, reach, 10, false, C_BLACK);
  } else {
    tft.fillRect(lx, cy - 5, EYE_W, 10, C_BLACK);
    tft.fillRect(rx, cy - 5, EYE_W, 10, C_BLACK);
  }
}

void fillPixelBlock(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t col) {
  tft.fillRect(x, y, w, h, col);
}

void clearAiEyeAreas() {
  const int16_t lx = eyeLX(0), rx = eyeRX(0), ey = eyeY();
  tft.fillRect(lx - 6, ey - 6, EYE_W + 24, EYE_H + 24, animBgColor);
  tft.fillRect(rx - 6, ey - 6, EYE_W + 24, EYE_H + 24, animBgColor);
}

void drawAiStatusLabel(uint8_t mode) {
  const char* label = "";
  switch (mode) {
    case AI_MODE_SESSION_START: label = "SESSION START"; break;
    case AI_MODE_THINKING:      label = "THINKING"; break;
    case AI_MODE_WAIT_AUTH:     label = "WAIT AUTH"; break;
    case AI_MODE_EXECUTING:     label = "EXECUTING"; break;
    case AI_MODE_DONE:          label = "DONE"; break;
    default:                    label = ""; break;
  }
  tft.fillRect(0, DISP_H - 24, DISP_W, 24, animBgColor);
  tft.setTextColor(C_BLACK);
  tft.setTextSize(2);
  const int16_t x = (DISP_W - (int16_t)strlen(label) * 12) / 2;
  tft.setCursor(x < 0 ? 0 : x, DISP_H - 18);
  tft.print(label);
}

void drawPixelEyeRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  fillPixelBlock(x, y, w, h, C_BLACK);
}

void drawEyeStateSessionStart(uint8_t frame) {
  const int16_t offsets[] = {-16, 16, -16, 16, 0, 0, 0};
  const bool blinks[]     = {false, false, false, false, true, false, true};
  const uint8_t idx = frame % 7;
  drawNormalEyes(offsets[idx], blinks[idx]);
}

void drawEyeStateThinking(uint8_t frame) {
  const int16_t lx = eyeLX(0), rx = eyeRX(0), ey = eyeY();
  const uint8_t idx = frame % 4;

  if (idx == 0) {
    fillPixelBlock(lx, ey + 6, EYE_W, 14, C_BLACK);
    fillPixelBlock(lx + 8, ey + 22, EYE_W - 8, 14, C_BLACK);
    fillPixelBlock(lx + 16, ey + 38, EYE_W - 16, 12, C_BLACK);

    fillPixelBlock(rx + 16, ey + 6, EYE_W - 16, 12, C_BLACK);
    fillPixelBlock(rx + 8, ey + 22, EYE_W - 8, 14, C_BLACK);
    fillPixelBlock(rx, ey + 38, EYE_W, 14, C_BLACK);
  } else if (idx == 1) {
    fillPixelBlock(lx + 6, ey + 6, EYE_W - 6, 12, C_BLACK);
    fillPixelBlock(lx, ey + 22, EYE_W, 14, C_BLACK);
    fillPixelBlock(lx + 10, ey + 40, EYE_W - 10, 10, C_BLACK);

    fillPixelBlock(rx + 10, ey + 6, EYE_W - 10, 10, C_BLACK);
    fillPixelBlock(rx, ey + 22, EYE_W, 14, C_BLACK);
    fillPixelBlock(rx + 6, ey + 40, EYE_W - 6, 12, C_BLACK);
  } else if (idx == 2) {
    fillPixelBlock(lx + 12, ey + 6, EYE_W - 12, 12, C_BLACK);
    fillPixelBlock(lx + 4, ey + 22, EYE_W - 4, 14, C_BLACK);
    fillPixelBlock(lx, ey + 40, EYE_W, 12, C_BLACK);

    fillPixelBlock(rx, ey + 6, EYE_W, 12, C_BLACK);
    fillPixelBlock(rx + 4, ey + 22, EYE_W - 4, 14, C_BLACK);
    fillPixelBlock(rx + 12, ey + 40, EYE_W - 12, 12, C_BLACK);
  } else {
    fillPixelBlock(lx + 8, ey + 8, EYE_W - 8, 10, C_BLACK);
    fillPixelBlock(lx, ey + 24, EYE_W, 14, C_BLACK);
    fillPixelBlock(lx + 12, ey + 42, EYE_W - 12, 10, C_BLACK);

    fillPixelBlock(rx + 12, ey + 8, EYE_W - 12, 10, C_BLACK);
    fillPixelBlock(rx, ey + 24, EYE_W, 14, C_BLACK);
    fillPixelBlock(rx + 8, ey + 42, EYE_W - 8, 10, C_BLACK);
  }
}

void drawEyeStateWaitAuth(uint8_t frame) {
  const int16_t lx = eyeLX(0), rx = eyeRX(0), ey = eyeY();
  const bool expanded = (frame % 2 == 0);
  const int16_t insetX = expanded ? 2 : 5;
  const int16_t insetY = expanded ? 6 : 10;
  const int16_t x1 = lx + insetX;
  const int16_t x2 = lx + EYE_W - insetX;
  const int16_t rx1 = rx + insetX;
  const int16_t rx2 = rx + EYE_W - insetX;
  const int16_t y1 = ey + insetY;
  const int16_t y2 = ey + EYE_H - insetY;

  for (int8_t t = -3; t <= 3; t++) {
    tft.drawLine(x1 + t, y1, x2 + t, y2, C_BLACK);
    tft.drawLine(x2 + t, y1, x1 + t, y2, C_BLACK);
    tft.drawLine(rx1 + t, y1, rx2 + t, y2, C_BLACK);
    tft.drawLine(rx2 + t, y1, rx1 + t, y2, C_BLACK);
  }
}

void drawEyeStateExecuting(uint8_t frame) {
  const int16_t lx = eyeLX(0), rx = eyeRX(0), ey = eyeY();
  const int16_t inset = (frame % 3) * 3;
  const int16_t top = (frame % 2) * 4;
  drawPixelEyeRect(lx + inset, ey + top, EYE_W - inset, EYE_H - top);
  drawPixelEyeRect(rx, ey + top, EYE_W - inset, EYE_H - top);
}

void drawEyeStateDone(uint8_t frame) {
  drawSquishEyes(frame % 2 == 1);
}

void drawAiModeStatic(uint8_t mode) {
  tft.fillScreen(animBgColor);
  drawAiStatusLabel(mode);
}

void drawAiFrame(uint8_t mode, uint8_t frame) {
  clearAiEyeAreas();
  if (mode == AI_MODE_SESSION_START) {
    drawEyeStateSessionStart(frame);
  } else if (mode == AI_MODE_THINKING) {
    drawEyeStateThinking(frame);
  } else if (mode == AI_MODE_WAIT_AUTH) {
    drawEyeStateWaitAuth(frame);
  } else if (mode == AI_MODE_EXECUTING) {
    drawEyeStateExecuting(frame);
  } else if (mode == AI_MODE_DONE) {
    drawEyeStateDone(frame);
  }
  drawAiStatusLabel(mode);
}

uint8_t getAiFrameCount(uint8_t mode) {
  switch (mode) {
    case AI_MODE_SESSION_START: return 7;
    case AI_MODE_THINKING:      return 8;
    case AI_MODE_WAIT_AUTH:     return 2;
    case AI_MODE_EXECUTING:     return 4;
    case AI_MODE_DONE:          return 2;
    default:                    return 0;
  }
}

int getAiFrameDelayMs(uint8_t mode) {
  switch (mode) {
    case AI_MODE_SESSION_START: return speedMs(100);
    case AI_MODE_THINKING:      return speedMs(140);
    case AI_MODE_WAIT_AUTH:     return speedMs(260);
    case AI_MODE_EXECUTING:     return speedMs(200);
    case AI_MODE_DONE:          return speedMs(200);
    default:                    return speedMs(200);
  }
}

void clearAiMode() {
  aiMode = AI_MODE_NONE;
  aiFrameIndex = 0;
  aiLastFrameAt = 0;
  aiLastStateAt = 0;
}

void startAiMode(uint8_t mode) {
  aiMode = mode;
  aiFrameIndex = 0;
  aiLastFrameAt = millis();
  aiLastStateAt = aiLastFrameAt;
  // 用户选择"天气不被 Claude 打断"时，记录状态并在天气视图显示，不切屏
  if (!autoClaudeView && currentView == VIEW_WEATHER) {
    drawWeatherAiStatus();
    return;
  }
  currentView = VIEW_EYES_NORMAL;
  termMode = false;
  drawAiModeStatic(mode);
  drawAiFrame(mode, aiFrameIndex);
}

void drawCodeView() {
  termMode = false;
  tft.fillScreen(C_DARKBG);
  tft.fillRect(0, 0,          DISP_W, 4, C_ORANGE);
  tft.fillRect(0, DISP_H - 4, DISP_W, 4, C_ORANGE);
  tft.setTextColor(C_ORANGE); tft.setTextSize(4);
  tft.setCursor((DISP_W - 144) / 2, DISP_H / 2 - 52); tft.print("Claude");
  tft.setTextColor(C_WHITE);  tft.setTextSize(4);
  tft.setCursor((DISP_W - 96) / 2,  DISP_H / 2 + 8);  tft.print("Code");
  tft.fillRect((DISP_W - 96) / 2, DISP_H / 2 + 52, 96, 3, C_ORANGE);
}

// ═════════════════════════════════════════════════════════════
//  TERMINAL
// ═════════════════════════════════════════════════════════════

void termClear() {
  for (uint8_t i = 0; i < TERM_ROWS; i++) termLines[i] = "";
  termRow = 0; termCol = 0;
}

void termDrawHeader() {
  tft.fillRect(0, 0, DISP_W, TERM_PAD_Y + 1, C_DARKBG);
  tft.setTextColor(C_ORANGE); tft.setTextSize(1);
  tft.setCursor(TERM_PAD_X, 4); tft.print("clawd@mochi terminal");
  tft.drawFastHLine(0, TERM_PAD_Y, DISP_W, C_ORANGE);
}

// Prefix "clawd:~$ " in green, drawn only when the row has content
void termDrawPrefix(int16_t yy) {
  tft.setTextColor(C_GREEN); tft.setTextSize(1);
  tft.setCursor(TERM_PAD_X, yy + 6);
  tft.print("clawd:~$ ");
}

#define PREFIX_PX 54   // 9 chars × 6px = 54px at textSize 1

void termDrawLine(uint8_t r) {
  const int16_t yy = TERM_PAD_Y + 4 + r * TERM_CHAR_H;
  tft.fillRect(0, yy, DISP_W, TERM_CHAR_H, C_DARKBG);
  // show prefix only on the currently active (cursor) line
  if (r == termRow) termDrawPrefix(yy);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(TERM_PAD_X + PREFIX_PX, yy + 1);
  tft.print(termLines[r]);
  if (r == termRow) {
    const int16_t cx = TERM_PAD_X + PREFIX_PX + termCol * TERM_CHAR_W;
    tft.fillRect(cx, yy + 1, TERM_CHAR_W - 2, TERM_CHAR_H - 2, C_GREEN);
  }
}

void termDrawLastChar() {
  if (termCol == 0) return;
  const int16_t yy    = TERM_PAD_Y + 4 + termRow * TERM_CHAR_H;
  const int16_t baseX = TERM_PAD_X + PREFIX_PX;
  const uint8_t prev  = termCol - 1;
  // erase prev cell (had cursor block)
  tft.fillRect(baseX + prev * TERM_CHAR_W, yy + 1, TERM_CHAR_W, TERM_CHAR_H - 1, C_DARKBG);
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(baseX + prev * TERM_CHAR_W, yy + 1);
  tft.print(termLines[termRow][prev]);
  // new cursor
  tft.fillRect(baseX + termCol * TERM_CHAR_W, yy + 1, TERM_CHAR_W - 2, TERM_CHAR_H - 2, C_GREEN);
}

void termDrawBackspace() {
  const int16_t yy    = TERM_PAD_Y + 4 + termRow * TERM_CHAR_H;
  const int16_t baseX = TERM_PAD_X + PREFIX_PX;
  // erase deleted char + old cursor
  tft.fillRect(baseX + termCol * TERM_CHAR_W, yy + 1, TERM_CHAR_W * 2, TERM_CHAR_H - 1, C_DARKBG);
  // new cursor
  tft.fillRect(baseX + termCol * TERM_CHAR_W, yy + 1, TERM_CHAR_W - 2, TERM_CHAR_H - 2, C_GREEN);
  // if line now empty, erase the prefix too
  if (termLines[termRow].length() == 0) {
    tft.fillRect(0, yy, TERM_PAD_X + PREFIX_PX, TERM_CHAR_H, C_DARKBG);
  }
}

void termFullRedraw() {
  tft.fillScreen(C_DARKBG);
  termDrawHeader();
  for (uint8_t r = 0; r < TERM_ROWS; r++) termDrawLine(r);
}

void termScroll() {
  for (uint8_t i = 0; i < TERM_ROWS - 1; i++) termLines[i] = termLines[i + 1];
  termLines[TERM_ROWS - 1] = "";
  termRow = TERM_ROWS - 1;
  termFullRedraw();
}

void termAddChar(char c) {
  if (c == '\n' || c == '\r') {
    const int16_t yy = TERM_PAD_Y + 4 + termRow * TERM_CHAR_H;
    // erase cursor on current row
    tft.fillRect(TERM_PAD_X + PREFIX_PX + termCol * TERM_CHAR_W,
                 yy + 1, TERM_CHAR_W, TERM_CHAR_H - 1, C_DARKBG);
    termRow++; termCol = 0;
    if (termRow >= TERM_ROWS) { termScroll(); return; }
    termDrawLine(termRow);  // draws prefix on new line
  } else if (c == '\b' || c == 127) {
    if (termCol > 0) {
      termCol--;
      termLines[termRow].remove(termLines[termRow].length() - 1);
      termDrawBackspace();
    }
  } else if (c >= 32 && c < 127) {
    if (termCol >= TERM_COLS) {
      termRow++; termCol = 0;
      if (termRow >= TERM_ROWS) { termScroll(); return; }
    }
    // draw prefix on first char of this line
    if (termCol == 0) termDrawPrefix(TERM_PAD_Y + 4 + termRow * TERM_CHAR_H);
    termLines[termRow] += c;
    termCol++;
    termDrawLastChar();
  }
}

// ═════════════════════════════════════════════════════════════
//  WEATHER
// ═════════════════════════════════════════════════════════════

// WMO 天气码 -> 简短文字
const char* weatherText(int code) {
  if (code == 0) return "CLEAR";
  if (code == 1 || code == 2) return "PARTLY";
  if (code == 3) return "CLOUDY";
  if (code == 45 || code == 48) return "FOG";
  if (code >= 51 && code <= 57) return "DRIZZLE";
  if (code >= 61 && code <= 67) return "RAIN";
  if (code >= 71 && code <= 77) return "SNOW";
  if (code >= 80 && code <= 82) return "SHOWERS";
  if (code >= 85 && code <= 86) return "SNOW";
  if (code >= 95) return "STORM";
  return "WEATHER";
}

// 极简天气图标：太阳、云、雨/雪、雷电
void drawWeatherIcon(int16_t cx, int16_t cy, int code, uint16_t col) {
  const bool rain  = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || (code >= 95);
  const bool snow  = (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
  const bool storm = (code >= 95);
  const bool cloud = (code >= 1 && code <= 48) || rain || snow || storm;
  const bool sun   = (code == 0 || code == 1);

  if (sun) {
    const int16_t sx = cx + (cloud ? 8 : 0), sy = cy - (cloud ? 10 : 0);
    tft.fillCircle(sx, sy, 15, C_ORANGE);
    for (int8_t i = 0; i < 8; i++) {
      float a = i * (PI / 4.0f);
      tft.drawLine(sx + cosf(a) * 20, sy + sinf(a) * 20,
                   sx + cosf(a) * 26, sy + sinf(a) * 26, C_ORANGE);
    }
  }
  if (cloud) {
    const int16_t by = cy + (sun ? 10 : 0);
    tft.fillCircle(cx - 12, by + 2, 12, col);
    tft.fillCircle(cx + 4,  by - 2, 16, col);
    tft.fillCircle(cx + 20, by + 2, 12, col);
    tft.fillRect(cx - 12, by + 2, 32, 12, col);
  }
  if (rain) {
    const int16_t ry = cy + (cloud ? 26 : 8);
    for (int8_t i = 0; i < 3; i++) {
      int16_t x = cx - 10 + i * 12;
      tft.drawLine(x, ry, x - 4, ry + 12, C_GREEN);
    }
  }
  if (snow) {
    const int16_t sy2 = cy + (cloud ? 30 : 12);
    for (int8_t i = 0; i < 3; i++) {
      int16_t x = cx - 10 + i * 12;
      tft.drawLine(x - 4, sy2, x + 4, sy2, C_WHITE);
      tft.drawLine(x, sy2 - 4, x, sy2 + 4, C_WHITE);
    }
  }
  if (storm) {
    const int16_t sy3 = cy + (cloud ? 26 : 8);
    tft.drawLine(cx,      sy3,      cx - 6, sy3 + 10, C_ORANGE);
    tft.drawLine(cx - 6,  sy3 + 10, cx + 2, sy3 + 10, C_ORANGE);
    tft.drawLine(cx + 2,  sy3 + 10, cx - 4, sy3 + 22, C_ORANGE);
  }
}

// 拉取 Open-Meteo 当前天气（免 API Key）。阻塞，最长 ~5 秒。
bool fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) {
    weather.valid = false;
    weather.error = "wifi offline";
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();   // 跳过证书校验，节省 RAM 与 Flash

  HTTPClient http;
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += String(weatherLat, 4);
  url += "&longitude=";
  url += String(weatherLon, 4);
  url += "&current_weather=true&timezone=Asia%2FShanghai";

  if (!http.begin(client, url)) {
    weather.valid = false;
    weather.error = "http begin";
    return false;
  }
  http.setTimeout(5000);

  const int status = http.GET();
  if (status != HTTP_CODE_OK) {
    weather.valid = false;
    weather.error = "http " + String(status);
    http.end();
    return false;
  }

  const String payload = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, payload)) {
    weather.valid = false;
    weather.error = "json";
    return false;
  }

  JsonObject cur = doc["current_weather"];
  weather.temperature = cur["temperature"] | NAN;
  weather.windspeed   = cur["windspeed"] | NAN;
  weather.weatherCode = cur["weathercode"] | -1;
  weather.updatedAt   = cur["time"] | "--";
  weather.valid       = true;
  weather.error       = "";
  return true;
}

// 居中打印一行文字（size 2，12px/字符）
void drawCentered(const String& s, int16_t y, uint16_t col, uint8_t size) {
  const int16_t cw = size * 6;
  int16_t x = (DISP_W - (int16_t)s.length() * cw) / 2;
  if (x < 0) x = 0;
  tft.setTextColor(col);
  tft.setTextSize(size);
  tft.setCursor(x, y);
  tft.print(s);
}

// 打印一行，若末尾是 C 则在 C 前画一个小圆点作为 °（TMP 55°C）
void drawSysLineWithDegree(const String& s, int16_t x, int16_t y, uint16_t col) {
  tft.setTextSize(2);
  tft.setTextColor(col);
  if (s.length() > 0 && s.charAt(s.length() - 1) == 'C') {
    // "C" 之前的部分（如 "CPU 43%  TMP 55"）
    const String body = s.substring(0, s.length() - 1);
    tft.setCursor(x, y);
    tft.print(body);
    // 在下一个字符位置画 °，再打印 C
    const int16_t cx = x + body.length() * 12;
    tft.fillCircle(cx + 2, y + 3, 2, col);
    tft.setCursor(cx + 6, y);
    tft.print("C");
  } else {
    tft.setCursor(x, y);
    tft.print(s);
  }
}

// ── 迷你 Clawd 螃蟹（复用 LOGO_TRIS 矢量，缩到 ~24px）──
void drawMiniClawd(int16_t cx, int16_t cy, uint16_t col) {
  const float sc = 0.13f;   // 原 logo 约 180px -> ~24px
  for (uint16_t i = 0; i < LOGO_TRI_COUNT; i++) {
    int16_t x1 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][0]) - LOGO_CX) * sc) + cx;
    int16_t y1 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][1]) - LOGO_CY) * sc) + cy;
    int16_t x2 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][2]) - LOGO_CX) * sc) + cx;
    int16_t y2 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][3]) - LOGO_CY) * sc) + cy;
    int16_t x3 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][4]) - LOGO_CX) * sc) + cx;
    int16_t y3 = (int16_t)((pgm_read_word(&LOGO_TRIS[i][5]) - LOGO_CY) * sc) + cy;
    tft.fillTriangle(x1, y1, x2, y2, x3, y3, col);
  }
}

// 天气视图中部显示当前 Claude 状态（CLEAR 与性能行之间）
// 清掉旧状态再画，aiMode 为 NONE 时只清空
void drawWeatherAiStatus() {
  const int16_t y = 122;
  tft.fillRect(0, y - 2, DISP_W, 22, C_DARKBG);
  if (aiMode == AI_MODE_NONE) return;

  const char* label = "";
  switch (aiMode) {
    case AI_MODE_SESSION_START: label = "START";      break;
    case AI_MODE_THINKING:      label = "THINKING";   break;
    case AI_MODE_WAIT_AUTH:     label = "WAIT AUTH";  break;
    case AI_MODE_EXECUTING:     label = "EXECUTING";  break;
    case AI_MODE_DONE:          label = "DONE";       break;
    default: return;
  }

  // 迷你螃蟹 + 状态文字，整体居中
  const int16_t labelW = strlen(label) * 12;
  const int16_t groupW = labelW + 34;
  const int16_t gx = (DISP_W - groupW) / 2;
  drawMiniClawd(gx + 13, y + 10, C_ORANGE);
  tft.setTextColor(C_ORANGE); tft.setTextSize(2);
  tft.setCursor(gx + 34, y); tft.print(label);
}

// 底部两行系统状态（由外部推送），加大字号 + 高亮色 + 左对齐
// 每次先清行，避免数值长度变化时旧字符残留造成重叠
void drawSysLines() {
  tft.fillRect(0, 158, DISP_W, 24, C_DARKBG);
  tft.fillRect(0, 192, DISP_W, 24, C_DARKBG);
  drawSysLineWithDegree(sysLine1, 24, 163, C_YELLOW);
  drawSysLineWithDegree(sysLine2, 24, 197, C_CYAN);
}

void drawWeatherView() {
  currentView = VIEW_WEATHER;
  termMode = false;

  tft.fillScreen(C_DARKBG);

  if (!weather.valid) {
    drawCentered("Loading...", 56, C_MUTED, 2);
    drawCentered("Check WiFi", 86, C_MUTED, 1);
    drawSysLines();
    return;
  }

  // 天气图标（左侧）
  drawWeatherIcon(34, 52, weather.weatherCode, C_WHITE);

  // 温度大字（上移居中）+ °C
  String tstr = String(weather.temperature, 1);
  tft.setTextColor(C_WHITE);
  tft.setTextSize(6);
  int16_t tw = tstr.length() * 36;
  const int16_t numRight = DISP_W - 52;   // 数字右边界，右侧留空间给 °C
  tft.setCursor(numRight - tw, 26);
  tft.print(tstr);

  // °：空心圆
  tft.drawCircle(numRight + 6, 30, 3, C_WHITE);
  tft.setTextSize(2);
  tft.setCursor(numRight + 13, 30);
  tft.print("C");

  // 天气状况
  const char* cond = weatherText(weather.weatherCode);
  int16_t condw = strlen(cond) * 12;
  tft.setTextColor(C_GREEN);
  tft.setTextSize(2);
  tft.setCursor((DISP_W - condw) / 2, 92);
  tft.print(cond);

  // Claude 状态（CLEAR 与性能行之间）
  drawWeatherAiStatus();

  // 两行系统状态
  drawSysLines();
}

// ═════════════════════════════════════════════════════════════
//  ANIMATIONS
// ═════════════════════════════════════════════════════════════

void animNormalEyes() {
  clearAiMode();
  busy = true;
  const int16_t offs[] = {-16, 16, -16, 16, 0};
  for (uint8_t i = 0; i < 5; i++) { drawNormalEyes(offs[i]); delay(speedMs(80)); }
  drawNormalEyes(0, true);  delay(speedMs(100));
  drawNormalEyes(0, false); delay(speedMs(70));
  drawNormalEyes(0, true);  delay(speedMs(70));
  drawNormalEyes(0, false);
  busy = false;
}

void animSquishEyes() {
  clearAiMode();
  busy = true;
  for (uint8_t i = 0; i < 3; i++) {
    drawSquishEyes(false); delay(speedMs(160));
    drawSquishEyes(true);  delay(speedMs(100));
  }
  drawSquishEyes(false);
  busy = false;
}

void animLogoReveal() {
  clearAiMode();
  busy = true;
  tft.fillScreen(animBgColor);
  for (uint16_t i = 0; i < LOGO_SEG_COUNT; i++) {
    int16_t x1 = pgm_read_word(&LOGO_SEGS[i][0]);
    int16_t y1 = pgm_read_word(&LOGO_SEGS[i][1]);
    int16_t x2 = pgm_read_word(&LOGO_SEGS[i][2]);
    int16_t y2 = pgm_read_word(&LOGO_SEGS[i][3]);
    tft.drawLine(x1, y1, x2, y2, C_WHITE);
    tft.drawLine(x1 + 1, y1, x2 + 1, y2, C_WHITE);
    if (i % 4 == 0) { server.handleClient(); delay(speedMs(8)); }
  }
  drawLogoFilled(animBgColor, C_WHITE);
  delay(1500);
  busy = false;
}

// ═════════════════════════════════════════════════════════════
//  WEB PAGE
// ═════════════════════════════════════════════════════════════
const char SETUP_HTML[] PROGMEM = R"rawhtml(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,user-scalable=no">
<title>Clawd Mochi 配网</title>
<style>
*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}
body{background:#17181c;color:#ece6dc;font-family:-apple-system,BlinkMacSystemFont,"PingFang SC","Microsoft YaHei",sans-serif;
display:flex;justify-content:center;padding:18px}
.wrap{width:100%;max-width:420px;display:flex;flex-direction:column;gap:14px}
.card{background:#23252b;border:1px solid #3a3e46;border-radius:14px;padding:16px}
.title{font-size:22px;font-weight:700}
.sub{font-size:13px;color:#a7a29c;line-height:1.6;margin-top:6px}
.sec{font-size:12px;color:#c96a3e;letter-spacing:1px}
.list{display:flex;flex-direction:column;gap:8px}
.wifi{display:flex;justify-content:space-between;gap:8px;padding:12px;border:1px solid #3a3e46;border-radius:10px;background:#1c1f24;cursor:pointer}
.wifi.on{border-color:#c96a3e;background:#2a1d15}
.ssid{font-size:14px;font-weight:600;word-break:break-all}
.rssi{font-size:12px;color:#8f9aa6;white-space:nowrap}
.lab{font-size:12px;color:#a7a29c;margin-bottom:6px}
.in{width:100%;background:#111318;color:#f2eee8;border:1px solid #3a3e46;border-radius:10px;padding:12px;font-size:15px}
.btn{border:none;border-radius:12px;background:#c96a3e;color:#fff;padding:13px 14px;font-size:15px;font-weight:700}
.btn.alt{background:#343841}
.row{display:flex;gap:10px}
.tip{font-size:12px;color:#8f9aa6;line-height:1.6}
.msg{font-size:13px;line-height:1.5;min-height:20px}
.ok{color:#61c98d}.err{color:#ff8b7a}
</style>
</head>
<body>
<div class="wrap">
  <div class="card">
    <div class="title">Clawd Mochi 配网页面</div>
    <div class="sub">请选择家里/公司的2.4G频段WiFi，输入密码后保存，设备会自动重启并接入同一局域网。</div>
  </div>

  <div class="card">
    <div class="sec">附近 WiFi</div>
    <div class="sub" style="margin:8px 0 12px">如果没有看到目标网络，可以点“重新扫描”。</div>
    <div class="list" id="wifiList"></div>
    <div class="row" style="margin-top:12px">
      <button class="btn alt" style="flex:1" onclick="loadScan()">重新扫描</button>
      <button class="btn alt" style="flex:1" onclick="resetConfig()">清除配置</button>
    </div>
  </div>

  <div class="card">
    <div class="lab">WiFi 名称</div>
    <input class="in" id="ssid" placeholder="请输入 WiFi 名称" autocomplete="off">
    <div class="lab" style="margin-top:12px">WiFi 密码</div>
    <input class="in" id="pass" type="password" placeholder="请输入 WiFi 密码" autocomplete="off">
    <div class="tip" style="margin-top:10px">开放网络可以留空密码。保存后设备大约会在 5 到 15 秒内重启。</div>
    <button class="btn" style="width:100%;margin-top:14px" id="saveBtn" onclick="saveWifi()">保存并重启</button>
    <div class="msg" id="msg" style="margin-top:10px"></div>
  </div>
</div>

<script>
let selected = '';

function setMsg(text, ok=false) {
  const el = document.getElementById('msg');
  el.textContent = text;
  el.className = 'msg ' + (ok ? 'ok' : 'err');
}

function pickWifi(ssid, el) {
  selected = ssid;
  document.getElementById('ssid').value = ssid;
  document.querySelectorAll('.wifi').forEach(x => x.classList.remove('on'));
  el.classList.add('on');
}

async function loadScan() {
  const list = document.getElementById('wifiList');
  list.innerHTML = '<div class="tip">扫描中...</div>';
  try {
    const r = await fetch('/scan');
    const data = await r.json();
    if (!Array.isArray(data) || data.length === 0) {
      list.innerHTML = '<div class="tip">没有扫描到可用网络，请靠近路由器后重试。</div>';
      return;
    }
    list.innerHTML = '';
    data.forEach(item => {
      const el = document.createElement('div');
      el.className = 'wifi';
      el.innerHTML = '<div class="ssid"></div><div class="rssi"></div>';
      el.querySelector('.ssid').textContent = item.ssid;
      el.querySelector('.rssi').textContent = item.rssi + ' dBm';
      el.onclick = () => pickWifi(item.ssid, el);
      list.appendChild(el);
    });
  } catch (e) {
    list.innerHTML = '<div class="tip">扫描失败，请刷新页面重试。</div>';
  }
}

async function saveWifi() {
  const ssid = document.getElementById('ssid').value.trim();
  const pass = document.getElementById('pass').value;
  if (!ssid) {
    setMsg('请先输入 WiFi 名称');
    return;
  }
  const btn = document.getElementById('saveBtn');
  btn.disabled = true;
  btn.textContent = '保存中...';
  setMsg('');
  try {
    const r = await fetch('/save?ssid=' + encodeURIComponent(ssid) + '&pass=' + encodeURIComponent(pass));
    const j = await r.json();
    if (!r.ok || !j.ok) throw new Error(j.error || 'save failed');
    setMsg('保存成功，设备正在重启，请等待后连接新地址。', true);
  } catch (e) {
    setMsg('保存失败：' + (e.message || '未知错误'));
    btn.disabled = false;
    btn.textContent = '保存并重启';
  }
}

async function resetConfig() {
  try {
    await fetch('/wifi/reset', {method:'POST'});
    setMsg('配置已清除，设备即将重启。', true);
  } catch (e) {
    setMsg('清除失败');
  }
}
</script>
</body>
</html>
)rawhtml";

const char INDEX_HTML[] PROGMEM = R"rawhtml(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,user-scalable=no">
<title>Clawd Mochi 控制台</title>
<style>
*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}
body{background:#1c1c20;font-family:'Courier New',monospace;color:#e8e4dc;
  display:flex;flex-direction:column;align-items:center;
  padding:20px 14px 52px;gap:14px;min-height:100vh}

.hdr{text-align:center;padding:2px 0 4px}
.mascot{font-size:15px;color:#c96a3e;line-height:1.3;font-weight:bold;
  font-family:'Courier New',monospace;display:block;letter-spacing:1px}
.sitename{font-size:10px;color:#5a5048;margin-top:8px;letter-spacing:3px}

.sec{width:100%;max-width:390px;font-size:10px;color:#8a8278;
  letter-spacing:2px;font-weight:bold;padding:0 2px}

/* Busy bar */
.busy{width:100%;max-width:390px;height:2px;background:#2e2a28;
  border-radius:1px;overflow:hidden;opacity:0;transition:opacity .2s}
.busy.show{opacity:1}
.busy-i{height:100%;width:30%;background:#c96a3e;border-radius:1px;
  animation:sl 1s linear infinite}
@keyframes sl{0%{margin-left:-30%}100%{margin-left:100%}}

/* Controls */
.ctrl{display:flex;gap:8px;width:100%;max-width:390px}
.cbtn{flex:1;background:#252428;border:1.5px solid #38343a;border-radius:10px;
  color:#b8b4ac;font-family:'Courier New',monospace;font-size:11px;font-weight:bold;
  padding:12px 4px;cursor:pointer;text-align:center;transition:all .12s}
.cbtn:active:not(:disabled){transform:scale(.94)}
.cbtn:disabled{opacity:.3;cursor:default}
.cbtn.on{border-color:#c96a3e;color:#c96a3e;background:#201408}
.cbtn.dim{border-color:#2e2a28;color:#4a4540}

/* View grid */
.vgrid{display:grid;grid-template-columns:1fr 1fr;gap:8px;width:100%;max-width:390px}
.vbtn{background:#252428;border:1.5px solid #38343a;border-radius:12px;
  color:#d8d4cc;font-family:'Courier New',monospace;
  padding:14px 6px 10px;cursor:pointer;text-align:center;
  transition:all .12s;user-select:none}
.vbtn:active:not(:disabled){transform:scale(.94)}
.vbtn:disabled{opacity:.3;cursor:default}
.vbtn .ic{font-size:20px;display:block;margin-bottom:4px;line-height:1;color:#c96a3e}
.vbtn .nm{font-size:12px;font-weight:bold;color:#e8e4dc}
.vbtn .ht{font-size:9px;color:#8a8278;margin-top:3px}
.vbtn.active{border-color:#c96a3e;background:#201408}
.vbtn[data-v="1"].active{border-color:#c96a3e;background:#201408}
.vbtn[data-v="2"].active{border-color:#4a8acd;background:#0c1628}
.vbtn[data-v="3"].active{border-color:#38343a;background:#201c18}

/* Speed slider */
.speed-row{width:100%;max-width:390px;display:flex;align-items:center;gap:10px}
.sl{font-size:10px;color:#6a6058;white-space:nowrap;min-width:36px}
input[type=range]{flex:1;accent-color:#c96a3e;cursor:pointer;height:20px}
.sv{font-size:11px;color:#c96a3e;min-width:44px;text-align:right;font-weight:bold}

/* Terminal */
.twrap{width:100%;max-width:390px;display:none;flex-direction:column;gap:8px}
.twrap.open{display:flex}
.thdr{display:flex;justify-content:space-between;align-items:center}
.tttl{font-size:11px;color:#28b878;letter-spacing:1px;font-weight:bold}
.tx{background:#0c1e12;border:2px solid #1a4828;border-radius:9px;
  color:#28b878;font-family:'Courier New',monospace;font-size:13px;
  font-weight:bold;padding:10px 18px;cursor:pointer}
.tx:active{background:#081410}
.trow{display:flex;gap:6px}
.tin{flex:1;background:#0c1018;border:1.5px solid #1a2820;border-radius:9px;
  color:#40d880;font-family:'Courier New',monospace;font-size:15px;
  padding:11px;outline:none}
.tin::placeholder{color:#2a3828}
.tgo{background:#1a9060;border:none;border-radius:9px;color:#fff;
  font-family:'Courier New',monospace;font-size:22px;font-weight:bold;
  padding:11px 16px;cursor:pointer;min-width:52px}
.tgo:active{background:#0f6040}

/* Canvas */
.cwrap{width:100%;max-width:390px;background:#222028;border:1.5px solid #38343a;
  border-radius:12px;padding:12px;flex-direction:column;gap:10px;display:none}
.cwrap.open{display:flex}
.crow{display:flex;gap:8px}
.ci{display:flex;flex-direction:column;align-items:center;gap:4px;flex:1}
.cl{font-size:10px;color:#7a7068;letter-spacing:1px;font-weight:bold}
.cs{width:100%;height:38px;border-radius:7px;border:1.5px solid #38343a;cursor:pointer;padding:0}
.dacts{display:flex;gap:7px}
.db{flex:1;background:#1c1820;border:1.5px solid #38343a;border-radius:9px;
  color:#c0bab8;font-family:'Courier New',monospace;font-size:11px;
  font-weight:bold;padding:11px 4px;cursor:pointer;transition:all .12s}
.db:active{transform:scale(.95);background:#281838}
.db.hi{border-color:#c96a3e;color:#c96a3e}
canvas{width:100%;border-radius:8px;border:1.5px solid #38343a;
  touch-action:none;cursor:crosshair;display:block}

/* Toast */
.toast{position:fixed;bottom:18px;left:50%;transform:translateX(-50%);
  background:#252428;border:1.5px solid #38343a;border-radius:9px;
  font-size:12px;color:#d8d4cc;padding:7px 16px;opacity:0;
  transition:opacity .18s;pointer-events:none;white-space:nowrap;z-index:99}
.toast.show{opacity:1}
</style>
</head>
<body>

<div class="hdr">
  <span class="mascot">&#x2590;&#x259B;&#x2588;&#x2588;&#x2588;&#x259C;&#x258C;<br>&#x259C;&#x2588;&#x2588;&#x2588;&#x2588;&#x2588;&#x259B;<br>&#x2598;&#x2598;&nbsp;&#x259D;&#x259D;</span>
  <div class="sitename">CLAWD &middot; MOCHI &middot; 控制台</div>
</div>

<div class="busy" id="busy"><div class="busy-i"></div></div>

<div class="sec">// 屏幕控制</div>
<div class="ctrl">
  <button class="cbtn on" id="blBtn" onclick="toggleBL()">&#9728; 屏幕开启</button>
</div>

<div class="sec">// 系统</div>
<div class="ctrl">
  <button class="cbtn" onclick="openWifiPage()">WiFi 配置</button>
  <button class="cbtn" onclick="rebootDevice()">重启设备</button>
</div>

<div class="sec">// 基础表情</div>
<div class="vgrid">
  <button class="vbtn active" data-v="0" onclick="setView(0)">
    <span class="ic">&#9632; &#9632;</span>
    <span class="nm">普通眼</span>
    <span class="ht">晃动 + 眨眼</span>
  </button>
  <button class="vbtn" data-v="1" onclick="setView(1)">
    <span class="ic">&gt; &lt;</span>
    <span class="nm">挤压眼</span>
    <span class="ht">张开 / 闭合</span>
  </button>
  <button class="vbtn" data-v="2" onclick="setView(2)">
    <span class="ic">{ }</span>
    <span class="nm">代码模式</span>
    <span class="ht">打开终端</span>
  </button>
  <button class="vbtn" data-v="3" onclick="toggleCanvas()">
    <span class="ic">&#11035;</span>
    <span class="nm">画板</span>
    <span class="ht">在屏幕上绘制</span>
  </button>
  <button class="vbtn" data-v="4" onclick="setView(4)">
    <span class="ic">&#9728;</span>
    <span class="nm">天气</span>
    <span class="ht">温度 / 天气</span>
  </button>
</div>

<div class="sec">// Claude 联动</div>
<div class="ctrl">
  <button class="cbtn on" id="autoBtn" onclick="toggleAuto()">Claude 事件切回表情</button>
</div>

<div class="sec">// AI 表情</div>
<div class="vgrid">
  <button class="vbtn" onclick="setFace('ai_session_start')">
    <span class="ic">&#9654;</span>
    <span class="nm">会话开始</span>
    <span class="ht">ai_session_start</span>
  </button>
  <button class="vbtn" onclick="setFace('ai_thinking')">
    <span class="ic">&#9681;</span>
    <span class="nm">思考中</span>
    <span class="ht">ai_thinking</span>
  </button>
  <button class="vbtn" onclick="setFace('ai_wait_auth')">
    <span class="ic">?</span>
    <span class="nm">等待授权</span>
    <span class="ht">ai_wait_auth</span>
  </button>
  <button class="vbtn" onclick="setFace('ai_executing')">
    <span class="ic">&#9881;</span>
    <span class="nm">执行中</span>
    <span class="ht">ai_executing</span>
  </button>
  <button class="vbtn" onclick="setFace('ai_done')">
    <span class="ic">&#10003;</span>
    <span class="nm">完成</span>
    <span class="ht">ai_done</span>
  </button>
</div>

<div class="sec">// 动画速度</div>
<div class="speed-row">
  <span class="sl">慢</span>
  <input type="range" id="spd" min="1" max="3" value="1" step="1" oninput="setSpeed(this.value)">
  <span class="sv" id="spdV">慢</span>
</div>

<div class="ctrl">
  <div class="ci" style="flex:1;display:flex;flex-direction:column;gap:4px;align-items:stretch">
    <span class="cl" style="font-size:10px;color:#8a8278;letter-spacing:1px;font-weight:bold;text-align:center">背景颜色</span>
    <input type="color" class="cs" id="bgCol" value="#da1100" oninput="onBgChange(this.value)">
  </div>
  <div class="ci" style="flex:1;display:flex;flex-direction:column;gap:4px;align-items:stretch">
    <span class="cl" style="font-size:10px;color:#8a8278;letter-spacing:1px;font-weight:bold;text-align:center">画笔颜色</span>
    <input type="color" class="cs" id="penCol" value="#000000">
  </div>
</div>

<div class="sec">// 终端</div>
<div class="twrap" id="twrap">
  <div class="thdr">
    <span class="tttl">&#9658; clawd:~$</span>
    <button class="tx" onclick="closeTerm()">&#x2715; 退出终端</button>
  </div>
  <div class="trow">
    <input class="tin" id="tin" type="text" placeholder="在这里输入..."
           autocomplete="off" autocorrect="off" autocapitalize="off" spellcheck="false">
    <button class="tgo" onclick="termEnter()">&#8629;</button>
  </div>
</div>

<div class="cwrap" id="cwrap">
  <div class="dacts">
    <button class="db hi" onclick="clearAll()">&#11035; 清空</button>
    <button class="db" style="border-color:#28b878;color:#28b878" onclick="toggleCanvas()">&#10003; 完成</button>
  </div>
  <canvas id="cvs" width="240" height="240"></canvas>
</div>

<div class="toast" id="toast"></div>

<script>
let activeView  = 0;
let termOpen    = false;
let canvasOpen  = false;
let blOn        = true;
let isBusy      = false;
let drawing     = false;
let lastX = 0, lastY = 0;
let tt;

const spdLabels = ['','慢','正常','快'];

// ── Toast ──────────────────────────────────────────────────────
function toast(msg, ok=true) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.style.borderColor = ok ? '#28b878' : '#c96a3e';
  el.classList.add('show');
  clearTimeout(tt);
  tt = setTimeout(() => el.classList.remove('show'), 1300);
}

// ── Busy ────────────────────────────────────────────────────────
function setBusy(b) {
  isBusy = b;
  document.getElementById('busy').classList.toggle('show', b);
  const locked = b || termOpen;
  document.querySelectorAll('.vbtn').forEach(el => {
    // when canvas open, keep canvas btn (data-v=3) active so user can exit
    el.disabled = canvasOpen ? parseInt(el.dataset.v) !== 3 : locked;
  });
  document.querySelectorAll('.lbtn').forEach(el => el.disabled = locked || canvasOpen);
  document.querySelectorAll('.cbtn').forEach(el => {
    if (el.id !== 'blBtn') el.disabled = locked;
  });
}

// ── HTTP ────────────────────────────────────────────────────────
async function req(path) {
  try { const r = await fetch(path); return r.ok; }
  catch(e) { toast('连接失败', false); return false; }
}

async function waitNotBusy() {
  for (let i = 0; i < 100; i++) {
    try {
      const r = await fetch('/state');
      const j = await r.json();
      if (!j.busy) return;
    } catch(e) {}
    await new Promise(r => setTimeout(r, 150));
  }
}

// ── Background colour ───────────────────────────────────────────
async function onBgChange(hex) {
  if (canvasOpen) {
    await req('/draw/clear?bg=' + encodeURIComponent(hex));
  } else {
    await req('/redraw?bg=' + encodeURIComponent(hex));
  }
  redrawCanvas(hex);
}

// ── Speed ───────────────────────────────────────────────────────
async function setSpeed(v) {
  document.getElementById('spdV').textContent = spdLabels[v];
  await req('/speed?v=' + v);
}

// ── Views ───────────────────────────────────────────────────────
async function setView(v) {
  if (isBusy || termOpen || canvasOpen) return;
  if (v === 3) { toggleCanvas(); return; }  // canvas button in grid
  const keys = ['w','s','d'];
  const cmd = (v === 4) ? 'weather' : keys[v];
  if (!await req('/cmd?k=' + cmd)) return;
  activeView = v;
  document.querySelectorAll('.vbtn').forEach(b =>
    b.classList.toggle('active', parseInt(b.dataset.v) === v));
  if (v === 2) {
    termOpen = true;
    document.getElementById('twrap').classList.add('open');
    setBusy(false);   // re-run to apply termOpen lock
    setBusy(false);
    document.querySelectorAll('.vbtn,.lbtn').forEach(b => b.disabled = true);
    const cvb = document.getElementById('cvBtn'); if (cvb) cvb.disabled = true;
    document.getElementById('tin').focus();
    toast('终端已打开');
    return;
  }
  setBusy(true);
  await waitNotBusy();
  setBusy(false);
}

async function setFace(name) {
  if (isBusy) return;
  const bg = document.getElementById('bgCol').value;
  if (!await req('/cmd?k=' + encodeURIComponent(name) + '&bg=' + encodeURIComponent(bg))) return;
  activeView = 0;
  termOpen = false;
  canvasOpen = false;
  document.getElementById('twrap').classList.remove('open');
  document.getElementById('cwrap').classList.remove('open');
  document.querySelectorAll('.vbtn').forEach(b =>
    b.classList.toggle('active', parseInt(b.dataset.v) === 0));
  setBusy(false);
  const labels = {
    ai_session_start: '会话开始',
    ai_thinking: '思考中',
    ai_wait_auth: '等待授权',
    ai_executing: '执行中',
    ai_done: '完成'
  };
  toast(labels[name] || name);
}

// ── Logo animations (kept for startup, not exposed in UI) ──────

// ── Backlight ───────────────────────────────────────────────────
async function toggleBL() {
  blOn = !blOn;
  await req('/backlight?on=' + (blOn ? 1 : 0));
  const b = document.getElementById('blBtn');
  b.textContent = blOn ? '\u2600 屏幕开启' : '\u25cb 屏幕关闭';
  b.classList.toggle('on', blOn);
  b.classList.toggle('dim', !blOn);
}

// Claude 事件是否切回表情（true）还是保持天气（false）
let autoClaude = true;
async function toggleAuto() {
  autoClaude = !autoClaude;
  await req('/weather/auto?on=' + (autoClaude ? 1 : 0));
  const b = document.getElementById('autoBtn');
  b.textContent = autoClaude ? 'Claude 事件切回表情' : '天气不被 Claude 打断';
  b.classList.toggle('on', autoClaude);
}

function openWifiPage() {
  window.location.href = '/wifi';
}

async function rebootDevice() {
  if (!confirm('确认要重启设备吗？')) return;
  const ok = await req('/reboot');
  if (ok) toast('设备正在重启');
  else toast('重启失败', false);
}

// ── Canvas toggle ───────────────────────────────────────────────
async function toggleCanvas() {
  canvasOpen = !canvasOpen;
  document.getElementById('cwrap').classList.toggle('open', canvasOpen);
  const b = document.getElementById('cvBtn');
  if (b) { b.classList.toggle('on', canvasOpen); b.textContent = canvasOpen ? '\u2b1b 画板开启' : '\u2b1b 画板'; }
  // highlight the canvas vbtn (data-v=3) in the grid
  document.querySelectorAll('.vbtn').forEach(btn =>
    btn.classList.toggle('active', canvasOpen && parseInt(btn.dataset.v) === 3));
  await req('/canvas?on=' + (canvasOpen ? 1 : 0));
  if (canvasOpen) {
    const bg = document.getElementById('bgCol').value;
    redrawCanvas(bg);
    await req('/draw/clear?bg=' + encodeURIComponent(bg));
    // lock all other buttons
    document.querySelectorAll('.vbtn,.lbtn').forEach(b => b.disabled = true);
    toast('画板已开启');
  } else {
    setBusy(false);   // re-evaluate locks
    toast('画板已关闭');
  }
}

// ── Terminal ────────────────────────────────────────────────────
const tin = document.getElementById('tin');
let lastVal = '';
tin.addEventListener('input', async () => {
  const cur = tin.value, prev = lastVal;
  if (cur.length > prev.length) {
    await req('/char?c=' + encodeURIComponent(cur[cur.length - 1]));
  } else if (cur.length < prev.length) {
    await req('/char?c=%08');
  }
  lastVal = cur;
});
async function termEnter() {
  await req('/char?c=%0A');
  tin.value = ''; lastVal = ''; tin.focus();
}
tin.addEventListener('keydown', e => {
  if (e.key === 'Enter') { e.preventDefault(); termEnter(); }
});
async function closeTerm() {
  await req('/cmd?k=q');
  termOpen = false;
  document.getElementById('twrap').classList.remove('open');
  setBusy(false);
  toast('终端已关闭');
}

// ── Canvas drawing — send full stroke on finger lift ────────────
const cvs = document.getElementById('cvs');
const ctx = cvs.getContext('2d');
let strokePts = [];

function getPos(e) {
  const r = cvs.getBoundingClientRect();
  const sx = cvs.width / r.width, sy = cvs.height / r.height;
  const s = e.touches ? e.touches[0] : e;
  return { x: (s.clientX - r.left) * sx, y: (s.clientY - r.top) * sy };
}

function redrawCanvas(hex) {
  ctx.fillStyle = hex;
  ctx.fillRect(0, 0, cvs.width, cvs.height);
}

function startDraw(e) {
  e.preventDefault();
  drawing = true;
  strokePts = [];
  const p = getPos(e); lastX = p.x; lastY = p.y;
  strokePts.push({ x: Math.round(p.x), y: Math.round(p.y) });
  // draw dot on canvas preview only — no display send yet
  ctx.beginPath(); ctx.arc(p.x, p.y, 2, 0, Math.PI * 2);
  ctx.fillStyle = document.getElementById('penCol').value; ctx.fill();
}
function moveDraw(e) {
  if (!drawing) return; e.preventDefault();
  const p = getPos(e);
  ctx.beginPath(); ctx.moveTo(lastX, lastY); ctx.lineTo(p.x, p.y);
  ctx.strokeStyle = document.getElementById('penCol').value;
  ctx.lineWidth = 4; ctx.lineCap = 'round'; ctx.stroke();
  strokePts.push({ x: Math.round(p.x), y: Math.round(p.y) });
  lastX = p.x; lastY = p.y;
}
async function endDraw(e) {
  if (!drawing) return; drawing = false;
  if (!canvasOpen || strokePts.length < 1) return;
  const pen = document.getElementById('penCol').value.replace('#', '');
  const pts = strokePts.map(p => p.x + ',' + p.y).join(';');
  await req('/draw/stroke?pen=' + pen + '&pts=' + encodeURIComponent(pts));
  strokePts = [];
}

cvs.addEventListener('mousedown',  startDraw);
cvs.addEventListener('mousemove',  moveDraw);
cvs.addEventListener('mouseup',    endDraw);
cvs.addEventListener('mouseleave', endDraw);
cvs.addEventListener('touchstart', startDraw, {passive:false});
cvs.addEventListener('touchmove',  moveDraw,  {passive:false});
cvs.addEventListener('touchend',   endDraw);

// Clear = clear both web canvas and display
async function clearAll() {
  const bg = document.getElementById('bgCol').value;
  redrawCanvas(bg);
  await req('/draw/clear?bg=' + encodeURIComponent(bg));
  toast('已清空');
}

// Init: sync speed and backlight from ESP32, reset bg to default
(async () => {
  try {
    const r = await fetch('/state');
    const j = await r.json();
    // Sync speed
    const spd = j.speed || 1;
    document.getElementById('spd').value = spd;
    document.getElementById('spdV').textContent = spdLabels[spd];
    // Sync backlight
    if (j.bl === false) {
      blOn = false;
      const b = document.getElementById('blBtn');
      b.textContent = '\u25cb 屏幕关闭';
      b.classList.remove('on'); b.classList.add('dim');
    }
    // Sync auto-claude switch
    if (j.auto_claude === false) {
      autoClaude = false;
      const ab = document.getElementById('autoBtn');
      ab.textContent = '天气不被 Claude 打断';
      ab.classList.remove('on');
    }
  } catch(e) {}
  // Always reset bg picker to default orange on page load
  document.getElementById('bgCol').value = '#da1100';
  redrawCanvas('#da1100');
})();
</script>
</body>
</html>
)rawhtml";

// ═════════════════════════════════════════════════════════════
//  WEB ROUTES
// ═════════════════════════════════════════════════════════════

void routeRoot() {
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
  server.sendHeader("Pragma", "no-cache");
  if (inSetupMode) {
    server.send_P(200, "text/html", SETUP_HTML);
    return;
  }
  server.send_P(200, "text/html", INDEX_HTML);
}

void routeWifiPage() {
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
  server.sendHeader("Pragma", "no-cache");
  server.send_P(200, "text/html", SETUP_HTML);
}

void routeScan() {
  scanWiFi();
  String json = "[";
  for (uint8_t i = 0; i < scanCount; i++) {
    if (i > 0) json += ",";
    json += "{\"ssid\":\"";
    json += scanSSID[i];
    json += "\",\"rssi\":";
    json += scanRSSI[i];
    json += "}";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void routeSaveWifi() {
  noteUserActivity();
  const String ssid = server.arg("ssid");
  const String pass = server.arg("pass");
  if (ssid.length() == 0) {
    server.send(400, "application/json", "{\"ok\":0,\"error\":\"missing ssid\"}");
    return;
  }

  saveConfig(ssid, pass);
  server.send(200, "application/json", "{\"ok\":1}");
  rebootPending = true;
  clearWifiPending = false;
  pendingRestartAt = millis() + 800;
}

void routeWifiReset() {
  noteUserActivity();
  server.send(200, "application/json", "{\"ok\":1}");
  rebootPending = true;
  clearWifiPending = true;
  pendingRestartAt = millis() + 800;
}

void routeReboot() {
  noteUserActivity();
  server.send(200, "application/json", "{\"ok\":1}");
  rebootPending = true;
  clearWifiPending = false;
  pendingRestartAt = millis() + 800;
}

void routeCmd() {
  noteUserActivity();
  if (!server.hasArg("k") || server.arg("k").isEmpty()) {
    server.send(400, "application/json", "{\"e\":1}"); return;
  }
  if (server.hasArg("bg")) {
    animBgColor = hexToRgb565(server.arg("bg"));
  } else {
    animBgColor = C_ORANGE;
  }
  drawBgColor = animBgColor;
  const String raw = server.arg("k");
  const String cmd = normalizeCommandId(raw);
  const char c = cmd[0];

  if (termMode) {
    if (c == 'q') { termMode = false; drawCodeView(); }
    server.send(200, "application/json", "{\"ok\":1}"); return;
  }

  if (cmd.length() == 1) {
    server.send(200, "application/json", "{\"ok\":1}");
    switch (c) {
      case 'w': currentView = VIEW_EYES_NORMAL; animNormalEyes(); break;
      case 's': currentView = VIEW_EYES_SQUISH; animSquishEyes(); break;
      case 'd':
        clearAiMode();
        currentView = VIEW_CODE; drawCodeView();
        termMode = true; termClear(); termFullRedraw(); break;
      case 'a':
        currentView = VIEW_EYES_NORMAL;
        animLogoReveal();
        break;
    }
    return;
  }

  if (cmd == "ai_session_start") startAiMode(AI_MODE_SESSION_START);
  else if (cmd == "ai_thinking") startAiMode(AI_MODE_THINKING);
  else if (cmd == "ai_wait_auth") startAiMode(AI_MODE_WAIT_AUTH);
  else if (cmd == "ai_executing") startAiMode(AI_MODE_EXECUTING);
  else if (cmd == "ai_done") startAiMode(AI_MODE_DONE);
  else if (cmd == "weather") {
    clearAiMode();
    drawWeatherView();
    if (!weather.valid || millis() - lastWeatherFetchAt > 5UL * 60UL * 1000UL) {
      weatherRefreshPending = true;
    }
  }
  else {
    server.send(404, "application/json", "{\"ok\":0,\"error\":\"unknown command\"}");
    return;
  }

  server.send(200, "application/json", "{\"ok\":1}");
}

void routeChar() {
  noteUserActivity();
  if (!termMode) { server.send(200, "application/json", "{\"ok\":1}"); return; }
  const String val = server.arg("c");
  if (val.length() > 0) termAddChar(val[0]);
  server.send(200, "application/json", "{\"ok\":1}");
}

void routeSpeed() {
  noteUserActivity();
  if (server.hasArg("v")) animSpeed = constrain(server.arg("v").toInt(), 1, 3);
  server.send(200, "application/json", "{\"ok\":1}");
}

// /redraw?bg=hex — set animBg and immediately redraw current view
void routeRedraw() {
  noteUserActivity();
  if (server.hasArg("bg")) {
    animBgColor = hexToRgb565(server.arg("bg"));
    drawBgColor = animBgColor;
  }
  switch (currentView) {
    case VIEW_EYES_NORMAL:
      if (aiMode != AI_MODE_NONE) {
        drawAiModeStatic(aiMode);
        drawAiFrame(aiMode, aiFrameIndex);
      } else {
        drawNormalEyes();
      }
      break;
    case VIEW_EYES_SQUISH: drawSquishEyes(); break;
    case VIEW_CODE:        drawCodeView();   break;
    case VIEW_DRAW:        tft.fillScreen(drawBgColor); break;
    case VIEW_WEATHER:     drawWeatherView(); break;
  }
  server.send(200, "application/json", "{\"ok\":1}");
}

void routeCanvas() {
  noteUserActivity();
  const bool on = server.hasArg("on") && server.arg("on") == "1";
  if (on) { clearAiMode(); currentView = VIEW_DRAW; tft.fillScreen(drawBgColor); }
  server.send(200, "application/json", "{\"ok\":1}");
}

void routeDrawClear() {
  noteUserActivity();
  const String bg = server.hasArg("bg") ? server.arg("bg") : "#da1100";
  drawBgColor = hexToRgb565(bg);
  animBgColor = drawBgColor;  // keep in sync
  clearAiMode();
  currentView = VIEW_DRAW; termMode = false;
  tft.fillScreen(drawBgColor);
  server.send(200, "application/json", "{\"ok\":1}");
}

void routeDrawStroke() {
  noteUserActivity();
  if (!server.hasArg("pts") || !server.hasArg("pen")) {
    server.send(200, "application/json", "{\"ok\":1}"); return;
  }
  const uint16_t color = hexToRgb565(server.arg("pen"));
  const String   data  = server.arg("pts");
  clearAiMode();
  currentView = VIEW_DRAW;

  struct Pt { int16_t x, y; };
  Pt prev = {-1, -1};
  int start = 0;
  while (start < (int)data.length()) {
    int semi = data.indexOf(';', start);
    if (semi == -1) semi = data.length();
    String entry = data.substring(start, semi);
    const int comma = entry.indexOf(',');
    if (comma > 0) {
      const int16_t x = entry.substring(0, comma).toInt();
      const int16_t y = entry.substring(comma + 1).toInt();
      if (prev.x >= 0) {
        tft.drawLine(prev.x, prev.y, x, y, color);
        tft.drawLine(prev.x + 1, prev.y, x + 1, y, color);
        tft.drawLine(prev.x, prev.y + 1, x, y + 1, color);
      } else {
        tft.fillCircle(x, y, 2, color);
      }
      prev = {x, y};
    }
    start = semi + 1;
  }
  server.send(200, "application/json", "{\"ok\":1}");
}

void routeBacklight() {
  noteUserActivity(false);
  setBacklight(server.hasArg("on") && server.arg("on") == "1");
  server.send(200, "application/json", "{\"ok\":1}");
}

// ── Weather 配置持久化 ────────────────────────────────────────
void loadWeatherConfig() {
  preferences.begin("clawd", true);
  weatherLat     = preferences.getFloat("wlat", 31.2304f);
  weatherLon     = preferences.getFloat("wlon", 121.4737f);
  weatherCity    = preferences.getString("wcity", "Shanghai");
  autoClaudeView = preferences.getBool("autocv", true);
  preferences.end();
}

void saveWeatherConfig() {
  preferences.begin("clawd", false);
  preferences.putFloat("wlat", weatherLat);
  preferences.putFloat("wlon", weatherLon);
  preferences.putString("wcity", weatherCity);
  preferences.putBool("autocv", autoClaudeView);
  preferences.end();
}

// /weather —— 切到天气视图并触发刷新
void routeWeather() {
  noteUserActivity();
  clearAiMode();
  drawWeatherView();
  weatherRefreshPending = true;
  server.send(200, "application/json", "{\"ok\":1}");
}

// /weather/auto?on=0|1 —— 是否允许 Claude 事件打断天气视图
void routeWeatherAuto() {
  noteUserActivity();
  if (server.hasArg("on")) {
    autoClaudeView = (server.arg("on") == "1");
    saveWeatherConfig();
  }
  server.send(200, "application/json", String("{\"ok\":1,\"auto\":") +
              (autoClaudeView ? "true" : "false") + "}");
}

// /weather/city?lat=..&lon=..&name=.. —— 设置城市坐标并持久化
void routeWeatherCity() {
  noteUserActivity();
  if (server.hasArg("lat")) weatherLat = server.arg("lat").toFloat();
  if (server.hasArg("lon")) weatherLon = server.arg("lon").toFloat();
  if (server.hasArg("name") && !server.arg("name").isEmpty()) {
    weatherCity = server.arg("name");
  }
  saveWeatherConfig();
  weather.valid = false;
  weatherRefreshPending = true;
  if (currentView == VIEW_WEATHER) drawWeatherView();
  server.send(200, "application/json", "{\"ok\":1}");
}

// /sys?l1=..&l2=.. —— 外部推送两行系统状态（如 RK3588 性能）
void routeSys() {
  noteUserActivity();
  if (server.hasArg("l1")) sysLine1 = server.arg("l1");
  if (server.hasArg("l2")) sysLine2 = server.arg("l2");
  if (currentView == VIEW_WEATHER) drawSysLines();
  server.send(200, "application/json", "{\"ok\":1}");
}

// Convert RGB565 back to #RRGGBB for state endpoint
String rgb565ToHex(uint16_t c) {
  uint8_t r = ((c >> 11) & 0x1F) << 3;
  uint8_t g = ((c >> 5)  & 0x3F) << 2;
  uint8_t b = (c & 0x1F) << 3;
  char buf[8];
  snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
  return String(buf);
}

void routeState() {
  String j = "{\"view\":"; j += currentView;
  j += ",\"busy\":";   j += (busy || weatherFetching) ? "true" : "false";
  j += ",\"term\":";   j += termMode    ? "true" : "false";
  j += ",\"bl\":";     j += backlightOn ? "true" : "false";
  j += ",\"speed\":";  j += animSpeed;
  j += ",\"setup\":";  j += inSetupMode ? "true" : "false";
  j += ",\"ai_mode\":"; j += aiMode;
  j += ",\"auto_claude\":"; j += autoClaudeView ? "true" : "false";
  j += ",\"weather_valid\":"; j += weather.valid ? "true" : "false";
  j += ",\"weather_city\":\""; j += weatherCity; j += "\"";
  j += ",\"ai_mode_name\":\"";
  switch (aiMode) {
    case AI_MODE_SESSION_START: j += "ai_session_start"; break;
    case AI_MODE_THINKING:      j += "ai_thinking"; break;
    case AI_MODE_WAIT_AUTH:     j += "ai_wait_auth"; break;
    case AI_MODE_EXECUTING:     j += "ai_executing"; break;
    case AI_MODE_DONE:          j += "ai_done"; break;
    default:                    j += "none"; break;
  }
  j += "\"";
  j += "}";
  server.send(200, "application/json", j);
}

void routeNotFound() { server.send(404, "text/plain", "not found"); }

// ═════════════════════════════════════════════════════════════
//  SETUP
// ═════════════════════════════════════════════════════════════

void setup() {
  Serial.begin(115200);
  delay(100);

  pinMode(TFT_BLK, OUTPUT);
  setBacklight(true);

  SPI.begin(8, -1, 10, TFT_CS);   // SCK=8, MOSI=10
  tft.init(240, 240);
  tft.setSPISpeed(40000000);
  tft.setRotation(1);
  initColours();
  lastUserActivityAt = millis();

  // ── Boot splash ────────────────────────────────────────────
  tft.fillScreen(animBgColor);
  tft.setTextColor(C_WHITE); tft.setTextSize(3);
  tft.setCursor(DISP_W / 2 - 54, DISP_H / 2 - 22); tft.print("Clawd");
  tft.setCursor(DISP_W / 2 - 54, DISP_H / 2 + 14); tft.print("Mochi");
  delay(1200);

  // ── Logo shown once at startup ─────────────────────────────
  animLogoReveal();

  loadWeatherConfig();
  const bool hasConfig = loadConfig();
  if (hasConfig) {
    showConnectingScreen();
    if (tryConnectWiFi()) {
      inSetupMode = false;
      showConnectedScreen();
      delay(2500);
    } else {
      inSetupMode = true;
    }
  } else {
    inSetupMode = true;
  }

  if (inSetupMode) {
    WiFi.disconnect(true, true);
    delay(200);
    WiFi.mode(WIFI_AP_STA);
    esp_wifi_set_max_tx_power(WIFI_TX_POWER_DBM * 4);
    WiFi.softAP(SETUP_AP_SSID);
    showSetupScreen();
  }

  // ── Register routes ────────────────────────────────────────
  server.on("/",            HTTP_GET, routeRoot);
  server.on("/wifi",        HTTP_GET, routeWifiPage);
  server.on("/scan",        HTTP_GET, routeScan);
  server.on("/save",        HTTP_GET, routeSaveWifi);
  server.on("/wifi/reset",  HTTP_POST, routeWifiReset);
  server.on("/reboot",      HTTP_GET, routeReboot);
  server.on("/cmd",         HTTP_GET, routeCmd);
  server.on("/char",        HTTP_GET, routeChar);
  server.on("/speed",       HTTP_GET, routeSpeed);
  server.on("/redraw",      HTTP_GET, routeRedraw);
  server.on("/canvas",      HTTP_GET, routeCanvas);
  server.on("/draw/clear",  HTTP_GET, routeDrawClear);
  server.on("/draw/stroke", HTTP_GET, routeDrawStroke);
  server.on("/backlight",   HTTP_GET, routeBacklight);
  server.on("/weather",     HTTP_GET, routeWeather);
  server.on("/weather/auto", HTTP_GET, routeWeatherAuto);
  server.on("/weather/city", HTTP_GET, routeWeatherCity);
  server.on("/sys",         HTTP_GET, routeSys);
  server.on("/state",       HTTP_GET, routeState);
  server.onNotFound(routeNotFound);
  server.begin();

  if (!inSetupMode) {
    // 默认启动进入天气 + 性能监测视图
    weatherRefreshPending = true;
    drawWeatherView();
  }
}

// ═════════════════════════════════════════════════════════════
//  LOOP
// ═════════════════════════════════════════════════════════════

void loop() {
  server.handleClient();

  if (rebootPending && millis() >= pendingRestartAt) {
    if (clearWifiPending) clearConfig();
    delay(100);
    ESP.restart();
  }

  const unsigned long now = millis();
  if (backlightOn && now - lastUserActivityAt >= SCREEN_IDLE_TIMEOUT_MS) {
    setBacklight(false);
  }

  // 天气：按需 / 定时刷新（阻塞最长 ~5s，期间 /state 返回 busy）
  if (!weatherFetching && WiFi.status() == WL_CONNECTED) {
    bool needFetch = weatherRefreshPending;
    if (!weather.valid) {
      if (lastWeatherFetchAt == 0 || now - lastWeatherFetchAt >= WEATHER_RETRY_MS) needFetch = true;
    } else if (now - lastWeatherFetchAt >= WEATHER_REFRESH_MS) {
      needFetch = true;
    }
    if (needFetch) {
      weatherRefreshPending = false;
      weatherFetching = true;
      fetchWeather();
      weatherFetching = false;
      lastWeatherFetchAt = millis();
      if (currentView == VIEW_WEATHER) drawWeatherView();
    }
  }

  if (currentView == VIEW_EYES_NORMAL && aiMode != AI_MODE_NONE && !busy) {
    if (now - aiLastStateAt >= AI_MODE_IDLE_TIMEOUT_MS) {
      clearAiMode();
      drawNormalEyes();
      return;
    }
    if (now - aiLastFrameAt >= (unsigned long)getAiFrameDelayMs(aiMode)) {
      const uint8_t frameCount = getAiFrameCount(aiMode);
      if (frameCount > 0) {
        aiFrameIndex = (aiFrameIndex + 1) % frameCount;
        aiLastFrameAt = now;
        drawAiFrame(aiMode, aiFrameIndex);
      }
    }
  }

  // 天气视图下的 Claude 状态：10 分钟超时自动清除
  if (currentView == VIEW_WEATHER && aiMode != AI_MODE_NONE && !busy &&
      now - aiLastStateAt >= AI_MODE_IDLE_TIMEOUT_MS) {
    clearAiMode();
    drawWeatherAiStatus();
  }
}
