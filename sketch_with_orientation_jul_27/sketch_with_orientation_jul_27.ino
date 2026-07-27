#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include <WiFi.h>
#include <FS.h>
using fs::FS;
#include <WebServer.h>
#include <esp_now.h>
#include <XPT2046_Touchscreen.h>

// ==========================================
// PIN CONFIGURATION & HARDWARE SETTINGS
// ==========================================
#define PIN_KEY     13  // Dedicated Morse Key
#define PIN_RGB_R   14
#define PIN_RGB_G   32
#define PIN_RGB_B   26
#define PIN_UP      PIN_RGB_R
#define PIN_DOWN    PIN_RGB_G
#define PIN_SELECT  PIN_RGB_B
#define PIN_BACK    25
#define PIN_BUZZER  33  // Temporarily unused, safely defined
#define USE_PHYSICAL_NAV_BUTTONS 0
#define RGB_COMMON_ANODE 1
#define RGB_MAX_BRIGHTNESS 120

// Display SPI Pins (Shared Bus)
#define SPI_SCK     18
#define SPI_MISO    19
#define SPI_MOSI    23

// Touch Controller Pins
#define PIN_TOUCH_CS 15  // Fixed assignment
// Touch IRQ is intentionally not used. This firmware polls the XPT2046.

// TFT control pin used only to keep the display deselected during touch reads.
#define PIN_TFT_CS   5

// ==========================================
// CONSTANTS & SETTINGS
// ==========================================
#define BUTTON_DEBOUNCE_MS   50
#define BUTTON_HOLD_MS       500
#define BUTTON_REPEAT_MS     150
#define BACK_LONG_PRESS_MS   2000

#define MAX_TEXT_BUFFER      256
#define MAX_MORSE_BUFFER     16
#define MAX_INBOX            10
#define SCREEN_W             240
#define SCREEN_H             320
#define TOUCH_PRESSURE_MIN   180
#define TOUCH_CAL_VERSION    2
#define THEME_COUNT          6

#define HOME_MENU_Y          22
#define HOME_MENU_H          18
#define HOME_MENU_STEP       20
#define HOME_VISIBLE_ITEMS   12
#define HOME_SCROLL_Y        274

#define SETTINGS_MENU_Y      26
#define SETTINGS_MENU_STEP   24
#define SETTINGS_MENU_H      22

#define SPACE_ENEMY_COUNT    5
#define SPACE_SHOT_COUNT     5
#define DK_BARREL_COUNT      4
#define PAC_COLS             15
#define PAC_ROWS             15
#define PAC_GHOST_COUNT      3

#define WEB_AP_SSID          "MorseStation"
#define WEB_AP_PASS          "morse1234"

// ==========================================
// ENUMS
// ==========================================
enum AppState {
    STATE_BOOT, STATE_HOME, STATE_LEARN, STATE_PRACTICE, 
    STATE_TRANSLATE, STATE_TEXT_TO_MORSE, STATE_SEND, 
    STATE_RECEIVE, STATE_STATISTICS, STATE_FLAPPY, STATE_2048, STATE_SIMON,
    STATE_SPACE_FIGHTER, STATE_DONKEY_KONG, STATE_PACMAN,
    STATE_WEB_MORSE, STATE_RGB_PLAY, STATE_SETTINGS, STATE_GAME_SETTINGS,
    STATE_ABOUT, STATE_CALIBRATE
};

enum GameDirection : uint8_t {
    GAME_RIGHT, GAME_DOWN, GAME_LEFT, GAME_UP, GAME_NONE = 255
};

enum QuizDifficulty { QUIZ_EASY, QUIZ_MEDIUM, QUIZ_HARD };

enum SettingsItem {
    SET_THEME, SET_BRIGHTNESS, SET_ORIENTATION, SET_WPM, SET_SOUND, SET_LED, 
    SET_STATION_ID, SET_GAME_DIFFICULTY, SET_RESET_STATS, SET_FACTORY_RESET, SET_COUNT
};

enum GameSettingItem : uint8_t {
    GAME_FLAPPY, GAME_2048, GAME_SIMON, GAME_SPACE,
    GAME_DONKEY, GAME_PACMAN, GAME_SETTING_COUNT
};

enum CommsStatus {
    COMMS_DISABLED, COMMS_READY, COMMS_SENDING, COMMS_RECEIVING, COMMS_ERROR
};

// ==========================================
// STRUCTS
// ==========================================
struct MorseMapping { char ch; const char* code; };

struct DeviceStats {
    uint32_t charsTyped;
    uint32_t accuracySum;
    uint32_t accuracyCount;
    uint32_t practiceTimeSec;
    uint32_t fastestWPM;
    uint32_t longestSessionSec;
    uint32_t flappyHighScore;
    uint32_t game2048HighScore;
    uint32_t simonHighScore;
    uint32_t spaceHighScore;
    uint32_t donkeyHighScore;
    uint32_t pacmanHighScore;
};

struct ButtonState {
    uint8_t pin;
    bool state;
    bool lastState;
    uint32_t lastDebounceTime;
    uint32_t pressStartTime;
    bool holdTriggered;
    bool longPressTriggered;
    uint32_t lastRepeatTime;
    bool pressed;
    bool repeated;
    bool released;
    bool longPressed;
};

struct MessagePacket {
    char senderID[12];
    char text[64];
    uint32_t timestamp;
};

struct InboxMessage {
    MessagePacket packet;
    bool isRead;
};

struct TouchCalibration {
    uint16_t xMin, yMin, xMax, yMax;
    bool swapXY;
    bool invertX;
    bool invertY;
    bool valid;
};

struct RawTouchPoint {
    int32_t x;
    int32_t y;
    int32_t z;
};

// Existing screens use a stable 240x320 logical canvas. This adapter maps that
// canvas to either the portrait display or the full 320x240 landscape display.
class AdaptiveTFT {
public:
    void init() { display.init(); }

    void setUiOrientation(bool landscape) {
        landscapeMode = landscape;
        display.setRotation(landscape ? 1 : 0);
    }

    bool isLandscape() const { return landscapeMode; }

    void fillScreen(uint32_t color) { display.fillScreen(color); }
    void setTextColor(uint16_t color) { display.setTextColor(color); }
    void setTextColor(uint16_t color, uint16_t background) { display.setTextColor(color, background); }
    void setTextDatum(uint8_t datum) { display.setTextDatum(datum); }
    uint16_t color565(uint8_t r, uint8_t g, uint8_t b) { return display.color565(r, g, b); }

    void drawPixel(int32_t x, int32_t y, uint32_t color) {
        display.drawPixel(mapX(x), mapY(y), color);
    }

    void drawLine(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color) {
        display.drawLine(mapX(x1), mapY(y1), mapX(x2), mapY(y2), color);
    }

    void drawFastHLine(int32_t x, int32_t y, int32_t w, uint32_t color) {
        display.drawFastHLine(mapX(x), mapY(y), mapW(x, w), color);
    }

    void drawFastVLine(int32_t x, int32_t y, int32_t h, uint32_t color) {
        display.drawFastVLine(mapX(x), mapY(y), mapH(y, h), color);
    }

    void fillRect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
        display.fillRect(mapX(x), mapY(y), mapW(x, w), mapH(y, h), color);
    }

    void drawRect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
        display.drawRect(mapX(x), mapY(y), mapW(x, w), mapH(y, h), color);
    }

    void drawCircle(int32_t x, int32_t y, int32_t r, uint32_t color) {
        display.drawCircle(mapX(x), mapY(y), mapRadius(r), color);
    }

    void fillCircle(int32_t x, int32_t y, int32_t r, uint32_t color) {
        display.fillCircle(mapX(x), mapY(y), mapRadius(r), color);
    }

    void fillTriangle(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                      int32_t x3, int32_t y3, uint32_t color) {
        display.fillTriangle(mapX(x1), mapY(y1), mapX(x2), mapY(y2),
                             mapX(x3), mapY(y3), color);
    }

    int16_t drawString(const char *text, int32_t x, int32_t y, uint8_t font) {
        return display.drawString(text, mapX(x), mapY(y), font);
    }

    int16_t drawString(const char *text, int32_t x, int32_t y) {
        return display.drawString(text, mapX(x), mapY(y));
    }

    int16_t drawString(const String &text, int32_t x, int32_t y, uint8_t font) {
        return display.drawString(text, mapX(x), mapY(y), font);
    }

    int16_t drawString(const String &text, int32_t x, int32_t y) {
        return display.drawString(text, mapX(x), mapY(y));
    }

private:
    TFT_eSPI display;
    bool landscapeMode = false;

    int32_t mapX(int32_t x) const {
        return landscapeMode ? (x * 320L) / SCREEN_W : x;
    }

    int32_t mapY(int32_t y) const {
        return landscapeMode ? (y * 240L) / SCREEN_H : y;
    }

    int32_t mapW(int32_t x, int32_t w) const {
        if(!landscapeMode) return w;
        int32_t scaled = mapX(x + w) - mapX(x);
        return w > 0 ? max(1L, scaled) : scaled;
    }

    int32_t mapH(int32_t y, int32_t h) const {
        if(!landscapeMode) return h;
        int32_t scaled = mapY(y + h) - mapY(y);
        return h > 0 ? max(1L, scaled) : scaled;
    }

    int32_t mapRadius(int32_t radius) const {
        if(!landscapeMode) return radius;
        return radius > 0 ? max(1L, (radius * 3L) / 4L) : radius;
    }
};

struct SpaceEnemy {
    int16_t x;
    int16_t y;
    bool active;
};

struct SpaceShot {
    int16_t x;
    int16_t y;
    bool active;
};

struct DonkeyBarrel {
    int16_t x;
    uint8_t level;
    bool active;
};

struct PacGhost {
    uint8_t x;
    uint8_t y;
    uint8_t direction;
    uint16_t color;
};

// ==========================================
// GLOBALS
// ==========================================
AdaptiveTFT tft;
XPT2046_Touchscreen ts(15);
Preferences prefs;
WebServer webServer(80);
DeviceStats stats;
TouchCalibration tCal;

AppState currentState = STATE_BOOT;
AppState previousState = STATE_HOME;

uint16_t clrBg = TFT_BLACK;
uint16_t clrFg = TFT_GREEN;
uint16_t clrHl = TFT_WHITE;
uint16_t clrPanel = TFT_BLACK;
uint16_t clrPanelBorder = TFT_GREEN;
uint16_t clrButton = TFT_BLACK;
uint16_t clrButtonText = TFT_GREEN;
uint16_t clrSelected = TFT_GREEN;
uint16_t clrSelectedText = TFT_BLACK;
uint16_t clrStatus = TFT_GREEN;
uint16_t clrStatusText = TFT_BLACK;
uint16_t clrShine = TFT_WHITE;
uint16_t clrShadow = TFT_DARKGREY;
uint16_t clrAccent = TFT_GREEN;
bool themeBeveled = false;

int configTheme = 0; 
int configBrightness = 255;
bool configLandscape = false;
int configWPM = 15;
bool configSound = true;
bool configLed = true;

int configStationIDIdx = 0; 
const char* stationIDList[] = {"Alpha", "Bravo", "Charlie", "Delta", "Echo", "Station 1", "Station 2"};
const int STATION_ID_COUNT = 7;

// Note: btnKey was removed from this array to strictly isolate it from UI navigation
ButtonState btnUp = {PIN_UP, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnDown = {PIN_DOWN, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnSelect = {PIN_SELECT, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnBack = {PIN_BACK, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};

int menuIndex = 0;
int menuOffset = 0;
const char* const menuNames[] = {
    "Learn", "Practice", "Translate", "Text to Morse", 
    "Send", "Inbox", "Statistics", "Flappy", "2048", "Simon",
    "Space Fighter", "Donkey Kong", "Pac-Man", "Web Morse", "RGB Play", "Settings", "About"
};
const AppState menuStates[] = {
    STATE_LEARN, STATE_PRACTICE, STATE_TRANSLATE, STATE_TEXT_TO_MORSE,
    STATE_SEND, STATE_RECEIVE, STATE_STATISTICS, STATE_FLAPPY, STATE_2048, STATE_SIMON,
    STATE_SPACE_FIGHTER, STATE_DONKEY_KONG, STATE_PACMAN,
    STATE_WEB_MORSE, STATE_RGB_PLAY, STATE_SETTINGS, STATE_ABOUT
};
const uint8_t MENU_ITEMS = sizeof(menuStates) / sizeof(menuStates[0]);
static_assert(sizeof(menuNames) / sizeof(menuNames[0]) == MENU_ITEMS, "Menu labels and states must match");

int settingsIndex = 0;
bool isEditingSetting = false;
uint8_t gameSettingsIndex = 0;
uint8_t gameDifficulty[GAME_SETTING_COUNT] = {1, 1, 1, 1, 1, 1};
uint8_t statsPage = 0;

char textBuffer[MAX_TEXT_BUFFER] = "";
char morseBuffer[MAX_MORSE_BUFFER] = "";
char webMorseBuffer[160] = "";
char webDecodedBuffer[96] = "";
uint8_t rgbPlayR = 120;
uint8_t rgbPlayG = 0;
uint8_t rgbPlayB = 120;

uint32_t sessionStartTime = 0;
bool uiDirty = true;
uint32_t cursorBlinkTime = 0;
bool cursorState = false;
uint32_t bootStartTime = 0;
int16_t bootProgress = -1;

// Morse Engine variables
uint32_t unitTimeMs = 80;
uint32_t keyPressTime = 0;
uint32_t keyReleaseTime = 0;
bool isTypingMorse = false;
bool pendingCharDecode = false;
bool pendingWordDecode = false;

// Sub-mode globals
int learnCharIndex = 0;
int ttmCharIndex = 0;
bool showLearnResult = false;
bool learnIsCorrect = false;

int quizState = 0; 
QuizDifficulty quizDiff = QUIZ_EASY;
int quizScore = 0;
int quizHighScore = 0;
char quizTargetWord[16] = "";
uint32_t quizTimer = 0;

bool isSending = false;
int sendTextIndex = 0;
int sendMorseIndex = 0;
uint32_t sendNextActionTime = 0;
bool sendIsMark = false;

// Inbox & Network globals
uint8_t broadcastAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
CommsStatus commsStatus = COMMS_DISABLED;
InboxMessage messageInbox[MAX_INBOX];
int inboxCount = 0;
bool newMsgNotification = false;
uint32_t notificationStartTime = 0;
int inboxMenuIndex = 0;
bool readingInboxMessage = false;
bool webReady = false;

// Touch tracking globals
bool touchWasPressed = false;
int32_t touchStartX = -1, touchStartY = -1;

// Flappy game globals
int16_t flappyY = 150;
int16_t flappyVel = 0;
int16_t flappyPipeX = SCREEN_W;
int16_t flappyGapY = 130;
uint16_t flappyScore = 0;
bool flappyGameOver = false;
uint32_t flappyLastFrame = 0;

// 2048 game globals
uint16_t game2048Board[4][4] = {{0}};
uint32_t game2048Score = 0;
bool game2048GameOver = false;

// Simon game globals
uint8_t simonSeq[32] = {0};
uint8_t simonLen = 0;
uint8_t simonInput = 0;
uint8_t simonFlashIndex = 0;
uint8_t simonFlashPad = 255;
bool simonShowing = false;
bool simonGameOver = false;
uint32_t simonNextAt = 0;

// Space Fighter globals
SpaceEnemy spaceEnemies[SPACE_ENEMY_COUNT] = {};
SpaceShot spaceShots[SPACE_SHOT_COUNT] = {};
int16_t spacePlayerX = SCREEN_W / 2;
int8_t spaceTouchDirection = 0;
uint16_t spaceScore = 0;
uint8_t spaceLives = 3;
bool spaceGameOver = false;
uint32_t spaceLastFrame = 0;
uint32_t spaceLastSpawn = 0;

// Donkey Kong globals
DonkeyBarrel donkeyBarrels[DK_BARREL_COUNT] = {};
int16_t donkeyPlayerX = 24;
int16_t donkeyPlayerY = 240;
int16_t donkeyJumpOffset = 0;
int8_t donkeyJumpVelocity = 0;
int8_t donkeyTouchDirection = 0;
uint8_t donkeyLevel = 0;
uint8_t donkeyRound = 1;
uint8_t donkeyLives = 3;
uint16_t donkeyScore = 0;
bool donkeyClimbing = false;
bool donkeyGameOver = false;
uint32_t donkeyLastFrame = 0;
uint32_t donkeyLastSpawn = 0;

// Pac-Man globals
char pacMaze[PAC_ROWS][PAC_COLS + 1] = {{0}};
PacGhost pacGhosts[PAC_GHOST_COUNT] = {};
uint8_t pacX = 1;
uint8_t pacY = 13;
uint8_t pacDirection = GAME_NONE;
uint8_t pacNextDirection = GAME_NONE;
uint8_t pacLives = 3;
uint8_t pacLevel = 1;
uint16_t pacPelletsLeft = 0;
uint32_t pacScore = 0;
uint32_t pacPoweredUntil = 0;
uint32_t pacLastFrame = 0;
uint32_t pacReadyAt = 0;
uint8_t pacGhostTick = 0;
bool pacGameOver = false;

// ==========================================
// MORSE TABLE
// ==========================================
const MorseMapping morseDict[] = {
    {'A', ".-"},   {'B', "-..."}, {'C', "-.-."}, {'D', "-.."},
    {'E', "."},    {'F', "..-."}, {'G', "--."},  {'H', "...."},
    {'I', ".."},   {'J', ".---"}, {'K', "-.-"},  {'L', ".-.."},
    {'M', "--"},   {'N', "-."},   {'O', "---"},  {'P', ".--."},
    {'Q', "--.-"}, {'R', ".-."},  {'S', "..."},  {'T', "-"},
    {'U', "..-"},  {'V', "...-"}, {'W', ".--"},  {'X', "-..-"},
    {'Y', "-.--"}, {'Z', "--.."},
    {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"},
    {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."},
    {'8', "---.."}, {'9', "----."},
    {'.', ".-.-.-"}, {',', "--..--"}, {'?', "..--.."}, {'/', "-..-."},
    {'=', "-...-"},  {'+', ".-.-."},  {'-', "-....-"}, {'@', ".--.-."},
    {'(', "-.--."},  {')', "-.--.-"}
};

const int MORSE_DICT_SIZE = sizeof(morseDict) / sizeof(morseDict[0]);
const char* wordsList[] = {"ALPHA", "BRAVO", "DELTA", "ECHO", "HELLO", "WORLD", "SOS", "MORSE", "RADIO", "SIGNAL"};
const int WORDS_LIST_SIZE = 10;

const char pacMazeTemplate[PAC_ROWS][PAC_COLS + 1] PROGMEM = {
    "###############",
    "#......#......#",
    "#.###..#..###.#",
    "#o#.........#o#",
    "#.#.###.###.#.#",
    "#...#.....#...#",
    "###.#.###.#.###",
    "....#.....#....",
    "###.#.###.#.###",
    "#...#.....#...#",
    "#.#.###.###.#.#",
    "#o#.........#o#",
    "#.###..#..###.#",
    "#......#......#",
    "###############"
};
const int8_t gameDx[4] = {1, 0, -1, 0};
const int8_t gameDy[4] = {0, 1, 0, -1};
const int16_t donkeyPlatformY[4] = {250, 194, 138, 82};
const int16_t donkeyLadderX[3] = {198, 42, 198};

// ==========================================
// PROTOTYPES
// ==========================================
void applyTheme();
void applyScreenOrientation();
void loadConfig();
void saveConfig();
void loadTouchCalibration();
void saveTouchCalibration();
void loadStats();
void saveStats();
void resetStats();
void factoryReset();
void changeState(AppState newState);
void drawStatusBar(const char* title);
void drawPanel(int x, int y, int w, int h);
void drawTouchButton(int x, int y, int w, int h, const char* label, bool inverted = false);
void flashButton(int x, int y, int w, int h, const char* label);
bool hit(int tx, int ty, int x, int y, int w, int h);
void requestRedraw();
void rgbBegin();
void setRgb(uint8_t r, uint8_t g, uint8_t b);
void applyStatusRgb();
uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b);
void drawRgbPlayApp();
void handleRgbPlayTap(int tx, int ty);
void setRgbPlay(uint8_t r, uint8_t g, uint8_t b);
void updateOutputs(bool active);
void processMorseInput();
void processTouchInput();
void handleTap(int tx, int ty);
void ensureMenuVisible();
void moveMenuSelection(int8_t delta);
uint8_t homeVisibleItems();
int homeMenuStep();
int homeMenuHeight();
const char* difficultyName(uint8_t difficulty);
void adjustGameDifficulty(uint8_t game, int8_t delta);
void runCalibration();
bool readTouchRaw(RawTouchPoint &point);
bool touchRawToScreen(const RawTouchPoint &raw, int32_t &screenX, int32_t &screenY);
void resetFlappy();
void flappyFlap();
void updateFlappy();
void drawFlappy();
void drawFlappyBird(int16_t x, int16_t y);
void reset2048();
void draw2048();
bool move2048(int8_t dx, int8_t dy);
void add2048Tile();
bool canMove2048();
void resetSimon();
void startSimonRound();
void updateSimon();
void drawSimon();
void handleSimonPad(uint8_t pad);
void resetSpaceFighter();
void spaceShoot();
void updateSpaceFighter();
void drawSpaceFighter();
void resetDonkeyKong();
void donkeyJump();
void donkeyClimb();
void updateDonkeyKong();
void drawDonkeyKong();
void resetPacman();
void setPacDirection(uint8_t direction);
void updatePacman();
void drawPacman();
const char* charToMorse(char c);
char morseToChar(const char* m);
void addCharToBuffer(char c);
void deleteLastChar();
void generateQuizTarget();
void initESPNow();
void initWebServer();
void handleWebRoot();
void handleWebStatus();
void handleWebSetText();
void handleWebSetMorse();
void handleWebClear();
void handleWebSend();
String jsonEscape(const char* src);
void decodePlainMorse(const char* morse, char* out, size_t outSize);
void drawWebMorseApp();
void broadcastMessage(const char* msg);

// ==========================================
// ESP-NOW CALLBACKS (CORE 3.0+ COMPATIBLE)
// ==========================================
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
void OnDataRecv(const esp_now_recv_info_t *info, const uint8_t *incomingData, int len) {
#else
void OnDataRecv(const uint8_t *mac_addr, const uint8_t *incomingData, int len) {
#endif
    if (len == sizeof(MessagePacket)) {
        if (inboxCount < MAX_INBOX) {
            memcpy(&messageInbox[inboxCount].packet, incomingData, sizeof(MessagePacket));
            messageInbox[inboxCount].packet.senderID[sizeof(messageInbox[inboxCount].packet.senderID) - 1] = '\0';
            messageInbox[inboxCount].packet.text[sizeof(messageInbox[inboxCount].packet.text) - 1] = '\0';
            messageInbox[inboxCount].isRead = false;
            inboxCount++;
        } else {
            for (int i = 1; i < MAX_INBOX; i++) {
                messageInbox[i - 1] = messageInbox[i];
            }
            memcpy(&messageInbox[MAX_INBOX - 1].packet, incomingData, sizeof(MessagePacket));
            messageInbox[MAX_INBOX - 1].packet.senderID[sizeof(messageInbox[MAX_INBOX - 1].packet.senderID) - 1] = '\0';
            messageInbox[MAX_INBOX - 1].packet.text[sizeof(messageInbox[MAX_INBOX - 1].packet.text) - 1] = '\0';
            messageInbox[MAX_INBOX - 1].isRead = false;
        }
        newMsgNotification = true;
        notificationStartTime = millis();
        commsStatus = COMMS_RECEIVING; 
        applyStatusRgb();
    }
}

void OnDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
    if (status == ESP_NOW_SEND_SUCCESS) {
        commsStatus = COMMS_READY;
    } else {
        commsStatus = COMMS_ERROR;
    }
    applyStatusRgb();
}

void initESPNow() {
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(WEB_AP_SSID, WEB_AP_PASS);
    if (esp_now_init() != ESP_OK) { commsStatus = COMMS_ERROR; applyStatusRgb(); return; }
    
    // Core 3.0 requires strict casting for custom signatures
    esp_now_register_recv_cb(OnDataRecv);
    esp_now_register_send_cb((esp_now_send_cb_t)OnDataSent);
    commsStatus = COMMS_READY;
    applyStatusRgb();
}

// ==========================================
// CORE HARDWARE FUNCTIONS
// ==========================================
void setup() {
    Serial.begin(115200);

#if USE_PHYSICAL_NAV_BUTTONS
    pinMode(PIN_UP, INPUT_PULLUP);
    pinMode(PIN_DOWN, INPUT_PULLUP);
    pinMode(PIN_SELECT, INPUT_PULLUP);
    pinMode(PIN_BACK, INPUT_PULLUP);
#else
    pinMode(PIN_BACK, INPUT_PULLUP);
#endif
    pinMode(PIN_KEY, INPUT_PULLUP);
    pinMode(PIN_TFT_CS, OUTPUT);
    pinMode(PIN_TOUCH_CS, OUTPUT);
    
    pinMode(PIN_BUZZER, OUTPUT);
    rgbBegin();
    digitalWrite(PIN_TFT_CS, HIGH);
    digitalWrite(PIN_TOUCH_CS, HIGH);
    digitalWrite(PIN_BUZZER, LOW);

    // Initialize Shared SPI Bus explicitly for both modules
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
    
    // TFT Init and saved screen orientation
    tft.init();
    loadConfig();
    tft.setUiOrientation(configLandscape);
    
    // Pass the initialized SPI bus to the touch screen
    ts.begin(SPI);
    ts.setRotation(configLandscape ? 1 : 0);

    loadStats();
    loadTouchCalibration();

    unitTimeMs = 1200 / configWPM;
    initESPNow();
    initWebServer();
    
    if(!tCal.valid) changeState(STATE_CALIBRATE);
    else changeState(STATE_BOOT);
}

void loop() {
    uint32_t now = millis();
    if(webReady) {
        webServer.handleClient();
    }

    ButtonState* buttons[] = {&btnUp, &btnDown, &btnSelect, &btnBack};
#if USE_PHYSICAL_NAV_BUTTONS
    // 1. Standard Hardware Buttons Polling
    for(int i = 0; i < 4; i++) {
        ButtonState* b = buttons[i];
        bool reading = digitalRead(b->pin);
        
        // Reset flags every frame, they will be overridden by Touch if active
        b->pressed = false; b->repeated = false; b->released = false; b->longPressed = false;
        
        if(reading != b->lastState) { b->lastDebounceTime = now; }
        
        if((now - b->lastDebounceTime) > BUTTON_DEBOUNCE_MS) {
            if(reading != b->state) {
                b->state = reading;
                if(b->state == LOW) {
                    b->pressed = true;
                    b->pressStartTime = now;
                    b->holdTriggered = false;
                    b->longPressTriggered = false;
                } else {
                    b->released = true;
                }
            }
        }
        
        if(b->state == LOW) {
            uint32_t duration = now - b->pressStartTime;
            if(!b->holdTriggered && duration >= BUTTON_HOLD_MS) {
                b->holdTriggered = true;
                b->repeated = true;
                b->lastRepeatTime = now;
            } else if(b->holdTriggered && (now - b->lastRepeatTime) >= BUTTON_REPEAT_MS) {
                b->repeated = true;
                b->lastRepeatTime = now;
            }
            if(b->pin == PIN_BACK && duration >= BACK_LONG_PRESS_MS && !b->longPressTriggered) {
                b->longPressTriggered = true;
                b->longPressed = true; 
            }
        }
        b->lastState = reading;
    }
#else
    // Navigation pins are used by the RGB LED in this build. Touch remains the UI input.
    for(int i = 0; i < 4; i++) {
        buttons[i]->pressed = false;
        buttons[i]->repeated = false;
        buttons[i]->released = false;
        buttons[i]->longPressed = false;
    }
#endif

    // 2. High-Speed Morse Engine (Isolated)
    processMorseInput();

    // 3. Touchscreen Processing (Injects virtual presses into ButtonState array)
    processTouchInput();

    // 4. Overrides
    if (commsStatus == COMMS_RECEIVING && (now - notificationStartTime > 1000)) {
        commsStatus = COMMS_READY;
        applyStatusRgb();
        requestRedraw();
    }
    if(btnBack.longPressed && currentState != STATE_HOME && currentState != STATE_BOOT && currentState != STATE_CALIBRATE) {
        changeState(STATE_HOME);
        return;
    }

    // 5. State Machine Render Loop
    switch(currentState) {
        
        case STATE_CALIBRATE: {
            runCalibration();
            return; 
        }

        case STATE_BOOT: {
            if(uiDirty) {
                tft.fillScreen(clrBg);
                tft.setTextColor(clrFg);
                tft.setTextDatum(MC_DATUM);
                tft.drawString("COMM TERMINAL", 120, 120, 4);
                tft.drawString("INIT SYSTEM...", 120, 160, 2);
                tft.drawRect(40, 200, 160, 15, clrFg);
                bootStartTime = now;
                bootProgress = 0;
                uiDirty = false;
            }
            int16_t progress = min(158, (int)((now - bootStartTime) * 158 / 640));
            if(progress > bootProgress) {
                tft.fillRect(41 + bootProgress, 201, progress - bootProgress, 13, clrFg);
                bootProgress = progress;
            }
            if(now - bootStartTime >= 800) {
                changeState(STATE_HOME);
                return;
            }
            break;
        }

        case STATE_HOME: {
            if(btnUp.pressed || btnUp.repeated) moveMenuSelection(-1);
            if(btnDown.pressed || btnDown.repeated) moveMenuSelection(1);
            if(btnSelect.pressed) {
                changeState(menuStates[menuIndex]);
                return;
            }
            if(uiDirty) {
                drawStatusBar("MAIN MENU");
                ensureMenuVisible();
                for(uint8_t row = 0; row < homeVisibleItems(); row++) {
                    uint8_t item = menuOffset + row;
                    if(item >= MENU_ITEMS) break;
                    drawTouchButton(10, HOME_MENU_Y + (row * homeMenuStep()), 220, homeMenuHeight(), menuNames[item], menuIndex == item);
                }
                drawTouchButton(10, HOME_SCROLL_Y, 105, 34, "UP");
                drawTouchButton(125, HOME_SCROLL_Y, 105, 34, "DOWN");
                uiDirty = false;
            }
            break;
        }

        case STATE_LEARN: {
            if(btnUp.pressed || btnUp.repeated) { learnCharIndex = (learnCharIndex - 1 + MORSE_DICT_SIZE) % MORSE_DICT_SIZE; showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnDown.pressed || btnDown.repeated) { learnCharIndex = (learnCharIndex + 1) % MORSE_DICT_SIZE; showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnSelect.pressed) { learnCharIndex = random(0, MORSE_DICT_SIZE); showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            
            if(pendingCharDecode) {
                pendingCharDecode = false;
                char decoded = morseToChar(morseBuffer);
                if(decoded == morseDict[learnCharIndex].ch) {
                    learnIsCorrect = true;
                    stats.accuracySum++;
                } else {
                    learnIsCorrect = false;
                }
                stats.accuracyCount++;
                stats.charsTyped++;
                showLearnResult = true;
                morseBuffer[0] = '\0';
                requestRedraw();
            }

            if(uiDirty) {
                drawStatusBar("LEARN MODE");
                tft.setTextDatum(MC_DATUM);
                char title[32];
                sprintf(title, "TARGET: %c", morseDict[learnCharIndex].ch);
                tft.drawString(title, 120, 60, 4);
                
                sprintf(title, "CODE: %s", morseDict[learnCharIndex].code);
                tft.drawString(title, 120, 100, 4);
                tft.drawString("YOUR INPUT:", 120, 140, 2);
                drawPanel(40, 160, 160, 40);
                tft.drawString(morseBuffer, 120, 180, 4);
                if(showLearnResult) {
                    tft.setTextColor(learnIsCorrect ? clrHl : clrFg);
                    tft.drawString(learnIsCorrect ? "CORRECT!" : "INCORRECT", 120, 230, 4);
                    tft.setTextColor(clrFg);
                }
                
                drawTouchButton(10, 275, 65, 35, "< PREV");
                drawTouchButton(85, 275, 70, 35, "RAND");
                drawTouchButton(165, 275, 65, 35, "NEXT >");
                uiDirty = false;
            }
            break;
        }

        case STATE_PRACTICE: {
            if(quizState == 0) {
                if(btnUp.pressed) { quizDiff = (QuizDifficulty)((quizDiff - 1 + 3) % 3); requestRedraw(); }
                if(btnDown.pressed) { quizDiff = (QuizDifficulty)((quizDiff + 1) % 3); requestRedraw(); }
                if(btnSelect.pressed) {
                    quizState = 1;
                    quizScore = 0;
                    quizTimer = now + 60000;
                    textBuffer[0] = '\0';
                    morseBuffer[0] = '\0';
                    pendingCharDecode = false;
                    pendingWordDecode = false;
                    generateQuizTarget();
                    requestRedraw();
                }
                if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            } else if(quizState == 1) {
                if(btnBack.pressed && !btnBack.longPressed) { quizState = 0; requestRedraw(); }
                
                if(pendingCharDecode) {
                    pendingCharDecode = false;
                    char decoded = morseToChar(morseBuffer);
                    if(decoded != '?') addCharToBuffer(decoded);
                    morseBuffer[0] = '\0';
                    requestRedraw();
                    if(quizDiff == QUIZ_EASY) {
                        if(textBuffer[0] == quizTargetWord[0]) {
                            quizScore++;
                            textBuffer[0] = '\0';
                            generateQuizTarget();
                            requestRedraw();
                        } else if (strlen(textBuffer) > 0) {
                            textBuffer[0] = '\0';
                            requestRedraw();
                        }
                    }
                }
                
                if(pendingWordDecode && quizDiff != QUIZ_EASY) {
                    pendingWordDecode = false;
                    if(strcmp(textBuffer, quizTargetWord) == 0) {
                        quizScore += strlen(quizTargetWord);
                        textBuffer[0] = '\0';
                        generateQuizTarget();
                    } else {
                        textBuffer[0] = '\0';
                    }
                    requestRedraw();
                }

                if(now > quizTimer) {
                    quizState = 2;
                    if(quizScore > quizHighScore) {
                        quizHighScore = quizScore;
                        saveStats();
                    }
                    requestRedraw();
                }
                if(now / 1000 != (now-1) / 1000) requestRedraw();
            } else if(quizState == 2) {
                if(btnSelect.pressed || btnBack.pressed) { quizState = 0; requestRedraw(); }
            }

            if(uiDirty) {
                drawStatusBar("QUIZ MODE");
                tft.setTextDatum(MC_DATUM);
                if(quizState == 0) {
                    tft.drawString("SELECT DIFFICULTY", 120, 50, 2);
                    drawTouchButton(30, 80, 180, 35, "EASY (CHARS)", quizDiff == QUIZ_EASY);
                    drawTouchButton(30, 125, 180, 35, "MEDIUM (WORDS)", quizDiff == QUIZ_MEDIUM);
                    drawTouchButton(30, 170, 180, 35, "HARD (MIXED)", quizDiff == QUIZ_HARD);
                    
                    char hs[32];
                    sprintf(hs, "HIGH SCORE: %d", quizHighScore);
                    tft.drawString(hs, 120, 230, 2);
                    drawTouchButton(40, 270, 160, 40, "START QUIZ");
                } else if(quizState == 1) {
                    char header[32];
                    sprintf(header, "SCORE: %d  TIME: %ds", quizScore, (int)((quizTimer - now)/1000));
                    tft.drawString(header, 120, 40, 2);
                    tft.drawString("TARGET:", 120, 90, 2);
                    tft.drawString(quizTargetWord, 120, 130, 4);
                    tft.drawString("INPUT:", 120, 190, 2);
                    
                    drawPanel(20, 210, 200, 40);
                    
                    char dispBuf[48];
                    snprintf(dispBuf, sizeof(dispBuf), "%.20s%.12s", textBuffer, morseBuffer);
                    tft.drawString(dispBuf, 120, 230, 4);
                    
                    drawTouchButton(60, 275, 120, 35, "QUIT");
                } else if(quizState == 2) {
                    tft.drawString("TIME UP!", 120, 100, 4);
                    char fs[32];
                    sprintf(fs, "SCORE: %d", quizScore);
                    tft.drawString(fs, 120, 160, 4);
                    drawTouchButton(40, 240, 160, 40, "CONTINUE");
                }
                uiDirty = false;
            }
            break;
        }

        case STATE_TRANSLATE: {
            if(btnBack.pressed && !btnBack.longPressed) {
                if (strlen(textBuffer) > 0) deleteLastChar();
                else changeState(STATE_HOME);
                requestRedraw();
            }
            
            if(pendingCharDecode) {
                pendingCharDecode = false;
                char decoded = morseToChar(morseBuffer);
                if(decoded != '?') {
                    addCharToBuffer(decoded);
                    stats.charsTyped++;
                }
                morseBuffer[0] = '\0';
                requestRedraw();
            }
            
            if(pendingWordDecode) {
                pendingWordDecode = false;
                addCharToBuffer(' ');
                requestRedraw();
            }
            
            if(now - cursorBlinkTime > 500) {
                cursorBlinkTime = now;
                cursorState = !cursorState;
                requestRedraw();
            }

            if(uiDirty) {
                drawStatusBar("TRANSLATE");
                tft.setTextDatum(TL_DATUM);
                tft.drawString("BUFFER:", 10, 30, 2);
                drawPanel(10, 50, 220, 140);
                
                String disp = String(textBuffer);
                if(cursorState) disp += "_";
                int cpl = 22; 
                int offset = 0;
                int row = 0;
                while(offset < disp.length() && row < 7) {
                    String sub = disp.substring(offset, offset + cpl);
                    tft.drawString(sub.c_str(), 15, 60 + (row * 18), 2);
                    offset += cpl;
                    row++;
                }
                
                tft.drawString("MORSE:", 10, 200, 2);
                drawPanel(10, 220, 220, 40);
                tft.drawString(morseBuffer, 15, 230, 4);
                
                drawTouchButton(10, 275, 105, 35, "BACKSPACE");
                drawTouchButton(125, 275, 105, 35, "CLEAR ALL");
                uiDirty = false;
            }
            break;
        }

        case STATE_RECEIVE: { 
            if (!readingInboxMessage) {
                if (btnUp.pressed || btnUp.repeated) { 
                    if (inboxCount > 0) { inboxMenuIndex = (inboxMenuIndex - 1 + inboxCount) % inboxCount; requestRedraw(); }
                }
                if (btnDown.pressed || btnDown.repeated) { 
                    if (inboxCount > 0) { inboxMenuIndex = (inboxMenuIndex + 1) % inboxCount; requestRedraw(); }
                }
                if (btnSelect.pressed && inboxCount > 0) {
                    readingInboxMessage = true;
                    messageInbox[inboxMenuIndex].isRead = true;
                    requestRedraw();
                }
                if (btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            } else {
                if (btnBack.pressed && !btnBack.longPressed) {
                    readingInboxMessage = false;
                    requestRedraw();
                }
            }

            if(uiDirty) {
                drawStatusBar("INBOX");
                tft.setTextDatum(TL_DATUM);

                if (inboxCount == 0) {
                    tft.setTextDatum(MC_DATUM);
                    tft.drawString("INBOX EMPTY", 120, 140, 2);
                    drawTouchButton(40, 270, 160, 35, "HOME");
                } else if (!readingInboxMessage) {
                    for (int i = 0; i < inboxCount; i++) {
                        char item[32];
                        snprintf(item, sizeof(item), "%c %.11s", messageInbox[i].isRead ? ' ' : '*', messageInbox[i].packet.senderID);
                        drawTouchButton(10, 30 + (i * 30), 220, 26, item, i == inboxMenuIndex);
                    }
                    drawTouchButton(40, 280, 160, 30, "HOME");
                } else {
                    tft.drawString("FROM:", 10, 35, 2);
                    tft.drawString(messageInbox[inboxMenuIndex].packet.senderID, 80, 35, 2);
                    tft.drawString("MSG:", 10, 60, 2);
                    drawPanel(10, 80, 220, 180);
                    
                    String disp = String(messageInbox[inboxMenuIndex].packet.text);
                    int cpl = 22; int offset = 0; int row = 0;
                    while(offset < disp.length() && row < 9) {
                        String sub = disp.substring(offset, offset + cpl);
                        tft.drawString(sub.c_str(), 15, 90 + (row * 18), 2);
                        offset += cpl; row++;
                    }
                    drawTouchButton(40, 275, 160, 35, "BACK TO LIST");
                }
                uiDirty = false;
            }
            break;
        }

        case STATE_TEXT_TO_MORSE: {
            if(btnUp.pressed || btnUp.repeated) { ttmCharIndex = (ttmCharIndex - 1 + MORSE_DICT_SIZE) % MORSE_DICT_SIZE; requestRedraw(); }
            if(btnDown.pressed || btnDown.repeated) { ttmCharIndex = (ttmCharIndex + 1) % MORSE_DICT_SIZE; requestRedraw(); }
            if(btnSelect.pressed) {
                if(!btnSelect.holdTriggered) { addCharToBuffer(morseDict[ttmCharIndex].ch); requestRedraw(); }
            }
            if(btnSelect.holdTriggered && strlen(textBuffer) > 0) {
                btnSelect.holdTriggered = false;
                changeState(STATE_SEND);
                return;
            }
            if(btnBack.pressed && !btnBack.longPressed) { 
                if (strlen(textBuffer) > 0) { deleteLastChar(); requestRedraw(); } 
                else { changeState(STATE_HOME); return; }
            }

            if(uiDirty) {
                drawStatusBar("TXT 2 MORSE");
                tft.setTextDatum(TL_DATUM);
                drawPanel(5, 25, 230, 85);
                
                String disp = String(textBuffer) + "_";
                int cpl = 23; int offset = 0;
                int row = 0;
                while(offset < disp.length() && row < 4) {
                    String sub = disp.substring(offset, offset + cpl);
                    tft.drawString(sub.c_str(), 10, 30 + (row * 18), 2);
                    offset += cpl; row++;
                }
                
                const char* qRows[] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
                const int rowLens[] = {10, 9, 7};
                const int rowY[] = {120, 154, 188};
                const int keyW = 22;
                const int keyH = 28;
                const int gap = 2;
                for(int r = 0; r < 3; r++) {
                    int startX = (SCREEN_W - (rowLens[r] * keyW + (rowLens[r] - 1) * gap)) / 2;
                    for(int col = 0; col < rowLens[r]; col++) {
                        int kx = startX + col * (keyW + gap);
                        char lbl[2] = {qRows[r][col], '\0'};
                        drawTouchButton(kx, rowY[r], keyW, keyH, lbl);
                    }
                }
                
                drawTouchButton(10, 224, 105, 30, "SPACE");
                drawTouchButton(125, 224, 105, 30, "DEL");
                drawTouchButton(10, 275, 105, 35, "SEND");
                drawTouchButton(125, 275, 105, 35, "EXIT");
                
                uiDirty = false;
            }
            break;
        }

        case STATE_SEND: {
            if(btnBack.pressed) {
                isSending = false;
                updateOutputs(false);
                if(previousState == STATE_TEXT_TO_MORSE) changeState(STATE_TEXT_TO_MORSE);
                else changeState(STATE_HOME);
                return;
            }
            if(btnSelect.pressed && !isSending && strlen(textBuffer) > 0) {
                broadcastMessage(textBuffer);
                isSending = true;
                sendTextIndex = 0;
                sendMorseIndex = 0;
                sendIsMark = false;
                sendNextActionTime = now;
                requestRedraw();
            }

            if(isSending && now >= sendNextActionTime) {
                if(sendTextIndex >= strlen(textBuffer)) {
                    isSending = false;
                    updateOutputs(false);
                    requestRedraw();
                } else {
                    char c = textBuffer[sendTextIndex];
                    if(c == ' ') {
                        updateOutputs(false);
                        sendNextActionTime = now + (7 * unitTimeMs);
                        sendTextIndex++;
                    } else {
                        const char* code = charToMorse(c);
                        if(code && sendMorseIndex < strlen(code)) {
                            if(!sendIsMark) {
                                sendIsMark = true;
                                updateOutputs(true);
                                char sym = code[sendMorseIndex];
                                sendNextActionTime = now + ((sym == '.') ? unitTimeMs : (3 * unitTimeMs));
                            } else {
                                sendIsMark = false;
                                updateOutputs(false);
                                sendMorseIndex++;
                                if(sendMorseIndex < strlen(code)) {
                                    sendNextActionTime = now + unitTimeMs;
                                } else {
                                    sendNextActionTime = now + (3 * unitTimeMs);
                                    sendMorseIndex = 0;
                                    sendTextIndex++;
                                }
                            }
                        } else {
                            sendTextIndex++;
                        }
                    }
                }
            }

            if(uiDirty) {
                drawStatusBar("SEND MODE");
                tft.setTextDatum(MC_DATUM);
                if(strlen(textBuffer) == 0) {
                    tft.drawString("BUFFER EMPTY", 120, 120, 4);
                    tft.drawString("TYPE IN TEXT TO MORSE", 120, 160, 2);
                    drawTouchButton(40, 240, 160, 40, "BACK");
                } else {
                    tft.drawString("TRANSMITTING:", 120, 40, 2);
                    drawPanel(10, 60, 220, 120);
                    tft.setTextDatum(TL_DATUM);
                    
                    int cpl = 22; int offset = 0; int row = 0;
                    String fullDisp = String(textBuffer);
                    while(offset < fullDisp.length() && row < 6) {
                        String sub = fullDisp.substring(offset, offset + cpl);
                        tft.drawString(sub.c_str(), 15, 70 + (row * 18), 2);
                        offset += cpl; row++;
                    }
                    tft.setTextDatum(MC_DATUM);
                    if(isSending) {
                        char stat[32];
                        sprintf(stat, "PROGRESS: %d/%d", sendTextIndex, (int)strlen(textBuffer));
                        tft.drawString(stat, 120, 200, 2);
                        tft.fillCircle(120, 240, 15, sendIsMark ? clrHl : clrBg);
                        tft.drawCircle(120, 240, 15, clrFg);
                        drawTouchButton(50, 275, 140, 35, "ABORT XMIT");
                    } else {
                        drawTouchButton(10, 275, 105, 35, "START XMIT");
                        drawTouchButton(125, 275, 105, 35, "CANCEL");
                    }
                }
                uiDirty = false;
            }
            break;
        }

        case STATE_STATISTICS: {
            if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            if(uiDirty) {
                drawStatusBar("STATISTICS");
                drawPanel(8, 28, 224, 224);
                tft.setTextDatum(TL_DATUM);
                tft.setTextColor(clrFg, clrBg);
                char buf[64];
                const int sy = 35;
                const int spacing = 31;

                if(statsPage == 0) {
                    sprintf(buf, "CHARS TYPED: %lu", (unsigned long)stats.charsTyped);
                    tft.drawString(buf, 15, sy, 2);
                    int acc = stats.accuracyCount > 0 ? (stats.accuracySum * 100 / stats.accuracyCount) : 0;
                    sprintf(buf, "ACCURACY: %d%%", acc);
                    tft.drawString(buf, 15, sy + spacing, 2);
                    sprintf(buf, "TIME: %lu min", (unsigned long)(stats.practiceTimeSec / 60));
                    tft.drawString(buf, 15, sy + spacing * 2, 2);
                    sprintf(buf, "FASTEST WPM: %lu", (unsigned long)stats.fastestWPM);
                    tft.drawString(buf, 15, sy + spacing * 3, 2);
                    sprintf(buf, "LONG SESSION: %lum", (unsigned long)(stats.longestSessionSec / 60));
                    tft.drawString(buf, 15, sy + spacing * 4, 2);
                } else {
                    const char* labels[] = {"QUIZ", "FLAPPY", "2048", "SIMON", "SPACE", "DONKEY", "PAC-MAN"};
                    uint32_t scores[] = {
                        (uint32_t)quizHighScore, stats.flappyHighScore, stats.game2048HighScore,
                        stats.simonHighScore, stats.spaceHighScore, stats.donkeyHighScore, stats.pacmanHighScore
                    };
                    for(uint8_t i = 0; i < 7; i++) {
                        sprintf(buf, "%s BEST: %lu", labels[i], (unsigned long)scores[i]);
                        tft.drawString(buf, 15, sy + i * spacing, 2);
                    }
                }

                drawTouchButton(10, 274, 105, 34, "HOME");
                drawTouchButton(125, 274, 105, 34, statsPage == 0 ? "HIGH SCORES" : "SUMMARY");
                uiDirty = false;
            }
            break;
        }

        case STATE_FLAPPY: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            updateFlappy();
            break;
        }

        case STATE_2048: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            if(!game2048GameOver) {
                bool moved = false;
                if(btnUp.pressed || btnUp.repeated) moved = move2048(0, -1);
                else if(btnDown.pressed || btnDown.repeated) moved = move2048(0, 1);
                else if(btnSelect.pressed) moved = move2048(1, 0);
                else if(btnBack.pressed) moved = move2048(-1, 0);
                if(moved) {
                    add2048Tile();
                    game2048GameOver = !canMove2048();
                    if(game2048Score > stats.game2048HighScore) {
                        stats.game2048HighScore = game2048Score;
                        saveStats();
                    }
                    requestRedraw();
                }
            }
            if(uiDirty) {
                draw2048();
                uiDirty = false;
            }
            break;
        }

        case STATE_SIMON: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            if(btnSelect.pressed && simonGameOver) {
                resetSimon();
            }
            updateSimon();
            break;
        }

        case STATE_SPACE_FIGHTER: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            updateSpaceFighter();
            break;
        }

        case STATE_DONKEY_KONG: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            updateDonkeyKong();
            break;
        }

        case STATE_PACMAN: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            updatePacman();
            break;
        }

        case STATE_WEB_MORSE: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            if(uiDirty) {
                drawWebMorseApp();
                uiDirty = false;
            }
            break;
        }

        case STATE_RGB_PLAY: {
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_HOME);
                return;
            }
            if(uiDirty) {
                drawRgbPlayApp();
                uiDirty = false;
            }
            break;
        }

        case STATE_SETTINGS: {
            if(btnUp.pressed || btnUp.repeated) {
                if(isEditingSetting) {
                    switch(settingsIndex) {
                        case SET_THEME: configTheme = (configTheme + 1) % THEME_COUNT; applyTheme(); break;
                        case SET_BRIGHTNESS: configBrightness = min(255, configBrightness + 15); break;
                        case SET_ORIENTATION:
                            configLandscape = !configLandscape;
                            saveConfig();
                            applyScreenOrientation();
                            if(!tCal.valid) { changeState(STATE_CALIBRATE); return; }
                            break;
                        case SET_WPM: configWPM = min(50, configWPM + 1); unitTimeMs = 1200 / configWPM; break;
                        case SET_SOUND: configSound = !configSound; break;
                        case SET_LED: configLed = !configLed; applyStatusRgb(); break;
                        case SET_STATION_ID: configStationIDIdx = (configStationIDIdx + 1) % STATION_ID_COUNT; break;
                    }
                } else { settingsIndex = (settingsIndex - 1 + SET_COUNT) % SET_COUNT; }
                requestRedraw();
            }
            if(btnDown.pressed || btnDown.repeated) {
                if(isEditingSetting) {
                    switch(settingsIndex) {
                        case SET_THEME: configTheme = (configTheme - 1 + THEME_COUNT) % THEME_COUNT; applyTheme(); break;
                        case SET_BRIGHTNESS: configBrightness = max(0, configBrightness - 15); break;
                        case SET_ORIENTATION:
                            configLandscape = !configLandscape;
                            saveConfig();
                            applyScreenOrientation();
                            if(!tCal.valid) { changeState(STATE_CALIBRATE); return; }
                            break;
                        case SET_WPM: configWPM = max(5, configWPM - 1); unitTimeMs = 1200 / configWPM; break;
                        case SET_SOUND: configSound = !configSound; break;
                        case SET_LED: configLed = !configLed; applyStatusRgb(); break;
                        case SET_STATION_ID: configStationIDIdx = (configStationIDIdx - 1 + STATION_ID_COUNT) % STATION_ID_COUNT; break;
                    }
                } else { settingsIndex = (settingsIndex + 1) % SET_COUNT; }
                requestRedraw();
            }
            if(btnSelect.pressed) {
                if(settingsIndex == SET_RESET_STATS) { resetStats(); changeState(STATE_HOME); return; }
                else if(settingsIndex == SET_FACTORY_RESET) { factoryReset(); changeState(STATE_HOME); return; }
                else if(settingsIndex == SET_GAME_DIFFICULTY) { changeState(STATE_GAME_SETTINGS); return; }
                else {
                    isEditingSetting = !isEditingSetting;
                    if(!isEditingSetting) saveConfig();
                    requestRedraw();
                }
            }
            if(btnBack.pressed && !btnBack.longPressed) {
                if(isEditingSetting) { isEditingSetting = false; loadConfig(); requestRedraw(); }
                else { changeState(STATE_HOME); return; }
            }

            if(uiDirty) {
                drawStatusBar("SETTINGS");
                const char* sNames[] = {"THEME", "BRIGHTNESS", "ORIENTATION", "WPM", "SOUND", "LED", "STATION ID", "GAME LEVELS", "RESET STATS", "FACTORY RESET"};
                for(int i = 0; i < SET_COUNT; i++) {
                    char valStr[16] = "";
                    if(i == SET_THEME) {
                        const char* themeNames[THEME_COUNT] = {"TERM", "AMBER", "CYBER", "AQUA", "CANDY", "XP"};
                        sprintf(valStr, "%s", themeNames[configTheme]);
                    }
                    else if(i == SET_BRIGHTNESS) sprintf(valStr, "%d", configBrightness);
                    else if(i == SET_ORIENTATION) sprintf(valStr, "%s", configLandscape ? "LANDSCAPE" : "PORTRAIT");
                    else if(i == SET_WPM) sprintf(valStr, "%d", configWPM);
                    else if(i == SET_SOUND) sprintf(valStr, "%s", configSound?"ON":"OFF");
                    else if(i == SET_LED) sprintf(valStr, "%s", configLed?"ON":"OFF");
                    else if(i == SET_STATION_ID) sprintf(valStr, "%s", stationIDList[configStationIDIdx]);

                    int y = SETTINGS_MENU_Y + (i * SETTINGS_MENU_STEP);
                    drawTouchButton(10, y, 220, SETTINGS_MENU_H, "", settingsIndex == i);
                    
                    tft.setTextDatum(TL_DATUM);
                    uint16_t rowFill = settingsIndex == i ? clrSelected : clrButton;
                    uint16_t rowText = settingsIndex == i ? clrSelectedText : clrButtonText;
                    tft.setTextColor(rowText, rowFill);
                        tft.drawString(sNames[i], 15, y + 3, 2);
                    
                    if(strlen(valStr) > 0) {
                        tft.setTextDatum(TR_DATUM);
                        if(i == settingsIndex && isEditingSetting) {
                            tft.setTextColor(clrHl, clrSelected);
                            String editVal = "< " + String(valStr) + " >";
                            tft.drawString(editVal.c_str(), 225, y + 3, 2);
                        } else {
                            tft.drawString(valStr, 225, y + 3, 2);
                        }
                    }
                    tft.setTextColor(clrFg, clrBg);
                }
                
                drawTouchButton(10, 274, 100, 34, "CALIBRATE");
                drawTouchButton(130, 274, 100, 34, "HOME");
                uiDirty = false;
            }
            break;
        }

        case STATE_GAME_SETTINGS: {
            if(btnUp.pressed || btnUp.repeated) {
                gameSettingsIndex = (gameSettingsIndex - 1 + GAME_SETTING_COUNT) % GAME_SETTING_COUNT;
                requestRedraw();
            }
            if(btnDown.pressed || btnDown.repeated) {
                gameSettingsIndex = (gameSettingsIndex + 1) % GAME_SETTING_COUNT;
                requestRedraw();
            }
            if(btnSelect.pressed) adjustGameDifficulty(gameSettingsIndex, 1);
            if(btnBack.pressed && !btnBack.longPressed) {
                changeState(STATE_SETTINGS);
                return;
            }

            if(uiDirty) {
                drawStatusBar("GAME LEVELS");
                const char* gameNames[GAME_SETTING_COUNT] = {
                    "FLAPPY", "2048", "SIMON", "SPACE FIGHTER", "DONKEY KONG", "PAC-MAN"
                };
                for(uint8_t i = 0; i < GAME_SETTING_COUNT; i++) {
                    int y = 35 + i * 36;
                    drawTouchButton(10, y, 220, 30, "", gameSettingsIndex == i);
                    uint16_t rowFill = gameSettingsIndex == i ? clrSelected : clrButton;
                    uint16_t textColor = gameSettingsIndex == i ? clrSelectedText : clrButtonText;
                    tft.setTextDatum(TL_DATUM);
                    tft.setTextColor(textColor, rowFill);
                    tft.drawString(gameNames[i], 15, y + 7, 2);
                    tft.setTextDatum(TR_DATUM);
                    char levelText[16];
                    snprintf(levelText, sizeof(levelText), "< %s >", difficultyName(gameDifficulty[i]));
                    tft.drawString(levelText, 225, y + 7, 2);
                }
                drawTouchButton(10, 274, 105, 34, "BACK");
                drawTouchButton(125, 274, 105, 34, "HOME");
                uiDirty = false;
            }
            break;
        }

        case STATE_ABOUT: {
            if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            if(uiDirty) {
                drawStatusBar("ABOUT");
                drawPanel(20, 38, 200, 202);
                tft.setTextDatum(MC_DATUM);
                tft.drawString("FIRMWARE: v4.0", 120, 60, 2);
                
                char buf[32];
                sprintf(buf, "CORES: %d", ESP.getChipCores());
                tft.drawString(buf, 120, 100, 2);
                sprintf(buf, "CPU: %lu MHz", (unsigned long)ESP.getCpuFreqMHz());
                tft.drawString(buf, 120, 140, 2);
                sprintf(buf, "FLASH: %lu MB", (unsigned long)(ESP.getFlashChipSize() / (1024 * 1024)));
                tft.drawString(buf, 120, 180, 2);
                sprintf(buf, "RAM: %lu KB", (unsigned long)(ESP.getFreeHeap() / 1024));
                tft.drawString(buf, 120, 220, 2);
                
                drawTouchButton(40, 260, 160, 40, "HOME");
                uiDirty = false;
            }
            break;
        }
    }
}


// ==========================================
// HIGH SPEED MORSE CORE ENGINE
// ==========================================
void processMorseInput() {
    uint32_t now = millis();
    static bool lastKeyState = HIGH;
    static uint32_t lastKeyEdge = 0;
    
    // Direct, fast 10ms debounce isolated specifically for Morse key
    bool currentKey = digitalRead(PIN_KEY);

    bool gameActionKey = currentState == STATE_FLAPPY ||
                         currentState == STATE_SPACE_FIGHTER ||
                         currentState == STATE_DONKEY_KONG;
    if(gameActionKey) {
        if(currentKey != lastKeyState && (now - lastKeyEdge) > 10) {
            lastKeyState = currentKey;
            lastKeyEdge = now;
            if(currentKey == LOW) {
                updateOutputs(true);
                if(currentState == STATE_FLAPPY) flappyFlap();
                else if(currentState == STATE_SPACE_FIGHTER) spaceShoot();
                else donkeyJump();
            } else {
                updateOutputs(false);
            }
        }
        return;
    }
    
    if (currentKey != lastKeyState && (now - lastKeyEdge) > 10) { 
        lastKeyState = currentKey;
        lastKeyEdge = now;
        
        if (currentKey == LOW) {
            keyPressTime = now;
            isTypingMorse = true;
            pendingCharDecode = false; 
            pendingWordDecode = false;
            updateOutputs(true);
        } else {
            keyReleaseTime = now;
            updateOutputs(false);
            uint32_t duration = keyReleaseTime - keyPressTime;
            
            if (strlen(morseBuffer) < MAX_MORSE_BUFFER - 1) {
                if (duration < (unitTimeMs * 2)) strcat(morseBuffer, ".");
                else strcat(morseBuffer, "-");
                requestRedraw();
            }
        }
    }

    // Gap analysis (evaluates on every loop while finger is off the key)
    if (isTypingMorse && currentKey == HIGH) {
        uint32_t gap = now - keyReleaseTime;
        // Character Gap (3 units)
        if (gap > (unitTimeMs * 3) && gap < (unitTimeMs * 7)) {
            if (strlen(morseBuffer) > 0 && !pendingCharDecode) {
                pendingCharDecode = true;
            }
        } 
        // Word Gap (7 units)
        else if (gap >= (unitTimeMs * 7)) {
            if (strlen(morseBuffer) > 0) {
                pendingCharDecode = true;
            } else if (!pendingWordDecode) {
                pendingWordDecode = true;
                isTypingMorse = false; // Reset the engine
            }
        }
    }
}


// ==========================================
// UNIFIED TOUCH PROCESSING ENGINE
// ==========================================
bool hit(int tx, int ty, int x, int y, int w, int h) {
    return (tx >= x && tx <= x + w && ty >= y && ty <= y + h);
}

void ensureMenuVisible() {
    uint8_t visibleItems = homeVisibleItems();
    int maxOffset = max(0, (int)MENU_ITEMS - visibleItems);
    if(menuIndex < menuOffset) menuOffset = menuIndex;
    if(menuIndex >= menuOffset + visibleItems) {
        menuOffset = menuIndex - visibleItems + 1;
    }
    menuOffset = constrain(menuOffset, 0, maxOffset);
}

uint8_t homeVisibleItems() { return configLandscape ? 8 : HOME_VISIBLE_ITEMS; }
int homeMenuStep() { return configLandscape ? 25 : HOME_MENU_STEP; }
int homeMenuHeight() { return configLandscape ? 22 : HOME_MENU_H; }

void moveMenuSelection(int8_t delta) {
    menuIndex = (menuIndex + delta + MENU_ITEMS) % MENU_ITEMS;
    ensureMenuVisible();
    requestRedraw();
}

const char* difficultyName(uint8_t difficulty) {
    if(difficulty == 0) return "EASY";
    if(difficulty == 2) return "HARD";
    return "NORMAL";
}

void adjustGameDifficulty(uint8_t game, int8_t delta) {
    if(game >= GAME_SETTING_COUNT) return;
    gameDifficulty[game] = (gameDifficulty[game] + delta + 3) % 3;
    saveConfig();
    requestRedraw();
}

void processTouchInput() {
    if(currentState == STATE_CALIBRATE) {
        return;
    }

    RawTouchPoint raw;
    if (readTouchRaw(raw)) {
        int32_t tx = 0;
        int32_t ty = 0;
        if (!touchRawToScreen(raw, tx, ty)) {
            return;
        }
        tx = constrain(tx, 0, SCREEN_W - 1);
        ty = constrain(ty, 0, SCREEN_H - 1);

        // These two games support holding the on-screen movement buttons.
        spaceTouchDirection = 0;
        donkeyTouchDirection = 0;
        if(currentState == STATE_SPACE_FIGHTER && ty >= 274) {
            if(tx < 116) spaceTouchDirection = -1;
            else if(tx > 124) spaceTouchDirection = 1;
        } else if(currentState == STATE_DONKEY_KONG && ty >= 274) {
            if(tx < 78) donkeyTouchDirection = -1;
            else if(tx > 160) donkeyTouchDirection = 1;
        }

        if (!touchWasPressed) {
            touchWasPressed = true;
            touchStartX = tx;
            touchStartY = ty;
            Serial.printf("Touch %ld,%ld raw %ld,%ld z%ld\n", touchStartX, touchStartY, raw.x, raw.y, raw.z);

            if (newMsgNotification) {
                newMsgNotification = false;
                requestRedraw();
            } else {
                handleTap(touchStartX, touchStartY);
            }
        }
    } else {
        touchWasPressed = false;
        spaceTouchDirection = 0;
        donkeyTouchDirection = 0;
    }
}

void handleTap(int tx, int ty) {
    // Injects logic directly into your original State Machine variables
    if(currentState != STATE_HOME && hit(tx, ty, 0, 0, 58, 22)) {
        changeState(STATE_HOME);
        return;
    }

    switch(currentState) {
        case STATE_HOME:
            for(uint8_t row = 0; row < homeVisibleItems(); row++) {
                uint8_t item = menuOffset + row;
                if(item >= MENU_ITEMS) break;
                if(hit(tx, ty, 10, HOME_MENU_Y + row * homeMenuStep(), 220, homeMenuHeight())) {
                    if(menuIndex == item) {
                        flashButton(10, HOME_MENU_Y + row * homeMenuStep(), 220, homeMenuHeight(), menuNames[item]);
                        btnSelect.pressed = true;
                    } else {
                        menuIndex = item;
                        requestRedraw();
                    }
                    return;
                }
            }
            if(hit(tx, ty, 10, HOME_SCROLL_Y, 105, 34)) moveMenuSelection(-1);
            else if(hit(tx, ty, 125, HOME_SCROLL_Y, 105, 34)) moveMenuSelection(1);
            break;
            
        case STATE_SETTINGS:
            for(int i=0; i<SET_COUNT; i++) {
                if(hit(tx, ty, 10, SETTINGS_MENU_Y + i * SETTINGS_MENU_STEP, 220, SETTINGS_MENU_H)) {
                    settingsIndex = i;
                    if(i == SET_GAME_DIFFICULTY || i == SET_RESET_STATS || i == SET_FACTORY_RESET) {
                        btnSelect.pressed = true;
                    } else {
                        isEditingSetting = true;
                        if (tx < 120) btnDown.pressed = true;
                        else btnUp.pressed = true;
                    }
                    return;
                }
            }
            if(hit(tx, ty, 10, 274, 100, 34)) { flashButton(10, 274, 100, 34, "CALIBRATE"); changeState(STATE_CALIBRATE); }
            if(hit(tx, ty, 130, 274, 100, 34)) { flashButton(130, 274, 100, 34, "HOME"); changeState(STATE_HOME); }
            break;

        case STATE_GAME_SETTINGS:
            for(uint8_t i = 0; i < GAME_SETTING_COUNT; i++) {
                int y = 35 + i * 36;
                if(hit(tx, ty, 10, y, 220, 30)) {
                    gameSettingsIndex = i;
                    adjustGameDifficulty(i, tx < 120 ? -1 : 1);
                    return;
                }
            }
            if(hit(tx, ty, 10, 274, 105, 34)) {
                flashButton(10, 274, 105, 34, "BACK");
                changeState(STATE_SETTINGS);
            } else if(hit(tx, ty, 125, 274, 105, 34)) {
                flashButton(125, 274, 105, 34, "HOME");
                changeState(STATE_HOME);
            }
            break;
            
        case STATE_TEXT_TO_MORSE:
            {
                const char* qRows[] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
                const int rowLens[] = {10, 9, 7};
                const int rowY[] = {120, 154, 188};
                const int keyW = 22;
                const int keyH = 28;
                const int gap = 2;
                for(int r = 0; r < 3; r++) {
                    int startX = (SCREEN_W - (rowLens[r] * keyW + (rowLens[r] - 1) * gap)) / 2;
                    for(int col = 0; col < rowLens[r]; col++) {
                        int kx = startX + col * (keyW + gap);
                        if(hit(tx, ty, kx, rowY[r], keyW, keyH)) {
                            char ch = qRows[r][col];
                            char lbl[2] = {ch, '\0'};
                            flashButton(kx, rowY[r], keyW, keyH, lbl);
                            addCharToBuffer(ch);
                            requestRedraw();
                            return;
                        }
                    }
                }
            }
            if(hit(tx, ty, 10, 224, 105, 30)) { flashButton(10, 224, 105, 30, "SPACE"); addCharToBuffer(' '); requestRedraw(); }
            if(hit(tx, ty, 125, 224, 105, 30)) { flashButton(125, 224, 105, 30, "DEL"); deleteLastChar(); requestRedraw(); }
            if(hit(tx, ty, 10, 275, 105, 35)) { flashButton(10, 275, 105, 35, "SEND"); if(strlen(textBuffer)>0) changeState(STATE_SEND); }
            if(hit(tx, ty, 125, 275, 105, 35)) { flashButton(125, 275, 105, 35, "EXIT"); changeState(STATE_HOME); }
            break;
            
        case STATE_RECEIVE:
            if (!readingInboxMessage) {
                for (int i=0; i<inboxCount; i++) {
                    if(hit(tx, ty, 10, 30 + i*30, 220, 26)) {
                        inboxMenuIndex = i;
                        btnSelect.pressed = true;
                        return;
                    }
                }
                if(hit(tx, ty, 40, 280, 160, 30)) { flashButton(40, 280, 160, 30, "HOME"); changeState(STATE_HOME); }
            } else {
                if(hit(tx, ty, 40, 275, 160, 35)) { flashButton(40, 275, 160, 35, "BACK TO LIST"); btnBack.pressed = true; }
            }
            break;
            
        case STATE_PRACTICE:
            if(quizState == 0) {
                if(hit(tx, ty, 30, 80, 180, 35)) { quizDiff = QUIZ_EASY; requestRedraw(); }
                if(hit(tx, ty, 30, 125, 180, 35)) { quizDiff = QUIZ_MEDIUM; requestRedraw(); }
                if(hit(tx, ty, 30, 170, 180, 35)) { quizDiff = QUIZ_HARD; requestRedraw(); }
                if(hit(tx, ty, 40, 270, 160, 40)) { flashButton(40, 270, 160, 40, "START QUIZ"); btnSelect.pressed = true; }
            } else if (quizState == 1) {
                if(hit(tx, ty, 60, 275, 120, 35)) { flashButton(60, 275, 120, 35, "QUIT"); btnBack.pressed = true; }
            } else {
                if(hit(tx, ty, 40, 240, 160, 40)) { flashButton(40, 240, 160, 40, "CONTINUE"); btnSelect.pressed = true; }
            }
            break;
            
        case STATE_TRANSLATE:
            if(hit(tx, ty, 10, 275, 105, 35)) { flashButton(10, 275, 105, 35, "BACKSPACE"); btnBack.pressed = true; }
            if(hit(tx, ty, 125, 275, 105, 35)) { flashButton(125, 275, 105, 35, "CLEAR ALL"); textBuffer[0]='\0'; morseBuffer[0]='\0'; requestRedraw(); }
            break;
            
        case STATE_LEARN:
            if(hit(tx, ty, 10, 275, 65, 35)) { flashButton(10, 275, 65, 35, "< PREV"); btnUp.pressed = true; }
            if(hit(tx, ty, 85, 275, 70, 35)) { flashButton(85, 275, 70, 35, "RAND"); btnSelect.pressed = true; }
            if(hit(tx, ty, 165, 275, 65, 35)) { flashButton(165, 275, 65, 35, "NEXT >"); btnDown.pressed = true; }
            break;
            
        case STATE_SEND:
            if(strlen(textBuffer) == 0) {
                if(hit(tx, ty, 40, 240, 160, 40)) { flashButton(40, 240, 160, 40, "BACK"); btnBack.pressed = true; }
            } else {
                if (isSending) {
                    if(hit(tx, ty, 50, 275, 140, 35)) { flashButton(50, 275, 140, 35, "ABORT XMIT"); btnBack.pressed = true; }
                } else {
                    if(hit(tx, ty, 10, 275, 105, 35)) { flashButton(10, 275, 105, 35, "START XMIT"); btnSelect.pressed = true; }
                    if(hit(tx, ty, 125, 275, 105, 35)) { flashButton(125, 275, 105, 35, "CANCEL"); btnBack.pressed = true; }
                }
            }
            break;

        case STATE_FLAPPY:
            if(flappyGameOver) {
                resetFlappy();
            } else {
                flappyFlap();
            }
            break;

        case STATE_2048:
            if(hit(tx, ty, 10, 274, 52, 34)) { if(move2048(-1, 0)) { add2048Tile(); game2048GameOver = !canMove2048(); requestRedraw(); } }
            else if(hit(tx, ty, 68, 274, 52, 34)) { if(move2048(0, -1)) { add2048Tile(); game2048GameOver = !canMove2048(); requestRedraw(); } }
            else if(hit(tx, ty, 126, 274, 52, 34)) { if(move2048(0, 1)) { add2048Tile(); game2048GameOver = !canMove2048(); requestRedraw(); } }
            else if(hit(tx, ty, 184, 274, 46, 34)) { if(move2048(1, 0)) { add2048Tile(); game2048GameOver = !canMove2048(); requestRedraw(); } }
            else if(game2048GameOver || hit(tx, ty, 176, 24, 54, 24)) { reset2048(); }
            if(game2048Score > stats.game2048HighScore) {
                stats.game2048HighScore = game2048Score;
                saveStats();
            }
            break;

        case STATE_SIMON:
            if(simonGameOver) {
                resetSimon();
                break;
            }
            if(!simonShowing) {
                if(hit(tx, ty, 18, 62, 94, 78)) handleSimonPad(0);
                else if(hit(tx, ty, 128, 62, 94, 78)) handleSimonPad(1);
                else if(hit(tx, ty, 18, 154, 94, 78)) handleSimonPad(2);
                else if(hit(tx, ty, 128, 154, 94, 78)) handleSimonPad(3);
            }
            break;

        case STATE_SPACE_FIGHTER:
            if(spaceGameOver) resetSpaceFighter();
            break;

        case STATE_DONKEY_KONG:
            if(donkeyGameOver) {
                resetDonkeyKong();
            } else if(hit(tx, ty, 82, 274, 76, 38)) {
                donkeyClimb();
            }
            break;

        case STATE_PACMAN:
            if(pacGameOver) {
                resetPacman();
            } else if(hit(tx, ty, 8, 278, 52, 34)) {
                setPacDirection(GAME_LEFT);
            } else if(hit(tx, ty, 64, 278, 52, 34)) {
                setPacDirection(GAME_UP);
            } else if(hit(tx, ty, 120, 278, 52, 34)) {
                setPacDirection(GAME_DOWN);
            } else if(hit(tx, ty, 176, 278, 56, 34)) {
                setPacDirection(GAME_RIGHT);
            }
            break;

        case STATE_WEB_MORSE:
            requestRedraw();
            break;

        case STATE_RGB_PLAY:
            handleRgbPlayTap(tx, ty);
            break;
            
        case STATE_STATISTICS:
            if(hit(tx, ty, 10, 274, 105, 34)) {
                flashButton(10, 274, 105, 34, "HOME");
                changeState(STATE_HOME);
            } else if(hit(tx, ty, 125, 274, 105, 34)) {
                statsPage = statsPage == 0 ? 1 : 0;
                requestRedraw();
            }
            break;
            
        case STATE_ABOUT:
            if(hit(tx, ty, 40, 260, 160, 40)) { flashButton(40, 260, 160, 40, "HOME"); changeState(STATE_HOME); }
            break;

        default:
            break;
    }
}

int flappyGapHeight() {
    const int gaps[3] = {94, 74, 58};
    return gaps[gameDifficulty[GAME_FLAPPY]];
}

int flappyScrollSpeed() {
    const int speeds[3] = {3, 4, 5};
    return speeds[gameDifficulty[GAME_FLAPPY]];
}

void resetFlappy() {
    flappyY = 150;
    flappyVel = 0;
    flappyPipeX = SCREEN_W + 20;
    int gapH = flappyGapHeight();
    flappyGapY = random(65 + gapH / 2, 270 - gapH / 2);
    flappyScore = 0;
    flappyGameOver = false;
    flappyLastFrame = millis();
    requestRedraw();
}

void flappyFlap() {
    if(flappyGameOver) {
        resetFlappy();
        return;
    }
    flappyVel = -7;
}

void drawFlappy() {
    tft.fillRect(0, 20, SCREEN_W, SCREEN_H - 20, TFT_BLACK);

    const int gapH = flappyGapHeight();
    const int pipeW = 26;
    tft.fillRect(flappyPipeX, 20, pipeW, max(0, flappyGapY - gapH / 2 - 20), clrFg);
    tft.fillRect(flappyPipeX, flappyGapY + gapH / 2, pipeW, SCREEN_H - (flappyGapY + gapH / 2), clrFg);

    drawFlappyBird(46, flappyY);

    char scoreText[20];
    sprintf(scoreText, "%u", flappyScore);
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(clrHl, TFT_BLACK);
    tft.drawString(scoreText, 232, 28, 4);

    if(flappyGameOver) {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(clrHl, TFT_BLACK);
        tft.drawString("GAME OVER", 120, 135, 4);
        tft.drawString("KEY OR TAP RESTART", 120, 170, 2);
    } else {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(clrFg, TFT_BLACK);
        tft.drawString("MORSE KEY = FLAP", 120, 300, 2);
    }
}

void drawFlappyBird(int16_t x, int16_t y) {
    const uint16_t body = TFT_YELLOW;
    const uint16_t wing = TFT_ORANGE;
    const uint16_t beak = TFT_RED;
    const uint16_t eye = TFT_BLACK;

    tft.fillCircle(x, y, 8, body);
    tft.fillCircle(x + 7, y - 2, 5, body);
    tft.fillTriangle(x - 3, y, x - 12, y - 6, x - 10, y + 5, wing);
    tft.fillTriangle(x + 12, y - 2, x + 19, y - 5, x + 13, y + 2, beak);
    tft.fillCircle(x + 8, y - 5, 1, eye);
    tft.drawCircle(x, y, 8, clrFg);
}

void updateFlappy() {
    uint32_t now = millis();
    if(uiDirty) {
        drawStatusBar("FLAPPY");
        drawFlappy();
        uiDirty = false;
    }

    if(now - flappyLastFrame < 45) {
        return;
    }
    flappyLastFrame = now;

    if(!flappyGameOver) {
        flappyVel += 1;
        if(flappyVel > 8) flappyVel = 8;
        flappyY += flappyVel;
        flappyPipeX -= flappyScrollSpeed();

        if(flappyPipeX < -28) {
            flappyPipeX = SCREEN_W + 10;
            int gapH = flappyGapHeight();
            flappyGapY = random(65 + gapH / 2, 270 - gapH / 2);
            flappyScore++;
        }

        const int gapH = flappyGapHeight();
        const int pipeW = 26;
        bool hitPipeX = 46 + 8 >= flappyPipeX && 46 - 8 <= flappyPipeX + pipeW;
        bool hitPipeY = flappyY - 8 < flappyGapY - gapH / 2 || flappyY + 8 > flappyGapY + gapH / 2;
        if(flappyY < 30 || flappyY > SCREEN_H - 8 || (hitPipeX && hitPipeY)) {
            flappyGameOver = true;
            if(flappyScore > stats.flappyHighScore) {
                stats.flappyHighScore = flappyScore;
                saveStats();
            }
        }
    }

    drawFlappy();
}

void reset2048() {
    memset(game2048Board, 0, sizeof(game2048Board));
    game2048Score = 0;
    game2048GameOver = false;
    add2048Tile();
    add2048Tile();
    requestRedraw();
}

void add2048Tile() {
    uint8_t empty[16];
    uint8_t count = 0;
    for(uint8_t y = 0; y < 4; y++) {
        for(uint8_t x = 0; x < 4; x++) {
            if(game2048Board[y][x] == 0) {
                empty[count++] = y * 4 + x;
            }
        }
    }
    if(count == 0) return;
    uint8_t pick = empty[random(count)];
    const uint8_t fourChance[3] = {20, 10, 4};
    game2048Board[pick / 4][pick % 4] = random(fourChance[gameDifficulty[GAME_2048]]) == 0 ? 4 : 2;
}

bool move2048Line(uint16_t line[4]) {
    uint16_t old[4] = {line[0], line[1], line[2], line[3]};
    uint16_t packed[4] = {0, 0, 0, 0};
    uint8_t out = 0;
    for(uint8_t i = 0; i < 4; i++) {
        if(line[i] != 0) packed[out++] = line[i];
    }
    for(uint8_t i = 0; i < 3; i++) {
        if(packed[i] != 0 && packed[i] == packed[i + 1]) {
            packed[i] *= 2;
            game2048Score += packed[i];
            for(uint8_t j = i + 1; j < 3; j++) packed[j] = packed[j + 1];
            packed[3] = 0;
        }
    }
    for(uint8_t i = 0; i < 4; i++) line[i] = packed[i];
    return old[0] != line[0] || old[1] != line[1] || old[2] != line[2] || old[3] != line[3];
}

bool move2048(int8_t dx, int8_t dy) {
    bool moved = false;
    for(uint8_t i = 0; i < 4; i++) {
        uint16_t line[4];
        for(uint8_t j = 0; j < 4; j++) {
            uint8_t x = dx > 0 ? 3 - j : (dx < 0 ? j : i);
            uint8_t y = dy > 0 ? 3 - j : (dy < 0 ? j : i);
            if(dx == 0) x = i;
            if(dy == 0) y = i;
            line[j] = game2048Board[y][x];
        }
        if(move2048Line(line)) moved = true;
        for(uint8_t j = 0; j < 4; j++) {
            uint8_t x = dx > 0 ? 3 - j : (dx < 0 ? j : i);
            uint8_t y = dy > 0 ? 3 - j : (dy < 0 ? j : i);
            if(dx == 0) x = i;
            if(dy == 0) y = i;
            game2048Board[y][x] = line[j];
        }
    }
    return moved;
}

bool canMove2048() {
    for(uint8_t y = 0; y < 4; y++) {
        for(uint8_t x = 0; x < 4; x++) {
            if(game2048Board[y][x] == 0) return true;
            if(x < 3 && game2048Board[y][x] == game2048Board[y][x + 1]) return true;
            if(y < 3 && game2048Board[y][x] == game2048Board[y + 1][x]) return true;
        }
    }
    return false;
}

uint16_t color2048(uint16_t value) {
    if(value == 0) return TFT_DARKGREY;
    if(value <= 4) return TFT_NAVY;
    if(value <= 16) return TFT_DARKCYAN;
    if(value <= 64) return TFT_ORANGE;
    if(value <= 256) return TFT_MAGENTA;
    return TFT_RED;
}

void draw2048() {
    drawStatusBar("2048");
    char buf[32];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(clrFg, clrBg);
    sprintf(buf, "SCORE %lu", (unsigned long)game2048Score);
    tft.drawString(buf, 10, 28, 2);
    sprintf(buf, "BEST %lu", (unsigned long)stats.game2048HighScore);
    tft.drawString(buf, 10, 48, 2);
    drawTouchButton(176, 24, 54, 24, "NEW");

    const int cell = 48;
    const int sx = 24;
    const int sy = 76;
    for(uint8_t y = 0; y < 4; y++) {
        for(uint8_t x = 0; x < 4; x++) {
            int px = sx + x * cell;
            int py = sy + y * cell;
            uint16_t v = game2048Board[y][x];
            tft.fillRect(px, py, cell - 4, cell - 4, color2048(v));
            tft.drawRect(px, py, cell - 4, cell - 4, clrFg);
            if(v > 0) {
                tft.setTextDatum(MC_DATUM);
                tft.setTextColor(TFT_WHITE, color2048(v));
                sprintf(buf, "%u", v);
                tft.drawString(buf, px + 22, py + 22, v < 100 ? 4 : 2);
            }
        }
    }
    drawTouchButton(10, 274, 52, 34, "LEFT");
    drawTouchButton(68, 274, 52, 34, "UP");
    drawTouchButton(126, 274, 52, 34, "DOWN");
    drawTouchButton(184, 274, 46, 34, "RIGHT");
    if(game2048GameOver) {
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(TFT_WHITE, TFT_RED);
        tft.fillRect(35, 145, 170, 34, TFT_RED);
        tft.drawString("GAME OVER", 120, 162, 2);
    }
}

void resetSimon() {
    simonLen = 0;
    simonInput = 0;
    simonFlashIndex = 0;
    simonFlashPad = 255;
    simonGameOver = false;
    startSimonRound();
}

void startSimonRound() {
    if(simonLen < 32) {
        simonSeq[simonLen++] = random(4);
    }
    simonInput = 0;
    simonFlashIndex = 0;
    simonShowing = true;
    simonFlashPad = 255;
    const uint16_t starts[3] = {320, 250, 180};
    simonNextAt = millis() + starts[gameDifficulty[GAME_SIMON]];
    requestRedraw();
}

void drawSimonPad(int x, int y, int w, int h, uint16_t color, bool lit) {
    tft.fillRect(x, y, w, h, lit ? TFT_WHITE : color);
    tft.drawRect(x, y, w, h, clrFg);
}

void drawSimon() {
    drawStatusBar("SIMON");
    char buf[32];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(clrFg, clrBg);
    sprintf(buf, "ROUND %u", (unsigned int)simonLen);
    tft.drawString(buf, 12, 28, 2);
    sprintf(buf, "BEST %lu", (unsigned long)stats.simonHighScore);
    tft.drawString(buf, 128, 28, 2);
    drawSimonPad(18, 62, 94, 78, TFT_GREEN, simonFlashPad == 0);
    drawSimonPad(128, 62, 94, 78, TFT_RED, simonFlashPad == 1);
    drawSimonPad(18, 154, 94, 78, TFT_BLUE, simonFlashPad == 2);
    drawSimonPad(128, 154, 94, 78, TFT_YELLOW, simonFlashPad == 3);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(clrFg, clrBg);
    if(simonGameOver) tft.drawString("TAP OR SELECT TO RESTART", 120, 270, 2);
    else if(simonShowing) tft.drawString("WATCH", 120, 270, 2);
    else tft.drawString("REPEAT", 120, 270, 2);
}

void updateSimon() {
    uint32_t now = millis();
    if(simonShowing && now >= simonNextAt) {
        if(simonFlashPad == 255) {
            simonFlashPad = simonSeq[simonFlashIndex];
            const uint16_t litTimes[3] = {500, 350, 230};
            simonNextAt = now + litTimes[gameDifficulty[GAME_SIMON]];
        } else {
            simonFlashPad = 255;
            simonFlashIndex++;
            if(simonFlashIndex >= simonLen) {
                simonShowing = false;
            }
            const uint16_t gapTimes[3] = {260, 180, 105};
            simonNextAt = now + gapTimes[gameDifficulty[GAME_SIMON]];
        }
        requestRedraw();
    }
    if(!simonShowing && simonFlashPad != 255 && now >= simonNextAt) {
        simonFlashPad = 255;
        requestRedraw();
    }
    if(uiDirty) {
        drawSimon();
        uiDirty = false;
    }
}

void handleSimonPad(uint8_t pad) {
    simonFlashPad = pad;
    simonNextAt = millis() + 120;
    if(pad == simonSeq[simonInput]) {
        simonInput++;
        if(simonInput >= simonLen) {
            if(simonLen > stats.simonHighScore) {
                stats.simonHighScore = simonLen;
                saveStats();
            }
            startSimonRound();
            return;
        }
    } else {
        simonGameOver = true;
        simonShowing = false;
    }
    requestRedraw();
}

// ==========================================
// SPACE FIGHTER
// ==========================================
void resetSpaceFighter() {
    memset(spaceEnemies, 0, sizeof(spaceEnemies));
    memset(spaceShots, 0, sizeof(spaceShots));
    spacePlayerX = SCREEN_W / 2;
    spaceTouchDirection = 0;
    spaceScore = 0;
    spaceLives = 3;
    spaceGameOver = false;
    spaceLastFrame = millis();
    spaceLastSpawn = millis();
    requestRedraw();
}

void spaceShoot() {
    if(spaceGameOver) {
        resetSpaceFighter();
        return;
    }
    for(uint8_t i = 0; i < SPACE_SHOT_COUNT; i++) {
        if(!spaceShots[i].active) {
            spaceShots[i].x = spacePlayerX;
            spaceShots[i].y = 230;
            spaceShots[i].active = true;
            return;
        }
    }
}

void drawSpaceShip(int16_t x, int16_t y) {
    tft.fillTriangle(x, y - 11, x - 11, y + 8, x + 11, y + 8, TFT_CYAN);
    tft.fillRect(x - 3, y - 3, 7, 12, TFT_WHITE);
    tft.fillTriangle(x - 8, y + 7, x - 3, y + 7, x - 6, y + 13, TFT_ORANGE);
    tft.fillTriangle(x + 8, y + 7, x + 3, y + 7, x + 6, y + 13, TFT_ORANGE);
}

void drawSpaceEnemy(int16_t x, int16_t y) {
    tft.fillRect(x - 8, y - 4, 17, 9, TFT_MAGENTA);
    tft.fillRect(x - 4, y - 8, 9, 17, TFT_RED);
    tft.drawFastHLine(x - 11, y + 7, 23, TFT_YELLOW);
}

void drawSpaceFighter() {
    tft.fillRect(0, 20, SCREEN_W, 252, TFT_BLACK);
    for(uint8_t i = 0; i < 18; i++) {
        int16_t sx = (i * 37 + 19) % SCREEN_W;
        int16_t sy = 43 + ((i * 47) % 178);
        tft.drawPixel(sx, sy, (i % 3 == 0) ? TFT_CYAN : TFT_DARKGREY);
    }

    char buf[48];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    sprintf(buf, "SCORE %u  LIVES %u", spaceScore, spaceLives);
    tft.drawString(buf, 8, 25, 2);
    sprintf(buf, "BEST %lu", (unsigned long)stats.spaceHighScore);
    tft.setTextDatum(TR_DATUM);
    tft.drawString(buf, 232, 25, 2);

    for(uint8_t i = 0; i < SPACE_ENEMY_COUNT; i++) {
        if(spaceEnemies[i].active) drawSpaceEnemy(spaceEnemies[i].x, spaceEnemies[i].y);
    }
    for(uint8_t i = 0; i < SPACE_SHOT_COUNT; i++) {
        if(spaceShots[i].active) tft.fillRect(spaceShots[i].x - 1, spaceShots[i].y - 5, 3, 8, TFT_YELLOW);
    }
    drawSpaceShip(spacePlayerX, 242);

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(clrFg, TFT_BLACK);
    tft.drawString("MORSE KEY = FIRE", 120, 264, 2);
    if(spaceGameOver) {
        tft.fillRect(28, 122, 184, 62, TFT_RED);
        tft.setTextColor(TFT_WHITE, TFT_RED);
        tft.drawString("GAME OVER", 120, 142, 4);
        tft.drawString("KEY OR TAP TO RESTART", 120, 171, 2);
    }
}

void updateSpaceFighter() {
    uint32_t now = millis();
    if(uiDirty) {
        drawStatusBar("SPACE FIGHTER");
        drawTouchButton(10, 278, 105, 34, "LEFT");
        drawTouchButton(125, 278, 105, 34, "RIGHT");
        drawSpaceFighter();
        uiDirty = false;
    }
    if(spaceGameOver || now - spaceLastFrame < 45) return;
    spaceLastFrame = now;

    spacePlayerX = constrain(spacePlayerX + spaceTouchDirection * 5, 13, SCREEN_W - 14);
    const uint16_t spawnBase[3] = {1050, 850, 650};
    const uint16_t spawnFloor[3] = {600, 450, 320};
    uint8_t spaceDifficulty = gameDifficulty[GAME_SPACE];
    uint32_t reduction = spaceScore * 4;
    uint32_t maxReduction = spawnBase[spaceDifficulty] - spawnFloor[spaceDifficulty];
    if(reduction > maxReduction) reduction = maxReduction;
    uint32_t spawnInterval = spawnBase[spaceDifficulty] - reduction;
    if(now - spaceLastSpawn >= spawnInterval) {
        for(uint8_t i = 0; i < SPACE_ENEMY_COUNT; i++) {
            if(!spaceEnemies[i].active) {
                spaceEnemies[i].x = random(14, SCREEN_W - 14);
                spaceEnemies[i].y = 46;
                spaceEnemies[i].active = true;
                spaceLastSpawn = now;
                break;
            }
        }
    }

    for(uint8_t i = 0; i < SPACE_SHOT_COUNT; i++) {
        if(spaceShots[i].active) {
            spaceShots[i].y -= 7;
            if(spaceShots[i].y < 38) spaceShots[i].active = false;
        }
    }

    bool lostLife = false;
    const int16_t baseSpeed[3] = {1, 2, 3};
    int16_t enemySpeed = baseSpeed[spaceDifficulty] + min((int)(spaceScore / 35), 2);
    for(uint8_t i = 0; i < SPACE_ENEMY_COUNT; i++) {
        if(!spaceEnemies[i].active) continue;
        spaceEnemies[i].y += enemySpeed;
        if(spaceEnemies[i].y > 254) {
            spaceEnemies[i].active = false;
            lostLife = true;
            continue;
        }
        if(spaceEnemies[i].y > 226 && abs(spaceEnemies[i].x - spacePlayerX) < 17) {
            spaceEnemies[i].active = false;
            lostLife = true;
            continue;
        }
        for(uint8_t j = 0; j < SPACE_SHOT_COUNT; j++) {
            if(spaceShots[j].active && abs(spaceShots[j].x - spaceEnemies[i].x) < 11 &&
               abs(spaceShots[j].y - spaceEnemies[i].y) < 10) {
                spaceShots[j].active = false;
                spaceEnemies[i].active = false;
                spaceScore++;
                if(spaceScore > stats.spaceHighScore) stats.spaceHighScore = spaceScore;
                break;
            }
        }
    }

    if(lostLife && spaceLives > 0) {
        spaceLives--;
        if(spaceLives == 0) {
            spaceGameOver = true;
            saveStats();
        }
    }
    drawSpaceFighter();
}

// ==========================================
// DONKEY KONG
// ==========================================
void resetDonkeyPlayerPosition() {
    donkeyPlayerX = 24;
    donkeyLevel = 0;
    donkeyPlayerY = donkeyPlatformY[0] - 12;
    donkeyJumpOffset = 0;
    donkeyJumpVelocity = 0;
    donkeyClimbing = false;
    donkeyTouchDirection = 0;
}

void resetDonkeyKong() {
    memset(donkeyBarrels, 0, sizeof(donkeyBarrels));
    donkeyRound = 1;
    donkeyLives = 3;
    donkeyScore = 0;
    donkeyGameOver = false;
    resetDonkeyPlayerPosition();
    donkeyLastFrame = millis();
    donkeyLastSpawn = millis();
    requestRedraw();
}

void donkeyJump() {
    if(donkeyGameOver) {
        resetDonkeyKong();
        return;
    }
    if(!donkeyClimbing && donkeyJumpOffset == 0) donkeyJumpVelocity = -7;
}

void donkeyClimb() {
    if(donkeyGameOver) {
        resetDonkeyKong();
        return;
    }
    if(!donkeyClimbing && donkeyLevel < 3 && donkeyJumpOffset == 0 &&
       abs(donkeyPlayerX - donkeyLadderX[donkeyLevel]) <= 14) {
        donkeyPlayerX = donkeyLadderX[donkeyLevel];
        donkeyClimbing = true;
    }
}

void donkeyLoseLife() {
    if(donkeyLives > 0) donkeyLives--;
    memset(donkeyBarrels, 0, sizeof(donkeyBarrels));
    donkeyLastSpawn = millis();
    if(donkeyLives == 0) {
        donkeyGameOver = true;
        if(donkeyScore > stats.donkeyHighScore) stats.donkeyHighScore = donkeyScore;
        saveStats();
    } else {
        resetDonkeyPlayerPosition();
    }
}

void spawnDonkeyBarrel() {
    for(uint8_t i = 0; i < DK_BARREL_COUNT; i++) {
        if(!donkeyBarrels[i].active) {
            donkeyBarrels[i].active = true;
            donkeyBarrels[i].level = 3;
            donkeyBarrels[i].x = 32;
            return;
        }
    }
}

void drawDonkeyKong() {
    tft.fillRect(0, 20, SCREEN_W, 252, TFT_BLACK);
    char buf[48];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    sprintf(buf, "SCORE %u  LIFE %u  LV %u", donkeyScore, donkeyLives, donkeyRound);
    tft.drawString(buf, 7, 24, 2);

    for(uint8_t level = 0; level < 4; level++) {
        tft.fillRect(0, donkeyPlatformY[level], SCREEN_W, 5, TFT_RED);
        for(int x = 4; x < SCREEN_W; x += 18) {
            tft.drawLine(x, donkeyPlatformY[level], x + 8, donkeyPlatformY[level] + 4, TFT_ORANGE);
        }
    }
    for(uint8_t i = 0; i < 3; i++) {
        int x = donkeyLadderX[i];
        int top = donkeyPlatformY[i + 1] + 4;
        int bottom = donkeyPlatformY[i];
        tft.drawFastVLine(x - 6, top, bottom - top, TFT_YELLOW);
        tft.drawFastVLine(x + 6, top, bottom - top, TFT_YELLOW);
        for(int y = top + 5; y < bottom; y += 9) tft.drawFastHLine(x - 6, y, 13, TFT_YELLOW);
    }

    // Small block-style boss at the top of the tower.
    tft.fillCircle(20, 58, 10, TFT_MAROON);
    tft.fillRect(10, 58, 21, 15, TFT_MAROON);
    tft.fillCircle(15, 56, 2, TFT_WHITE);
    tft.fillCircle(25, 56, 2, TFT_WHITE);
    tft.fillRect(7, 68, 7, 10, TFT_MAROON);
    tft.fillRect(27, 68, 7, 10, TFT_MAROON);

    for(uint8_t i = 0; i < DK_BARREL_COUNT; i++) {
        if(!donkeyBarrels[i].active) continue;
        int by = donkeyPlatformY[donkeyBarrels[i].level] - 6;
        tft.fillCircle(donkeyBarrels[i].x, by, 6, TFT_ORANGE);
        tft.drawCircle(donkeyBarrels[i].x, by, 6, TFT_YELLOW);
        tft.drawLine(donkeyBarrels[i].x - 4, by - 4, donkeyBarrels[i].x + 4, by + 4, TFT_RED);
    }

    tft.fillCircle(donkeyPlayerX, donkeyPlayerY + 3, 4, TFT_YELLOW);
    tft.fillRect(donkeyPlayerX - 5, donkeyPlayerY + 7, 11, 7, TFT_BLUE);
    tft.drawLine(donkeyPlayerX - 4, donkeyPlayerY + 14, donkeyPlayerX - 7, donkeyPlayerY + 19, TFT_CYAN);
    tft.drawLine(donkeyPlayerX + 4, donkeyPlayerY + 14, donkeyPlayerX + 7, donkeyPlayerY + 19, TFT_CYAN);

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(clrFg, TFT_BLACK);
    tft.drawString("MORSE KEY = JUMP", 120, 264, 2);
    if(donkeyGameOver) {
        tft.fillRect(28, 120, 184, 62, TFT_RED);
        tft.setTextColor(TFT_WHITE, TFT_RED);
        tft.drawString("GAME OVER", 120, 141, 4);
        tft.drawString("KEY OR TAP TO RESTART", 120, 170, 2);
    }
}

void updateDonkeyKong() {
    uint32_t now = millis();
    if(uiDirty) {
        drawStatusBar("DONKEY KONG");
        drawTouchButton(8, 278, 65, 34, "LEFT");
        drawTouchButton(82, 278, 76, 34, "UP");
        drawTouchButton(167, 278, 65, 34, "RIGHT");
        drawDonkeyKong();
        uiDirty = false;
    }
    if(donkeyGameOver || now - donkeyLastFrame < 55) return;
    donkeyLastFrame = now;

    if(donkeyClimbing) {
        donkeyPlayerY -= 3;
        int targetY = donkeyPlatformY[donkeyLevel + 1] - 12;
        if(donkeyPlayerY <= targetY) {
            donkeyPlayerY = targetY;
            donkeyLevel++;
            donkeyClimbing = false;
        }
    } else {
        donkeyPlayerX = constrain(donkeyPlayerX + donkeyTouchDirection * 3, 7, SCREEN_W - 8);
        if(donkeyJumpVelocity != 0 || donkeyJumpOffset < 0) {
            donkeyJumpOffset += donkeyJumpVelocity;
            donkeyJumpVelocity++;
            if(donkeyJumpOffset >= 0) {
                donkeyJumpOffset = 0;
                donkeyJumpVelocity = 0;
            }
        }
        donkeyPlayerY = donkeyPlatformY[donkeyLevel] - 12 + donkeyJumpOffset;
    }

    if(donkeyLevel == 3 && !donkeyClimbing && donkeyPlayerX < 28) {
        donkeyScore += 100 * donkeyRound;
        donkeyRound++;
        if(donkeyScore > stats.donkeyHighScore) stats.donkeyHighScore = donkeyScore;
        saveStats();
        memset(donkeyBarrels, 0, sizeof(donkeyBarrels));
        resetDonkeyPlayerPosition();
        donkeyLastSpawn = now;
    }

    const uint16_t barrelIntervals[3] = {2400, 1800, 1250};
    uint8_t donkeyDifficulty = gameDifficulty[GAME_DONKEY];
    if(now - donkeyLastSpawn >= barrelIntervals[donkeyDifficulty]) {
        spawnDonkeyBarrel();
        donkeyLastSpawn = now;
    }

    bool playerHit = false;
    const uint8_t barrelBaseSpeed[3] = {1, 2, 3};
    int barrelSpeed = barrelBaseSpeed[donkeyDifficulty] + min((int)(donkeyRound / 5), 2);
    for(uint8_t i = 0; i < DK_BARREL_COUNT; i++) {
        DonkeyBarrel &barrel = donkeyBarrels[i];
        if(!barrel.active) continue;
        int direction = (barrel.level & 1) ? 1 : -1;
        barrel.x += direction * barrelSpeed;
        if((direction > 0 && barrel.x >= SCREEN_W - 7) || (direction < 0 && barrel.x <= 7)) {
            if(barrel.level == 0) {
                barrel.active = false;
                continue;
            }
            barrel.level--;
            barrel.x = direction > 0 ? SCREEN_W - 7 : 7;
        }
        int barrelY = donkeyPlatformY[barrel.level] - 6;
        if(abs(barrel.x - donkeyPlayerX) < 12 && abs(barrelY - (donkeyPlayerY + 6)) < 12) {
            playerHit = true;
            break;
        }
    }
    if(playerHit) donkeyLoseLife();
    drawDonkeyKong();
}

// ==========================================
// PAC-MAN
// ==========================================
void loadPacMaze() {
    pacPelletsLeft = 0;
    for(uint8_t y = 0; y < PAC_ROWS; y++) {
        for(uint8_t x = 0; x < PAC_COLS; x++) {
            char tile = pgm_read_byte(&pacMazeTemplate[y][x]);
            pacMaze[y][x] = tile;
            if(tile == '.' || tile == 'o') pacPelletsLeft++;
        }
        pacMaze[y][PAC_COLS] = '\0';
    }
}

void resetPacActors() {
    pacX = 1;
    pacY = 13;
    pacDirection = GAME_NONE;
    pacNextDirection = GAME_NONE;
    pacPoweredUntil = 0;
    pacGhostTick = 0;
    for(uint8_t i = 0; i < PAC_GHOST_COUNT; i++) {
        pacGhosts[i].x = 6 + i;
        pacGhosts[i].y = 7;
        pacGhosts[i].direction = i == 0 ? GAME_LEFT : GAME_RIGHT;
    }
    pacGhosts[0].color = TFT_RED;
    pacGhosts[1].color = TFT_CYAN;
    pacGhosts[2].color = TFT_MAGENTA;
}

void resetPacman() {
    pacScore = 0;
    pacLives = 3;
    pacLevel = 1;
    pacGameOver = false;
    loadPacMaze();
    resetPacActors();
    pacLastFrame = millis();
    pacReadyAt = millis() + 500;
    requestRedraw();
}

void setPacDirection(uint8_t direction) {
    if(direction < 4) pacNextDirection = direction;
}

bool pacCanMove(int x, int y, uint8_t direction) {
    if(direction >= 4) return false;
    int nx = x + gameDx[direction];
    int ny = y + gameDy[direction];
    return nx >= 0 && nx < PAC_COLS && ny >= 0 && ny < PAC_ROWS && pacMaze[ny][nx] != '#';
}

void resetPacGhost(uint8_t index) {
    pacGhosts[index].x = 6 + index;
    pacGhosts[index].y = 7;
    pacGhosts[index].direction = index == 0 ? GAME_LEFT : GAME_RIGHT;
}

bool checkPacCollisions() {
    bool powered = (int32_t)(pacPoweredUntil - millis()) > 0;
    for(uint8_t i = 0; i < PAC_GHOST_COUNT; i++) {
        if(pacGhosts[i].x != pacX || pacGhosts[i].y != pacY) continue;
        if(powered) {
            pacScore += 200;
            resetPacGhost(i);
            if(pacScore > stats.pacmanHighScore) stats.pacmanHighScore = pacScore;
        } else {
            if(pacLives > 0) pacLives--;
            if(pacLives == 0) {
                pacGameOver = true;
                if(pacScore > stats.pacmanHighScore) stats.pacmanHighScore = pacScore;
                saveStats();
            } else {
                resetPacActors();
                pacReadyAt = millis() + 700;
            }
            return true;
        }
    }
    return false;
}

void movePacGhost(PacGhost &ghost) {
    uint8_t options[4];
    uint8_t optionCount = 0;
    uint8_t reverse = ghost.direction < 4 ? (ghost.direction + 2) % 4 : GAME_NONE;
    for(uint8_t direction = 0; direction < 4; direction++) {
        if(direction != reverse && pacCanMove(ghost.x, ghost.y, direction)) options[optionCount++] = direction;
    }
    if(optionCount == 0) {
        for(uint8_t direction = 0; direction < 4; direction++) {
            if(pacCanMove(ghost.x, ghost.y, direction)) options[optionCount++] = direction;
        }
    }
    if(optionCount == 0) return;

    uint8_t selected = options[random(optionCount)];
    bool powered = (int32_t)(pacPoweredUntil - millis()) > 0;
    const uint8_t trackingRoll[3] = {2, 4, 10};
    if(random(trackingRoll[gameDifficulty[GAME_PACMAN]]) != 0) {
        int bestDistance = powered ? -1 : 1000;
        for(uint8_t i = 0; i < optionCount; i++) {
            uint8_t direction = options[i];
            int nx = ghost.x + gameDx[direction];
            int ny = ghost.y + gameDy[direction];
            int distance = abs(nx - pacX) + abs(ny - pacY);
            if((!powered && distance < bestDistance) || (powered && distance > bestDistance)) {
                bestDistance = distance;
                selected = direction;
            }
        }
    }
    ghost.direction = selected;
    ghost.x += gameDx[selected];
    ghost.y += gameDy[selected];
}

void drawPacActor(int x, int y, uint8_t direction) {
    tft.fillCircle(x, y, 6, TFT_YELLOW);
    if(direction == GAME_LEFT) tft.fillTriangle(x, y, x - 7, y - 4, x - 7, y + 4, TFT_BLACK);
    else if(direction == GAME_UP) tft.fillTriangle(x, y, x - 4, y - 7, x + 4, y - 7, TFT_BLACK);
    else if(direction == GAME_DOWN) tft.fillTriangle(x, y, x - 4, y + 7, x + 4, y + 7, TFT_BLACK);
    else tft.fillTriangle(x, y, x + 7, y - 4, x + 7, y + 4, TFT_BLACK);
}

void drawPacGhost(const PacGhost &ghost, int x, int y, bool powered) {
    uint16_t color = powered ? TFT_BLUE : ghost.color;
    tft.fillCircle(x, y - 2, 6, color);
    tft.fillRect(x - 6, y - 2, 13, 7, color);
    tft.fillTriangle(x - 6, y + 5, x - 2, y + 5, x - 4, y + 8, color);
    tft.fillTriangle(x, y + 5, x + 5, y + 5, x + 2, y + 8, color);
    tft.fillCircle(x - 2, y - 3, 1, TFT_WHITE);
    tft.fillCircle(x + 3, y - 3, 1, TFT_WHITE);
}

void drawPacman() {
    const int mazeX = 15;
    const int mazeY = 37;
    const int tile = 14;
    tft.fillRect(0, 20, SCREEN_W, 252, TFT_BLACK);

    char buf[48];
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    sprintf(buf, "SCORE %lu  LIFE %u  LV %u", (unsigned long)pacScore, pacLives, pacLevel);
    tft.drawString(buf, 7, 24, 1);
    tft.setTextDatum(TR_DATUM);
    sprintf(buf, "BEST %lu", (unsigned long)stats.pacmanHighScore);
    tft.drawString(buf, 233, 24, 1);

    for(uint8_t y = 0; y < PAC_ROWS; y++) {
        for(uint8_t x = 0; x < PAC_COLS; x++) {
            int px = mazeX + x * tile;
            int py = mazeY + y * tile;
            char cell = pacMaze[y][x];
            if(cell == '#') {
                tft.fillRect(px + 1, py + 1, tile - 2, tile - 2, TFT_NAVY);
                tft.drawRect(px + 2, py + 2, tile - 4, tile - 4, TFT_BLUE);
            } else if(cell == '.') {
                tft.fillCircle(px + tile / 2, py + tile / 2, 1, TFT_YELLOW);
            } else if(cell == 'o') {
                tft.fillCircle(px + tile / 2, py + tile / 2, 3, TFT_WHITE);
            }
        }
    }

    int playerX = mazeX + pacX * tile + tile / 2;
    int playerY = mazeY + pacY * tile + tile / 2;
    drawPacActor(playerX, playerY, pacDirection);
    bool powered = (int32_t)(pacPoweredUntil - millis()) > 0;
    for(uint8_t i = 0; i < PAC_GHOST_COUNT; i++) {
        int gx = mazeX + pacGhosts[i].x * tile + tile / 2;
        int gy = mazeY + pacGhosts[i].y * tile + tile / 2;
        drawPacGhost(pacGhosts[i], gx, gy, powered);
    }

    if(pacGameOver) {
        tft.fillRect(30, 123, 180, 58, TFT_RED);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(TFT_WHITE, TFT_RED);
        tft.drawString("GAME OVER", 120, 143, 4);
        tft.drawString("TAP TO RESTART", 120, 169, 2);
    }
}

void updatePacman() {
    uint32_t now = millis();
    if(uiDirty) {
        drawStatusBar("PAC-MAN");
        drawTouchButton(8, 278, 52, 34, "LEFT");
        drawTouchButton(64, 278, 52, 34, "UP");
        drawTouchButton(120, 278, 52, 34, "DOWN");
        drawTouchButton(176, 278, 56, 34, "RIGHT");
        drawPacman();
        uiDirty = false;
    }
    if(pacGameOver || (int32_t)(now - pacReadyAt) < 0 || now - pacLastFrame < 135) return;
    pacLastFrame = now;

    if(pacCanMove(pacX, pacY, pacNextDirection)) pacDirection = pacNextDirection;
    if(pacCanMove(pacX, pacY, pacDirection)) {
        pacX += gameDx[pacDirection];
        pacY += gameDy[pacDirection];
    }

    char &tile = pacMaze[pacY][pacX];
    if(tile == '.' || tile == 'o') {
        bool powerPellet = tile == 'o';
        tile = ' ';
        if(pacPelletsLeft > 0) pacPelletsLeft--;
        pacScore += powerPellet ? 50 : 10;
        if(powerPellet) pacPoweredUntil = now + 6000;
        if(pacScore > stats.pacmanHighScore) stats.pacmanHighScore = pacScore;
    }

    if(checkPacCollisions()) {
        drawPacman();
        return;
    }
    if(pacPelletsLeft == 0) {
        pacScore += 500;
        pacLevel++;
        if(pacScore > stats.pacmanHighScore) stats.pacmanHighScore = pacScore;
        saveStats();
        loadPacMaze();
        resetPacActors();
        pacReadyAt = now + 700;
        drawPacman();
        return;
    }

    pacGhostTick++;
    bool moveGhosts = gameDifficulty[GAME_PACMAN] != 0 || (pacGhostTick % 2 == 0);
    if(moveGhosts) {
        for(uint8_t i = 0; i < PAC_GHOST_COUNT; i++) movePacGhost(pacGhosts[i]);
    }
    checkPacCollisions();
    drawPacman();
}

// ==========================================
// HELPERS, DRAWING & UTILITIES
// ==========================================
uint16_t readTouchCommand(uint8_t commandByte) {
    SPI.transfer(commandByte);
    uint16_t hi = SPI.transfer(0x00);
    uint16_t lo = SPI.transfer(0x00);
    return ((hi << 8) | lo) >> 3;
}

bool readTouchRawSingle(RawTouchPoint &point) {
    digitalWrite(PIN_TFT_CS, HIGH);
    SPI.beginTransaction(SPISettings(2500000, MSBFIRST, SPI_MODE0));
    digitalWrite(PIN_TOUCH_CS, LOW);

    uint16_t z1 = readTouchCommand(0xB1);
    uint16_t z2 = readTouchCommand(0xC1);
    uint16_t x = readTouchCommand(0xD1);
    uint16_t y = readTouchCommand(0x91);
    SPI.transfer(0x00);

    digitalWrite(PIN_TOUCH_CS, HIGH);
    SPI.endTransaction();

    int32_t pressure = (int32_t)z1 + 4095 - z2;
    if(z1 < 20 || pressure < TOUCH_PRESSURE_MIN || x <= 10 || y <= 10 || x >= 4085 || y >= 4085) {
        return false;
    }

    point.x = x;
    point.y = y;
    point.z = pressure;
    return true;
}

bool readTouchRaw(RawTouchPoint &point) {
    RawTouchPoint samples[4];
    uint8_t count = 0;

    for(uint8_t i = 0; i < 4; i++) {
        if(readTouchRawSingle(samples[count])) {
            count++;
        }
    }

    if(count == 0) {
        return false;
    }

    int32_t sumX = 0;
    int32_t sumY = 0;
    int32_t sumZ = 0;
    for(uint8_t i = 0; i < count; i++) {
        sumX += samples[i].x;
        sumY += samples[i].y;
        sumZ += samples[i].z;
    }

    point.x = sumX / count;
    point.y = sumY / count;
    point.z = sumZ / count;
    return true;
}

int32_t mapTouchClamped(int32_t value, int32_t inMin, int32_t inMax, int32_t outMin, int32_t outMax) {
    if(inMax == inMin) {
        return outMin;
    }
    value = constrain(value, min(inMin, inMax), max(inMin, inMax));
    return (value - inMin) * (outMax - outMin) / (inMax - inMin) + outMin;
}

bool touchRawToScreen(const RawTouchPoint &raw, int32_t &screenX, int32_t &screenY) {
    if(!tCal.valid || tCal.xMax <= tCal.xMin || tCal.yMax <= tCal.yMin) {
        return false;
    }

    int32_t rawX = tCal.swapXY ? raw.y : raw.x;
    int32_t rawY = tCal.swapXY ? raw.x : raw.y;

    screenX = mapTouchClamped(rawX, tCal.xMin, tCal.xMax, 0, SCREEN_W - 1);
    screenY = mapTouchClamped(rawY, tCal.yMin, tCal.yMax, 0, SCREEN_H - 1);

    if(tCal.invertX) screenX = (SCREEN_W - 1) - screenX;
    if(tCal.invertY) screenY = (SCREEN_H - 1) - screenY;

    return true;
}

void drawCalibrationTarget(int x, int y) {
    tft.drawFastHLine(x - 12, y, 25, TFT_RED);
    tft.drawFastVLine(x, y - 12, 25, TFT_RED);
    tft.drawCircle(x, y, 8, TFT_RED);
}

void waitTouchRelease() {
    RawTouchPoint raw;
    while(readTouchRaw(raw)) { yield(); }
}

bool readStableTouch(RawTouchPoint &out, uint32_t timeoutMs) {
    uint32_t start = millis();
    int32_t sumX = 0;
    int32_t sumY = 0;
    int32_t sumZ = 0;
    uint8_t samples = 0;
    uint32_t lastSample = 0;

    while(millis() - start < timeoutMs) {
        RawTouchPoint p;
        if(millis() - lastSample >= 4 && readTouchRaw(p)) {
            sumX += p.x;
            sumY += p.y;
            sumZ += p.z;
            samples++;
            lastSample = millis();
            if(samples >= 18) {
                out.x = sumX / samples;
                out.y = sumY / samples;
                out.z = sumZ / samples;
                return true;
            }
        }
        yield();
    }
    return false;
}

void loadTouchCalibration() {
    const char prefix = configLandscape ? 'l' : 'p';
    char key[10];

    prefs.begin("mtouch", true);
    snprintf(key, sizeof(key), "%cvalid", prefix);
    bool hasOrientationCalibration = prefs.isKey(key);

    if(!configLandscape && !hasOrientationCalibration) {
        // Keep the calibration already created by earlier firmware versions.
        tCal.xMin = prefs.getUInt("xmin", 0);
        tCal.yMin = prefs.getUInt("ymin", 0);
        tCal.xMax = prefs.getUInt("xmax", 0);
        tCal.yMax = prefs.getUInt("ymax", 0);
        tCal.swapXY = prefs.getBool("swap", false);
        tCal.invertX = prefs.getBool("invx", false);
        tCal.invertY = prefs.getBool("invy", false);
        tCal.valid = prefs.getBool("valid", false) && prefs.getUInt("ver", 0) == TOUCH_CAL_VERSION;
    } else {
        snprintf(key, sizeof(key), "%cxmin", prefix); tCal.xMin = prefs.getUInt(key, 0);
        snprintf(key, sizeof(key), "%cymin", prefix); tCal.yMin = prefs.getUInt(key, 0);
        snprintf(key, sizeof(key), "%cxmax", prefix); tCal.xMax = prefs.getUInt(key, 0);
        snprintf(key, sizeof(key), "%cymax", prefix); tCal.yMax = prefs.getUInt(key, 0);
        snprintf(key, sizeof(key), "%cswap", prefix); tCal.swapXY = prefs.getBool(key, false);
        snprintf(key, sizeof(key), "%cinvx", prefix); tCal.invertX = prefs.getBool(key, false);
        snprintf(key, sizeof(key), "%cinvy", prefix); tCal.invertY = prefs.getBool(key, false);
        snprintf(key, sizeof(key), "%cvalid", prefix); tCal.valid = prefs.getBool(key, false);
        snprintf(key, sizeof(key), "%cver", prefix);
        tCal.valid = tCal.valid && prefs.getUInt(key, 0) == TOUCH_CAL_VERSION;
    }
    prefs.end();
}

void saveTouchCalibration() {
    const char prefix = configLandscape ? 'l' : 'p';
    char key[10];

    prefs.begin("mtouch", false);
    snprintf(key, sizeof(key), "%cver", prefix); prefs.putUInt(key, TOUCH_CAL_VERSION);
    snprintf(key, sizeof(key), "%cxmin", prefix); prefs.putUInt(key, tCal.xMin);
    snprintf(key, sizeof(key), "%cymin", prefix); prefs.putUInt(key, tCal.yMin);
    snprintf(key, sizeof(key), "%cxmax", prefix); prefs.putUInt(key, tCal.xMax);
    snprintf(key, sizeof(key), "%cymax", prefix); prefs.putUInt(key, tCal.yMax);
    snprintf(key, sizeof(key), "%cswap", prefix); prefs.putBool(key, tCal.swapXY);
    snprintf(key, sizeof(key), "%cinvx", prefix); prefs.putBool(key, tCal.invertX);
    snprintf(key, sizeof(key), "%cinvy", prefix); prefs.putBool(key, tCal.invertY);
    snprintf(key, sizeof(key), "%cvalid", prefix); prefs.putBool(key, tCal.valid);
    prefs.end();
}

void runCalibration() {
    const int targetX[4] = {20, SCREEN_W - 21, SCREEN_W - 21, 20};
    const int targetY[4] = {20, 20, SCREEN_H - 21, SCREEN_H - 21};
    RawTouchPoint raw[4];

    for(int i = 0; i < 4; i++) {
        tft.fillScreen(TFT_BLACK);
        tft.setTextColor(TFT_WHITE);
        tft.setTextDatum(MC_DATUM);
        tft.drawString("CALIBRATION", 120, 70, 4);
        tft.drawString("Tap the crosshair", 120, 110, 2);
        drawCalibrationTarget(targetX[i], targetY[i]);

        waitTouchRelease();
        if(!readStableTouch(raw[i], 15000)) {
            tft.fillScreen(TFT_BLACK);
            tft.drawString("TOUCH TIMEOUT", 120, 160, 4);
            delay(1000);
            return;
        }
        waitTouchRelease();
    }

    int32_t leftRawX = ((int32_t)raw[0].x + raw[3].x) / 2;
    int32_t rightRawX = ((int32_t)raw[1].x + raw[2].x) / 2;
    int32_t topRawY = ((int32_t)raw[0].y + raw[1].y) / 2;
    int32_t bottomRawY = ((int32_t)raw[3].y + raw[2].y) / 2;

    int32_t leftRawY = ((int32_t)raw[0].y + raw[3].y) / 2;
    int32_t rightRawY = ((int32_t)raw[1].y + raw[2].y) / 2;
    int32_t topRawX = ((int32_t)raw[0].x + raw[1].x) / 2;
    int32_t bottomRawX = ((int32_t)raw[3].x + raw[2].x) / 2;

    int32_t noSwapScore = abs(rightRawX - leftRawX) + abs(bottomRawY - topRawY);
    int32_t swapScore = abs(rightRawY - leftRawY) + abs(bottomRawX - topRawX);
    tCal.swapXY = swapScore > noSwapScore;

    int32_t rawLeft = tCal.swapXY ? leftRawY : leftRawX;
    int32_t rawRight = tCal.swapXY ? rightRawY : rightRawX;
    int32_t rawTop = tCal.swapXY ? topRawX : topRawY;
    int32_t rawBottom = tCal.swapXY ? bottomRawX : bottomRawY;

    tCal.xMin = min(rawLeft, rawRight);
    tCal.xMax = max(rawLeft, rawRight);
    tCal.yMin = min(rawTop, rawBottom);
    tCal.yMax = max(rawTop, rawBottom);
    tCal.invertX = rawLeft > rawRight;
    tCal.invertY = rawTop > rawBottom;
    tCal.valid = (tCal.xMax - tCal.xMin > 200) && (tCal.yMax - tCal.yMin > 200);

    saveTouchCalibration();

    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(tCal.valid ? TFT_GREEN : TFT_RED);
    tft.drawString(tCal.valid ? "SAVED!" : "CAL FAILED", 120, 160, 4);
    delay(1000);
    changeState(tCal.valid ? STATE_BOOT : STATE_CALIBRATE);
}

void drawPanel(int x, int y, int w, int h) {
    tft.fillRect(x, y, w, h, clrPanel);
    tft.drawRect(x, y, w, h, clrPanelBorder);
    if(themeBeveled && w > 3 && h > 3) {
        tft.drawFastHLine(x + 1, y + 1, w - 2, clrShine);
        tft.drawFastVLine(x + 1, y + 1, h - 2, clrShine);
        tft.drawFastHLine(x + 1, y + h - 2, w - 2, clrShadow);
        tft.drawFastVLine(x + w - 2, y + 1, h - 2, clrShadow);
    }
    tft.setTextColor(clrFg);
}

void drawTouchButton(int x, int y, int w, int h, const char* label, bool inverted) {
    uint16_t fill = inverted ? clrSelected : clrButton;
    uint16_t text = inverted ? clrSelectedText : clrButtonText;
    tft.fillRect(x, y, w, h, fill);
    tft.drawRect(x, y, w, h, inverted ? clrHl : clrPanelBorder);
    if(themeBeveled && w > 3 && h > 3) {
        tft.drawFastHLine(x + 1, y + 1, w - 2, inverted ? clrHl : clrShine);
        tft.drawFastVLine(x + 1, y + 1, h - 2, inverted ? clrHl : clrShine);
        tft.drawFastHLine(x + 1, y + h - 2, w - 2, clrShadow);
        tft.drawFastVLine(x + w - 2, y + 1, h - 2, clrShadow);
    }
    tft.setTextColor(text, fill);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(label, x + w/2, y + h/2 + 2, 2);
    tft.setTextColor(clrFg, clrBg);
}

void flashButton(int x, int y, int w, int h, const char* label) {
    drawTouchButton(x, y, w, h, label, true);
}

void applyTheme() {
    themeBeveled = configTheme >= 3;
    if(configTheme == 0) {
        clrBg = TFT_BLACK;
        clrFg = TFT_GREEN;
        clrHl = TFT_WHITE;
        clrPanel = tft.color565(0, 24, 8);
        clrPanelBorder = TFT_GREEN;
        clrButton = tft.color565(0, 42, 16);
        clrButtonText = tft.color565(125, 255, 150);
        clrSelected = TFT_GREEN;
        clrSelectedText = TFT_BLACK;
        clrStatus = tft.color565(0, 160, 50);
        clrStatusText = TFT_BLACK;
        clrShine = tft.color565(110, 255, 140);
        clrShadow = tft.color565(0, 55, 18);
        clrAccent = TFT_GREEN;
    } else if(configTheme == 1) {
        clrBg = tft.color565(18, 8, 0);
        clrFg = TFT_ORANGE;
        clrHl = TFT_WHITE;
        clrPanel = tft.color565(48, 20, 0);
        clrPanelBorder = TFT_ORANGE;
        clrButton = tft.color565(82, 34, 0);
        clrButtonText = tft.color565(255, 205, 90);
        clrSelected = TFT_ORANGE;
        clrSelectedText = TFT_BLACK;
        clrStatus = tft.color565(220, 90, 0);
        clrStatusText = TFT_BLACK;
        clrShine = tft.color565(255, 220, 120);
        clrShadow = tft.color565(80, 28, 0);
        clrAccent = TFT_YELLOW;
    } else if(configTheme == 2) {
        clrBg = tft.color565(4, 7, 24);
        clrFg = TFT_CYAN;
        clrHl = TFT_MAGENTA;
        clrPanel = tft.color565(10, 20, 52);
        clrPanelBorder = TFT_CYAN;
        clrButton = tft.color565(22, 32, 82);
        clrButtonText = TFT_WHITE;
        clrSelected = TFT_MAGENTA;
        clrSelectedText = TFT_WHITE;
        clrStatus = tft.color565(22, 52, 165);
        clrStatusText = TFT_WHITE;
        clrShine = TFT_CYAN;
        clrShadow = tft.color565(20, 10, 65);
        clrAccent = TFT_YELLOW;
    } else if(configTheme == 3) {
        clrBg = tft.color565(195, 226, 250);
        clrFg = tft.color565(8, 38, 80);
        clrHl = tft.color565(255, 125, 20);
        clrPanel = tft.color565(238, 250, 255);
        clrPanelBorder = tft.color565(45, 115, 200);
        clrButton = tft.color565(72, 155, 230);
        clrButtonText = TFT_WHITE;
        clrSelected = tft.color565(255, 135, 35);
        clrSelectedText = TFT_WHITE;
        clrStatus = tft.color565(25, 82, 185);
        clrStatusText = TFT_WHITE;
        clrShine = TFT_WHITE;
        clrShadow = tft.color565(25, 82, 145);
        clrAccent = tft.color565(35, 195, 190);
    } else if(configTheme == 4) {
        clrBg = tft.color565(255, 214, 238);
        clrFg = tft.color565(70, 25, 100);
        clrHl = TFT_YELLOW;
        clrPanel = tft.color565(255, 244, 252);
        clrPanelBorder = tft.color565(205, 65, 145);
        clrButton = tft.color565(230, 75, 160);
        clrButtonText = TFT_WHITE;
        clrSelected = tft.color565(45, 215, 215);
        clrSelectedText = tft.color565(60, 20, 90);
        clrStatus = tft.color565(125, 55, 180);
        clrStatusText = TFT_WHITE;
        clrShine = tft.color565(255, 230, 250);
        clrShadow = tft.color565(145, 35, 105);
        clrAccent = TFT_YELLOW;
    } else {
        clrBg = tft.color565(226, 235, 214);
        clrFg = tft.color565(15, 40, 90);
        clrHl = tft.color565(255, 135, 20);
        clrPanel = TFT_WHITE;
        clrPanelBorder = tft.color565(45, 90, 175);
        clrButton = tft.color565(50, 105, 205);
        clrButtonText = TFT_WHITE;
        clrSelected = tft.color565(75, 165, 65);
        clrSelectedText = TFT_WHITE;
        clrStatus = tft.color565(30, 75, 180);
        clrStatusText = TFT_WHITE;
        clrShine = tft.color565(175, 210, 255);
        clrShadow = tft.color565(20, 55, 130);
        clrAccent = tft.color565(245, 130, 25);
    }
    uiDirty = true;
}

void applyScreenOrientation() {
    tft.setUiOrientation(configLandscape);
    ts.setRotation(configLandscape ? 1 : 0);
    loadTouchCalibration();
    touchWasPressed = false;
    ensureMenuVisible();
    requestRedraw();
}

void loadConfig() {
    prefs.begin("mstation", true);
    configTheme = constrain(prefs.getInt("th", 0), 0, THEME_COUNT - 1);
    configBrightness = prefs.getInt("br", 255);
    configLandscape = prefs.getBool("land", false);
    configWPM = prefs.getInt("wpm", 15);
    configSound = prefs.getBool("snd", true);
    configLed = prefs.getBool("led", true);
    configStationIDIdx = prefs.getInt("sid", 0);
    gameDifficulty[GAME_FLAPPY] = constrain(prefs.getUChar("df", 1), 0, 2);
    gameDifficulty[GAME_2048] = constrain(prefs.getUChar("d2048", 1), 0, 2);
    gameDifficulty[GAME_SIMON] = constrain(prefs.getUChar("dsimon", 1), 0, 2);
    gameDifficulty[GAME_SPACE] = constrain(prefs.getUChar("dspace", 1), 0, 2);
    gameDifficulty[GAME_DONKEY] = constrain(prefs.getUChar("ddonkey", 1), 0, 2);
    gameDifficulty[GAME_PACMAN] = constrain(prefs.getUChar("dpac", 1), 0, 2);
    if (configStationIDIdx < 0 || configStationIDIdx >= STATION_ID_COUNT) configStationIDIdx = 0;
    prefs.end();
    applyTheme();
}

void saveConfig() {
    prefs.begin("mstation", false);
    prefs.putInt("th", configTheme);
    prefs.putInt("br", configBrightness);
    prefs.putBool("land", configLandscape);
    prefs.putInt("wpm", configWPM);
    prefs.putBool("snd", configSound);
    prefs.putBool("led", configLed);
    prefs.putInt("sid", configStationIDIdx);
    prefs.putUChar("df", gameDifficulty[GAME_FLAPPY]);
    prefs.putUChar("d2048", gameDifficulty[GAME_2048]);
    prefs.putUChar("dsimon", gameDifficulty[GAME_SIMON]);
    prefs.putUChar("dspace", gameDifficulty[GAME_SPACE]);
    prefs.putUChar("ddonkey", gameDifficulty[GAME_DONKEY]);
    prefs.putUChar("dpac", gameDifficulty[GAME_PACMAN]);
    prefs.end();
}

void loadStats() {
    prefs.begin("mstats", true);
    stats.charsTyped = prefs.getUInt("chr", 0);
    stats.accuracySum = prefs.getUInt("asum", 0);
    stats.accuracyCount = prefs.getUInt("acnt", 0);
    stats.practiceTimeSec = prefs.getUInt("pts", 0);
    stats.fastestWPM = prefs.getUInt("fwpm", 0);
    stats.longestSessionSec = prefs.getUInt("lsess", 0);
    stats.flappyHighScore = prefs.getUInt("flap", 0);
    stats.game2048HighScore = prefs.getUInt("g2048", 0);
    stats.simonHighScore = prefs.getUInt("simon", 0);
    stats.spaceHighScore = prefs.getUInt("space", 0);
    stats.donkeyHighScore = prefs.getUInt("donkey", 0);
    stats.pacmanHighScore = prefs.getUInt("pacman", 0);
    quizHighScore = prefs.getInt("quizhs", 0);
    prefs.end();
}

void saveStats() {
    prefs.begin("mstats", false);
    prefs.putUInt("chr", stats.charsTyped);
    prefs.putUInt("asum", stats.accuracySum);
    prefs.putUInt("acnt", stats.accuracyCount);
    prefs.putUInt("pts", stats.practiceTimeSec);
    prefs.putUInt("fwpm", stats.fastestWPM);
    prefs.putUInt("lsess", stats.longestSessionSec);
    prefs.putUInt("flap", stats.flappyHighScore);
    prefs.putUInt("g2048", stats.game2048HighScore);
    prefs.putUInt("simon", stats.simonHighScore);
    prefs.putUInt("space", stats.spaceHighScore);
    prefs.putUInt("donkey", stats.donkeyHighScore);
    prefs.putUInt("pacman", stats.pacmanHighScore);
    prefs.putInt("quizhs", quizHighScore);
    prefs.end();
}

void resetStats() {
    memset(&stats, 0, sizeof(stats));
    quizHighScore = 0;
    saveStats();
}

void factoryReset() {
    prefs.begin("mstation", false); prefs.clear(); prefs.end();
    prefs.begin("mstats", false); prefs.clear(); prefs.end();
    prefs.begin("mtouch", false); prefs.clear(); prefs.end();
    loadConfig();
    loadStats();
    applyScreenOrientation();
    changeState(STATE_CALIBRATE);
}

void changeState(AppState newState) {
    uint32_t now = millis();
    if((currentState == STATE_PRACTICE || currentState == STATE_LEARN || currentState == STATE_TRANSLATE || currentState == STATE_RECEIVE) && sessionStartTime != 0) {
        uint32_t dur = (now - sessionStartTime) / 1000;
        stats.practiceTimeSec += dur;
        if(dur > stats.longestSessionSec) stats.longestSessionSec = dur;
        saveStats();
    }
    if(currentState == STATE_SETTINGS || currentState == STATE_GAME_SETTINGS) {
        saveConfig();
    }
    
    bool keepBuffer = ((currentState == STATE_TEXT_TO_MORSE && newState == STATE_SEND) || 
                       (currentState == STATE_SEND && newState == STATE_TEXT_TO_MORSE));
    previousState = currentState;
    currentState = newState;
    uiDirty = true;
    
    if (!keepBuffer) { textBuffer[0] = '\0'; }
    morseBuffer[0] = '\0';
    
    isTypingMorse = false; pendingCharDecode = false; pendingWordDecode = false;
    isEditingSetting = false;
    isSending = false; quizState = 0;           
    showLearnResult = false; cursorState = false; readingInboxMessage = false;
    spaceTouchDirection = 0;
    donkeyTouchDirection = 0;
    if(newState == STATE_HOME) ensureMenuVisible();
    if(newState == STATE_STATISTICS) statsPage = 0;
    if(newState == STATE_FLAPPY) {
        resetFlappy();
    }
    if(newState == STATE_2048) {
        reset2048();
    }
    if(newState == STATE_SIMON) {
        resetSimon();
    }
    if(newState == STATE_SPACE_FIGHTER) {
        resetSpaceFighter();
    }
    if(newState == STATE_DONKEY_KONG) {
        resetDonkeyKong();
    }
    if(newState == STATE_PACMAN) {
        resetPacman();
    }
    
    updateOutputs(false);
    sessionStartTime = (newState == STATE_PRACTICE || newState == STATE_LEARN || newState == STATE_TRANSLATE || newState == STATE_RECEIVE) ? now : 0;
}

void drawStatusBar(const char* title) {
    tft.fillScreen(clrBg);
    tft.fillRect(0, 0, 240, 20, clrStatus);
    tft.fillRect(0, 20, 240, themeBeveled ? 3 : 1, clrAccent);
    if(themeBeveled) tft.fillRect(0, SCREEN_H - 4, SCREEN_W, 4, clrAccent);
    tft.setTextColor(clrStatusText, clrStatus);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(title, 120, 10, 2);
    if(currentState != STATE_HOME && currentState != STATE_BOOT && currentState != STATE_CALIBRATE) {
        tft.setTextDatum(ML_DATUM);
        tft.drawString("HOME", 4, 10, 1);
    }
    
    tft.setTextDatum(TR_DATUM);
    const char* cStr = "ERR";
    if (commsStatus == COMMS_READY) cStr = "[RDY]";
    else if (commsStatus == COMMS_SENDING) cStr = "[SND]";
    else if (commsStatus == COMMS_RECEIVING) cStr = "[RCV]";
    else if (commsStatus == COMMS_DISABLED) cStr = "[OFF]";
    
    tft.drawString(cStr, 235, 10, 2);
    tft.setTextColor(clrFg, clrBg);
}

void requestRedraw() { uiDirty = true; }

void rgbBegin() {
    pinMode(PIN_RGB_R, OUTPUT);
    pinMode(PIN_RGB_G, OUTPUT);
    pinMode(PIN_RGB_B, OUTPUT);
    setRgb(0, 0, 0);
}

void setRgb(uint8_t r, uint8_t g, uint8_t b) {
    r = min((int)r, RGB_MAX_BRIGHTNESS);
    g = min((int)g, RGB_MAX_BRIGHTNESS);
    b = min((int)b, RGB_MAX_BRIGHTNESS);
#if RGB_COMMON_ANODE
    analogWrite(PIN_RGB_R, 255 - r);
    analogWrite(PIN_RGB_G, 255 - g);
    analogWrite(PIN_RGB_B, 255 - b);
#else
    analogWrite(PIN_RGB_R, r);
    analogWrite(PIN_RGB_G, g);
    analogWrite(PIN_RGB_B, b);
#endif
}

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return tft.color565(min((int)r * 2, 255), min((int)g * 2, 255), min((int)b * 2, 255));
}

void setRgbPlay(uint8_t r, uint8_t g, uint8_t b) {
    rgbPlayR = min((int)r, RGB_MAX_BRIGHTNESS);
    rgbPlayG = min((int)g, RGB_MAX_BRIGHTNESS);
    rgbPlayB = min((int)b, RGB_MAX_BRIGHTNESS);
    if(configLed && currentState == STATE_RGB_PLAY) {
        setRgb(rgbPlayR, rgbPlayG, rgbPlayB);
    }
}

void drawRgbPlayApp() {
    drawStatusBar("RGB PLAY");
    setRgbPlay(rgbPlayR, rgbPlayG, rgbPlayB);

    const uint8_t wheel[12][3] = {
        {120,0,0}, {120,45,0}, {120,120,0}, {45,120,0},
        {0,120,0}, {0,120,45}, {0,120,120}, {0,45,120},
        {0,0,120}, {45,0,120}, {120,0,120}, {120,0,45}
    };
    const int wx[12] = {104,132,154,162,154,132,104,76,54,46,54,76};
    const int wy[12] = {42,50,72,100,128,150,158,150,128,100,72,50};

    for(uint8_t i = 0; i < 12; i++) {
        tft.fillCircle(wx[i], wy[i], 13, rgb565(wheel[i][0], wheel[i][1], wheel[i][2]));
        tft.drawCircle(wx[i], wy[i], 13, clrFg);
    }

    tft.fillCircle(104, 100, 30, rgb565(rgbPlayR, rgbPlayG, rgbPlayB));
    tft.drawCircle(104, 100, 31, clrFg);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("TAP", 104, 94, 2);
    tft.drawString("COLOR", 104, 112, 2);

    const char* labels[3] = {"R", "G", "B"};
    uint8_t values[3] = {rgbPlayR, rgbPlayG, rgbPlayB};
    uint16_t colors[3] = {TFT_RED, TFT_GREEN, TFT_BLUE};
    for(uint8_t i = 0; i < 3; i++) {
        int y = 190 + i * 32;
        tft.setTextDatum(TL_DATUM);
        tft.setTextColor(colors[i], clrBg);
        tft.drawString(labels[i], 12, y + 8, 2);
        drawTouchButton(38, y, 36, 26, "-");
        tft.drawRect(82, y, 84, 26, clrFg);
        tft.fillRect(84, y + 2, map(values[i], 0, RGB_MAX_BRIGHTNESS, 0, 80), 22, colors[i]);
        char buf[8];
        sprintf(buf, "%u", values[i]);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(TFT_WHITE, clrBg);
        tft.drawString(buf, 124, y + 14, 2);
        drawTouchButton(174, y, 36, 26, "+");
    }
}

void handleRgbPlayTap(int tx, int ty) {
    const uint8_t wheel[12][3] = {
        {120,0,0}, {120,45,0}, {120,120,0}, {45,120,0},
        {0,120,0}, {0,120,45}, {0,120,120}, {0,45,120},
        {0,0,120}, {45,0,120}, {120,0,120}, {120,0,45}
    };
    const int wx[12] = {104,132,154,162,154,132,104,76,54,46,54,76};
    const int wy[12] = {42,50,72,100,128,150,158,150,128,100,72,50};
    for(uint8_t i = 0; i < 12; i++) {
        int dx = tx - wx[i];
        int dy = ty - wy[i];
        if(dx * dx + dy * dy <= 225) {
            setRgbPlay(wheel[i][0], wheel[i][1], wheel[i][2]);
            requestRedraw();
            return;
        }
    }

    for(uint8_t i = 0; i < 3; i++) {
        int y = 190 + i * 32;
        int value = i == 0 ? rgbPlayR : (i == 1 ? rgbPlayG : rgbPlayB);
        if(hit(tx, ty, 38, y, 36, 26)) value -= 10;
        else if(hit(tx, ty, 174, y, 36, 26)) value += 10;
        else continue;
        value = constrain(value, 0, RGB_MAX_BRIGHTNESS);
        if(i == 0) setRgbPlay(value, rgbPlayG, rgbPlayB);
        else if(i == 1) setRgbPlay(rgbPlayR, value, rgbPlayB);
        else setRgbPlay(rgbPlayR, rgbPlayG, value);
        requestRedraw();
        return;
    }
}

void applyStatusRgb() {
    if(!configLed) {
        setRgb(0, 0, 0);
        return;
    }

    if(commsStatus == COMMS_ERROR) {
        setRgb(120, 0, 0);       // Red: error
    } else if(commsStatus == COMMS_SENDING) {
        setRgb(100, 0, 120);     // Purple: transmitting
    } else if(commsStatus == COMMS_RECEIVING || newMsgNotification) {
        setRgb(255, 255, 255);   // White: notification/received
    } else if(currentState == STATE_FLAPPY || currentState == STATE_2048 || currentState == STATE_SIMON ||
              currentState == STATE_SPACE_FIGHTER || currentState == STATE_DONKEY_KONG || currentState == STATE_PACMAN) {
        setRgb(120, 45, 0);      // Orange: game active
    } else if(currentState == STATE_WEB_MORSE || currentState == STATE_TEXT_TO_MORSE) {
        setRgb(0, 0, 120);       // Blue: web/text mode ready
    } else if(currentState == STATE_RGB_PLAY) {
        setRgb(rgbPlayR, rgbPlayG, rgbPlayB);
    } else if(currentState == STATE_HOME || currentState == STATE_BOOT) {
        setRgb(0, 120, 0);       // Green: ready
    } else {
        setRgb(0, 100, 100);     // Cyan: app active
    }
}

void updateOutputs(bool active) {
    if(active) {
        if(configSound) tone(PIN_BUZZER, 800);
        if(configLed) setRgb(120, 90, 0); // Yellow: Morse/key/output active
    } else {
        noTone(PIN_BUZZER);
        applyStatusRgb();
    }
}

const char* charToMorse(char c) {
    c = toupper(c);
    for(int i = 0; i < MORSE_DICT_SIZE; i++) {
        if(morseDict[i].ch == c) return morseDict[i].code;
    }
    return NULL;
}

char morseToChar(const char* m) {
    if(strlen(m) == 0) return '?';
    for(int i = 0; i < MORSE_DICT_SIZE; i++) {
        if(strcmp(morseDict[i].code, m) == 0) return morseDict[i].ch;
    }
    return '?';
}

void addCharToBuffer(char c) {
    int len = strlen(textBuffer);
    if(len < MAX_TEXT_BUFFER - 1) {
        textBuffer[len] = c;
        textBuffer[len+1] = '\0';
    }
}

void deleteLastChar() {
    int len = strlen(textBuffer);
    if(len > 0) textBuffer[len-1] = '\0';
}

void generateQuizTarget() {
    if(quizDiff == QUIZ_EASY) {
        quizTargetWord[0] = morseDict[random(0, 26)].ch;
        quizTargetWord[1] = '\0';
    } else if(quizDiff == QUIZ_MEDIUM) {
        strcpy(quizTargetWord, wordsList[random(0, WORDS_LIST_SIZE)]);
    } else {
        int len = random(3, 6);
        for(int i=0; i<len; i++) { quizTargetWord[i] = morseDict[random(0, MORSE_DICT_SIZE)].ch; }
        quizTargetWord[len] = '\0';
    }
}

String jsonEscape(const char* src) {
    String out = "";
    while(*src) {
        if(*src == '"' || *src == '\\') out += '\\';
        if(*src >= 32) out += *src;
        src++;
    }
    return out;
}

void initWebServer() {
    webServer.on("/", HTTP_GET, handleWebRoot);
    webServer.on("/status", HTTP_GET, handleWebStatus);
    webServer.on("/set", HTTP_POST, handleWebSetText);
    webServer.on("/morse", HTTP_POST, handleWebSetMorse);
    webServer.on("/clear", HTTP_POST, handleWebClear);
    webServer.on("/send", HTTP_POST, handleWebSend);
    webServer.begin();
    webReady = true;
    applyStatusRgb();
    Serial.print("Web AP: ");
    Serial.print(WEB_AP_SSID);
    Serial.print(" http://");
    Serial.println(WiFi.softAPIP());
}

void handleWebRoot() {
    static const char page[] PROGMEM = R"rawliteral(
<!doctype html><html><head><meta name=viewport content="width=device-width,initial-scale=1">
<title>Morse Station</title><style>
body{font-family:Arial,sans-serif;background:#07110b;color:#d8ffe0;margin:0;padding:18px}
.box{max-width:520px;margin:auto}textarea{width:100%;height:90px;background:#020;color:#d8ffe0;border:1px solid #2f6;padding:10px;font-size:18px}
button{background:#173;border:1px solid #7f9;color:#fff;padding:12px 14px;margin:6px 4px 6px 0;font-size:16px}
.stat{border:1px solid #284;padding:10px;margin:12px 0;color:#9f9}
</style></head><body><div class=box><h2>ESP Morse Station</h2>
<div class=stat id=s>Loading...</div><h3>Text to Morse</h3><textarea id=t placeholder="Type text here"></textarea><br>
<button onclick=setText()>Send Text To Device</button><button onclick=sendMorse()>Transmit</button><button onclick=clearText()>Clear</button>
<h3>Plain Morse to Text</h3><textarea id=m placeholder="Use . and - with spaces between letters, / between words"></textarea><br>
<button onclick=setMorse()>Decode Morse</button>
<script>
async function refresh(){let r=await fetch('/status');let j=await r.json();s.innerHTML='Text: '+(j.text||'-')+'<br>Morse: '+(j.morse||'-')+'<br>Decoded: '+(j.decoded||'-')+'<br>State: '+j.state+'<br>Scores: Flappy '+j.flappy+' | 2048 '+j.g2048+' | Simon '+j.simon+' | Space '+j.space+' | Donkey '+j.donkey+' | Pac-Man '+j.pacman}
async function post(u,d){await fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:d||''});refresh()}
function setText(){post('/set','text='+encodeURIComponent(t.value))}
function setMorse(){post('/morse','morse='+encodeURIComponent(m.value))}
function sendMorse(){post('/send')}
function clearText(){t.value='';post('/clear')}
setInterval(refresh,2000);refresh();
</script></div></body></html>
)rawliteral";
    webServer.send_P(200, "text/html", page);
}

void handleWebStatus() {
    String json = "{";
    json += "\"text\":\"" + jsonEscape(textBuffer) + "\",";
    json += "\"morse\":\"" + jsonEscape(webMorseBuffer) + "\",";
    json += "\"decoded\":\"" + jsonEscape(webDecodedBuffer) + "\",";
    json += "\"state\":" + String((int)currentState) + ",";
    json += "\"flappy\":" + String(stats.flappyHighScore) + ",";
    json += "\"g2048\":" + String(stats.game2048HighScore) + ",";
    json += "\"simon\":" + String(stats.simonHighScore) + ",";
    json += "\"space\":" + String(stats.spaceHighScore) + ",";
    json += "\"donkey\":" + String(stats.donkeyHighScore) + ",";
    json += "\"pacman\":" + String(stats.pacmanHighScore) + ",";
    json += "\"ip\":\"" + WiFi.softAPIP().toString() + "\"";
    json += "}";
    webServer.send(200, "application/json", json);
}

void handleWebSetText() {
    String text = webServer.arg("text");
    text.toUpperCase();
    text.toCharArray(textBuffer, MAX_TEXT_BUFFER);
    currentState = STATE_TEXT_TO_MORSE;
    previousState = STATE_HOME;
    morseBuffer[0] = '\0';
    uiDirty = true;
    webServer.send(200, "text/plain", "OK");
}

void handleWebSetMorse() {
    String morse = webServer.arg("morse");
    String clean = "";
    for(size_t i = 0; i < morse.length() && clean.length() < sizeof(webMorseBuffer) - 1; i++) {
        char c = morse[i];
        if(c == '.' || c == '-' || c == '/' || c == ' ') {
            clean += c;
        }
    }
    clean.toCharArray(webMorseBuffer, sizeof(webMorseBuffer));
    decodePlainMorse(webMorseBuffer, webDecodedBuffer, sizeof(webDecodedBuffer));
    strncpy(textBuffer, webDecodedBuffer, MAX_TEXT_BUFFER - 1);
    textBuffer[MAX_TEXT_BUFFER - 1] = '\0';
    currentState = STATE_WEB_MORSE;
    previousState = STATE_HOME;
    morseBuffer[0] = '\0';
    uiDirty = true;
    webServer.send(200, "text/plain", "OK");
}

void handleWebClear() {
    textBuffer[0] = '\0';
    morseBuffer[0] = '\0';
    webMorseBuffer[0] = '\0';
    webDecodedBuffer[0] = '\0';
    uiDirty = true;
    webServer.send(200, "text/plain", "OK");
}

void handleWebSend() {
    if(strlen(textBuffer) > 0) {
        changeState(STATE_SEND);
        webServer.send(200, "text/plain", "SENDING");
    } else {
        webServer.send(400, "text/plain", "EMPTY");
    }
}

void decodePlainMorse(const char* morse, char* out, size_t outSize) {
    out[0] = '\0';
    char token[12] = "";
    uint8_t tokenLen = 0;
    size_t outLen = 0;

    for(size_t i = 0; ; i++) {
        char c = morse[i];
        bool end = c == '\0';
        if(c == '.' || c == '-') {
            if(tokenLen < sizeof(token) - 1) {
                token[tokenLen++] = c;
                token[tokenLen] = '\0';
            }
        }

        if(c == ' ' || c == '/' || end) {
            if(tokenLen > 0 && outLen < outSize - 1) {
                char decoded = morseToChar(token);
                out[outLen++] = decoded;
                out[outLen] = '\0';
                tokenLen = 0;
                token[0] = '\0';
            }
            if(c == '/' && outLen < outSize - 1) {
                out[outLen++] = ' ';
                out[outLen] = '\0';
            }
        }

        if(end) break;
    }
}

void drawWebMorseApp() {
    drawStatusBar("WEB MORSE");
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(clrFg, clrBg);
    tft.drawString("Open: 192.168.4.1", 10, 30, 2);
    tft.drawString("MORSE:", 10, 58, 2);
    drawPanel(10, 78, 220, 80);
    String m = String(webMorseBuffer);
    int row = 0;
    for(int off = 0; off < m.length() && row < 4; off += 24) {
        tft.drawString(m.substring(off, off + 24).c_str(), 16, 86 + row * 18, 2);
        row++;
    }

    tft.drawString("TEXT:", 10, 172, 2);
    drawPanel(10, 192, 220, 58);
    String d = String(webDecodedBuffer);
    row = 0;
    for(int off = 0; off < d.length() && row < 3; off += 24) {
        tft.drawString(d.substring(off, off + 24).c_str(), 16, 200 + row * 18, 2);
        row++;
    }
    drawTouchButton(40, 270, 160, 35, "REFRESH");
}

void broadcastMessage(const char* msg) {
    commsStatus = COMMS_SENDING;
    applyStatusRgb();
    MessagePacket packet;
    strncpy(packet.senderID, stationIDList[configStationIDIdx], 12);
    strncpy(packet.text, msg, 64);
    packet.timestamp = millis();
    esp_now_send(broadcastAddress, (uint8_t *) &packet, sizeof(packet));
}
