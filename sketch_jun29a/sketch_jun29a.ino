#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <Preferences.h>

// ==========================================
// PIN CONFIGURATION
// ==========================================
#define PIN_KEY     13
#define PIN_UP      14
#define PIN_DOWN    27
#define PIN_SELECT  26
#define PIN_BACK    25
#define PIN_BUZZER  33
#define PIN_LED     32

// Touch Controller Pins (XPT2046)
#define PIN_T_CS    21
// Note: Shared SPI pins are CLK=18, MOSI=23, MISO=19

// ==========================================
// CONSTANTS & SETTINGS
// ==========================================
#define BUTTON_DEBOUNCE_MS   50
#define BUTTON_HOLD_MS       500
#define BUTTON_REPEAT_MS     150
#define BACK_LONG_PRESS_MS   2000

#define MAX_TEXT_BUFFER      256
#define MAX_MORSE_BUFFER     16

#define TOUCH_DEBOUNCE_MS    80

// ==========================================
// ENUMS
// ==========================================
enum AppState {
    STATE_BOOT,
    STATE_HOME,
    STATE_LEARN,
    STATE_PRACTICE,
    STATE_TRANSLATE,
    STATE_TEXT_TO_MORSE,
    STATE_SEND,
    STATE_RECEIVE,
    STATE_STATISTICS,
    STATE_SETTINGS,
    STATE_ABOUT,
    STATE_CALIBRATE // New touch calibration system state
};

enum QuizDifficulty {
    QUIZ_EASY,
    QUIZ_MEDIUM,
    QUIZ_HARD
};

enum SettingsItem {
    SET_THEME,
    SET_BRIGHTNESS,
    SET_WPM,
    SET_SOUND,
    SET_LED,
    SET_RESET_STATS,
    SET_FACTORY_RESET,
    SET_COUNT
};

// ==========================================
// STRUCTS
// ==========================================
struct MorseMapping {
    char ch;
    const char* code;
};

struct DeviceStats {
    uint32_t charsTyped;
    uint32_t accuracySum;
    uint32_t accuracyCount;
    uint32_t practiceTimeSec;
    uint32_t fastestWPM;
    uint32_t longestSessionSec;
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

// New structure for handling calibrated touch data coordinates
struct TouchCalibrationData {
    uint16_t xMin;
    uint16_t xMax;
    uint16_t yMin;
    uint16_t yMax;
    bool isValid;
};

// ==========================================
// GLOBALS
// ==========================================
TFT_eSPI tft = TFT_eSPI();
Preferences prefs;
DeviceStats stats;
TouchCalibrationData touchCalib;

AppState currentState = STATE_BOOT;
AppState previousState = STATE_HOME;

uint16_t clrBg = TFT_BLACK;
uint16_t clrFg = TFT_GREEN;
uint16_t clrHl = TFT_WHITE;

int configTheme = 0; // 0=Military, 1=Amber, 2=Cyan
int configBrightness = 255;
int configWPM = 15;
bool configSound = true;
bool configLed = true;

ButtonState btnUp = {PIN_UP, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnDown = {PIN_DOWN, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnSelect = {PIN_SELECT, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnBack = {PIN_BACK, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};
ButtonState btnKey = {PIN_KEY, HIGH, HIGH, 0, 0, false, false, 0, false, false, false, false};

int menuIndex = 0;
const int MENU_ITEMS = 9;
const char* menuNames[MENU_ITEMS] = {
    "Learn", "Practice", "Translate", "Text to Morse", 
    "Send", "Receive", "Statistics", "Settings", "About"
};

int settingsIndex = 0;
bool isEditingSetting = false;

char textBuffer[MAX_TEXT_BUFFER] = "";
char morseBuffer[MAX_MORSE_BUFFER] = "";

uint32_t sessionStartTime = 0;
bool uiDirty = true;
uint32_t cursorBlinkTime = 0;
bool cursorState = false;

// Morse Engine variables
uint32_t unitTimeMs = 80;
uint32_t keyPressTime = 0;
uint32_t keyReleaseTime = 0;
bool isTypingMorse = false;
bool pendingCharDecode = false;
bool pendingWordDecode = false;

// Touch Navigation State Tracking
uint32_t lastTouchTime = 0;
int16_t touchX = -1, touchY = -1;
bool isTouchActive = false;

// Sub-mode globals
int learnCharIndex = 0;
int ttmCharIndex = 0;
bool showLearnResult = false;
bool learnIsCorrect = false;

int quizState = 0; // 0=Menu, 1=Playing, 2=GameOver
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

// On-Screen Keyboard Layout for Text-to-Morse Screen Tap Input
const char virtualKeypad[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";

// ==========================================
// PROTOTYPES
// ==========================================
void applyTheme();
void loadConfig();
void saveConfig();
void loadStats();
void saveStats();
void resetStats();
void factoryReset();
void changeState(AppState newState);
void drawStatusBar(const char* title);
void requestRedraw();
void updateOutputs(bool active);
void processMorseInput();
const char* charToMorse(char c);
char morseToChar(const char* m);
void addCharToBuffer(char c);
void deleteLastChar();
void generateQuizTarget();

// Touch Driver Engine Prototypes
bool readRawTouch(uint16_t* x, uint16_t* y);
void processTouchInput();
void loadTouchCalibration();
void saveTouchCalibration();
void executeCalibrationSequence();
void drawTouchButton(int16_t x, int16_t y, int16_t w, int16_t h, const char* label, bool pressed);

// ==========================================
// CORE HARDWARE FUNCTIONS
// ==========================================
void setup() {
    pinMode(PIN_UP, INPUT_PULLUP);
    pinMode(PIN_DOWN, INPUT_PULLUP);
    pinMode(PIN_SELECT, INPUT_PULLUP);
    pinMode(PIN_BACK, INPUT_PULLUP);
    pinMode(PIN_KEY, INPUT_PULLUP);
    
    // Dedicated Touch Controller Chip Select Hardware Init
    pinMode(PIN_T_CS, OUTPUT);
    digitalWrite(PIN_T_CS, HIGH);

    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED, LOW);

    tft.init();
    tft.setRotation(0); // Standard Portrait Layout Structure (240x320)
    
    loadConfig();
    loadStats();
    loadTouchCalibration();
    
    unitTimeMs = 1200 / configWPM;
    
    // Verify touch configuration stability; force execution of auto-calibration state if data missing
    if (!touchCalib.isValid) {
        changeState(STATE_CALIBRATE);
    } else {
        changeState(STATE_BOOT);
    }
}

void loop() {
    uint32_t now = millis();
    
    // ----------------------------------------------------------------------
    // SECTION 1: PHYSICAL HARDWARE BUTTON ENGINE
    // ----------------------------------------------------------------------
    ButtonState* buttons[] = {&btnUp, &btnDown, &btnSelect, &btnBack, &btnKey};
    for(int i = 0; i < 5; i++) {
        ButtonState* b = buttons[i];
        bool reading = digitalRead(b->pin);
        
        b->pressed = false;
        b->repeated = false;
        b->released = false;
        b->longPressed = false;
        
        if(reading != b->lastState) {
            b->lastDebounceTime = now;
        }
        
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

    // Global Long Press Back -> Return Home Configuration Override
    if(btnBack.longPressed && currentState != STATE_HOME && currentState != STATE_BOOT && currentState != STATE_CALIBRATE) {
        changeState(STATE_HOME);
        return;
    }

    // ----------------------------------------------------------------------
    // SECTION 2: PARALLEL TOUCHSCREEN TRANSLATION LAYER
    // ----------------------------------------------------------------------
    processTouchInput();

    // ----------------------------------------------------------------------
    // SECTION 3: SYSTEM FINITE STATE MACHINE OVERVIEW
    // ----------------------------------------------------------------------
    switch(currentState) {
        case STATE_CALIBRATE: {
            executeCalibrationSequence();
            return;
        }

        case STATE_BOOT: {
            tft.fillScreen(clrBg);
            tft.setTextColor(clrFg);
            tft.setTextDatum(MC_DATUM);
            tft.drawString("COMM TERMINAL", 120, 120, 4);
            tft.drawString("INIT SYSTEM...", 120, 160, 2);
            for(int i=0; i<=160; i+=16) {
                tft.drawRect(40, 200, 160, 15, clrFg);
                tft.fillRect(40, 200, i, 15, clrFg);
                delay(40);
            }
            delay(200);
            changeState(STATE_HOME);
            return;
        }

        case STATE_HOME: {
            if(btnUp.pressed || btnUp.repeated) { menuIndex = (menuIndex - 1 + MENU_ITEMS) % MENU_ITEMS; requestRedraw(); }
            if(btnDown.pressed || btnDown.repeated) { menuIndex = (menuIndex + 1) % MENU_ITEMS; requestRedraw(); }
            if(btnSelect.pressed) {
                switch(menuIndex) {
                    case 0: changeState(STATE_LEARN); return;
                    case 1: changeState(STATE_PRACTICE); return;
                    case 2: changeState(STATE_TRANSLATE); return;
                    case 3: changeState(STATE_TEXT_TO_MORSE); return;
                    case 4: changeState(STATE_SEND); return;
                    case 5: changeState(STATE_RECEIVE); return;
                    case 6: changeState(STATE_STATISTICS); return;
                    case 7: changeState(STATE_SETTINGS); return;
                    case 8: changeState(STATE_ABOUT); return;
                }
            }
            if(uiDirty) {
                drawStatusBar("MAIN MENU");
                tft.setTextDatum(TL_DATUM);
                int startY = 40;
                
                for(int i = 0; i < MENU_ITEMS; i++) {
                    int y = startY + (i * 30);
                    if(i == menuIndex) {
                        tft.fillRect(0, y, 240, 26, clrFg);
                        tft.setTextColor(clrBg);
                        tft.drawString(">", 10, y + 4, 2);
                        tft.drawString(menuNames[i], 30, y + 4, 2);
                    } else {
                        tft.setTextColor(clrFg, clrBg);
                        tft.drawString(" ", 10, y + 4, 2);
                        tft.drawString(menuNames[i], 30, y + 4, 2);
                    }
                }
                uiDirty = false;
            }
            break;
        }

        case STATE_LEARN: {
            if(btnUp.pressed || btnUp.repeated) { learnCharIndex = (learnCharIndex - 1 + MORSE_DICT_SIZE) % MORSE_DICT_SIZE; showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnDown.pressed || btnDown.repeated) { learnCharIndex = (learnCharIndex + 1) % MORSE_DICT_SIZE; showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnSelect.pressed) { learnCharIndex = random(0, MORSE_DICT_SIZE); showLearnResult=false; textBuffer[0]='\0'; requestRedraw(); }
            if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            
            processMorseInput();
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
                tft.drawString(title, 120, 110, 4);
                
                tft.drawString("YOUR INPUT:", 120, 150, 2);
                tft.fillRect(40, 165, 160, 35, clrBg);
                tft.drawRect(40, 165, 160, 35, clrFg);
                tft.drawString(morseBuffer, 120, 182, 4);
                
                if(showLearnResult) {
                    tft.setTextColor(learnIsCorrect ? clrHl : clrFg);
                    tft.drawString(learnIsCorrect ? "CORRECT!" : "INCORRECT", 120, 220, 4);
                    tft.setTextColor(clrFg);
                }
                
                // Active touch control panel UI elements
                drawTouchButton(10, 265, 65, 35, "PREV", false);
                drawTouchButton(85, 265, 70, 35, "RANDOM", false);
                drawTouchButton(165, 265, 65, 35, "NEXT", false);
                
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
                
                processMorseInput();
                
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
                    if(quizScore > quizHighScore) quizHighScore = quizScore;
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
                    const char* diffs[] = {"EASY (CHARS)", "MEDIUM (WORDS)", "HARD (MIXED)"};
                    for(int i=0; i<3; i++) {
                        int y = 100 + (i * 40);
                        if(i == quizDiff) {
                            tft.fillRect(30, y-15, 180, 30, clrFg);
                            tft.setTextColor(clrBg);
                            tft.drawString(diffs[i], 120, y, 2);
                        } else {
                            tft.setTextColor(clrFg);
                            tft.drawString(diffs[i], 120, y, 2);
                        }
                    }
                    tft.setTextColor(clrFg);
                    char hs[32];
                    sprintf(hs, "HIGH SCORE: %d", quizHighScore);
                    tft.drawString(hs, 120, 235, 2);
                    
                    drawTouchButton(40, 265, 160, 38, "START QUIZ", false);
                } else if(quizState == 1) {
                    char header[32];
                    sprintf(header, "SCORE: %d  TIME: %ds", quizScore, (int)((quizTimer - now)/1000));
                    tft.drawString(header, 120, 40, 2);
                    tft.drawString("TARGET:", 120, 85, 2);
                    tft.drawString(quizTargetWord, 120, 115, 4);
                    tft.drawString("INPUT:", 120, 165, 2);
                    
                    tft.fillRect(20, 185, 200, 35, clrBg);
                    tft.drawRect(20, 185, 200, 35, clrFg);
                    
                    char dispBuf[48];
                    sprintf(dispBuf, "%s%s", textBuffer, morseBuffer);
                    tft.drawString(dispBuf, 120, 202, 4);
                    
                    drawTouchButton(50, 265, 140, 35, "EXIT QUIZ", false);
                } else if(quizState == 2) {
                    tft.drawString("TIME UP!", 120, 100, 4);
                    char fs[32];
                    sprintf(fs, "SCORE: %d", quizScore);
                    tft.drawString(fs, 120, 160, 4);
                    
                    drawTouchButton(40, 240, 160, 40, "CONTINUE", false);
                }
                uiDirty = false;
            }
            break;
        }

        case STATE_TRANSLATE:
        case STATE_RECEIVE: {
            if(btnBack.pressed && !btnBack.longPressed) {
                deleteLastChar();
                requestRedraw();
            }
            
            processMorseInput();
            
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
                drawStatusBar(currentState == STATE_TRANSLATE ? "TRANSLATE" : "RECEIVE");
                tft.setTextDatum(TL_DATUM);
                tft.drawString("BUFFER:", 10, 30, 2);
                tft.drawRect(10, 50, 220, 130, clrFg);
                
                String disp = String(textBuffer);
                if(cursorState) disp += "_";
                
                int cpl = 22; 
                int offset = 0;
                int row = 0;
                while(offset < disp.length() && row < 7) {
                    String sub = disp.substring(offset, offset + cpl);
                    tft.drawString(sub.c_str(), 15, 55 + (row * 16), 2);
                    offset += cpl;
                    row++;
                }
                
                tft.drawString("MORSE:", 10, 190, 2);
                tft.drawRect(10, 210, 220, 35, clrFg);
                tft.drawString(morseBuffer, 15, 218, 4);
                
                drawTouchButton(15, 265, 100, 38, "BACKSPACE", false);
                drawTouchButton(125, 265, 100, 38, "CLEAR ALL", false);
                uiDirty = false;
            }
            break;
        }

        case STATE_TEXT_TO_MORSE: {
            if(btnUp.pressed || btnUp.repeated) { ttmCharIndex = (ttmCharIndex - 1 + MORSE_DICT_SIZE) % MORSE_DICT_SIZE; requestRedraw(); }
            if(btnDown.pressed || btnDown.repeated) { ttmCharIndex = (ttmCharIndex + 1) % MORSE_DICT_SIZE; requestRedraw(); }
            if(btnSelect.pressed) {
                if(!btnSelect.holdTriggered) {
                    addCharToBuffer(morseDict[ttmCharIndex].ch);
                    requestRedraw();
                }
            }
            if(btnSelect.holdTriggered && strlen(textBuffer) > 0) {
                btnSelect.holdTriggered = false;
                changeState(STATE_SEND);
                return;
            }
            if(btnBack.pressed && !btnBack.longPressed) { deleteLastChar(); requestRedraw(); }

            if(uiDirty) {
                drawStatusBar("TXT 2 MORSE");
                tft.setTextDatum(MC_DATUM);
                
                tft.fillRect(100, 30, 40, 35, clrFg);
                tft.setTextColor(clrBg);
                char cur[2] = {morseDict[ttmCharIndex].ch, '\0'};
                tft.drawString(cur, 120, 47, 4);
                
                tft.setTextColor(clrFg);
                int prv = (ttmCharIndex - 1 + MORSE_DICT_SIZE) % MORSE_DICT_SIZE;
                int nxt = (ttmCharIndex + 1) % MORSE_DICT_SIZE;
                char p[2] = {morseDict[prv].ch, '\0'};
                char n[2] = {morseDict[nxt].ch, '\0'};
                tft.drawString(p, 60, 47, 4);
                tft.drawString(n, 180, 47, 4);
                
                tft.drawString(morseDict[ttmCharIndex].code, 120, 80, 2);
                tft.drawRect(10, 100, 220, 50, clrFg);
                tft.setTextDatum(TL_DATUM);
                
                String disp = String(textBuffer) + "_";
                int cpl = 22; 
                int offset = 0;
                int row = 0;
                while(offset < disp.length() && row < 2) {
                    String sub = disp.substring(offset, offset + cpl);
                    tft.drawString(sub.c_str(), 15, 105 + (row * 18), 2);
                    offset += cpl;
                    row++;
                }
                
                // Draw QWERTY-style/Linear Virtual Keyboard Matrices
                tft.setTextDatum(MC_DATUM);
                tft.drawFastHLine(0, 160, 240, clrFg);
                
                for(int i = 0; i < 26; i++) {
                    int col = i % 9;
                    int r = i / 9;
                    int kx = 12 + (col * 26);
                    int ky = 175 + (r * 26);
                    tft.drawRect(kx - 11, ky - 11, 23, 23, clrFg);
                    char lbl[2] = {virtualKeypad[i], '\0'};
                    tft.drawString(lbl, kx, ky, 2);
                }
                
                // Functional touch utility targets
                drawTouchButton(10, 265, 60, 38, "BACK", false);
                drawTouchButton(75, 265, 55, 38, "SPACE", false);
                drawTouchButton(135, 265, 45, 38, "DEL", false);
                drawTouchButton(185, 265, 45, 38, "SEND", false);
                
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
            if(btnSelect.pressed && !isSending) {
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
                    drawTouchButton(40, 240, 160, 40, "RETURN HOME", false);
                } else {
                    tft.drawString("TRANSMITTING:", 120, 40, 2);
                    tft.drawRect(10, 60, 220, 100, clrFg);
                    tft.setTextDatum(TL_DATUM);
                    
                    int cpl = 22; 
                    int offset = 0;
                    int row = 0;
                    String fullDisp = String(textBuffer);
                    while(offset < fullDisp.length() && row < 5) {
                        String sub = fullDisp.substring(offset, offset + cpl);
                        tft.drawString(sub.c_str(), 15, 68 + (row * 18), 2);
                        offset += cpl;
                        row++;
                    }
                    tft.setTextDatum(MC_DATUM);
                    
                    if(isSending) {
                        char stat[32];
                        sprintf(stat, "PROGRESS: %d/%d", sendTextIndex, (int)strlen(textBuffer));
                        tft.drawString(stat, 120, 185, 2);
                        tft.fillCircle(120, 225, 12, sendIsMark ? clrHl : clrBg);
                        tft.drawCircle(120, 225, 12, clrFg);
                        drawTouchButton(50, 265, 140, 38, "ABORT XMIT", false);
                    } else {
                        drawTouchButton(10, 265, 105, 38, "START XMIT", false);
                        drawTouchButton(125, 265, 105, 38, "CANCEL", false);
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
                tft.setTextDatum(TL_DATUM);
                char buf[64];
                int sy = 45;
                int space = 32;
                
                sprintf(buf, "CHARS TYPED: %u", (uint32_t)stats.charsTyped);
                tft.drawString(buf, 15, sy, 2);
                
                int acc = stats.accuracyCount > 0 ? (stats.accuracySum * 100 / stats.accuracyCount) : 0;
                sprintf(buf, "ACCURACY: %d%%", acc);
                tft.drawString(buf, 15, sy+space, 2);
                
                sprintf(buf, "TIME: %u min", (uint32_t)(stats.practiceTimeSec / 60));
                tft.drawString(buf, 15, sy+space*2, 2);
                
                sprintf(buf, "FASTEST WPM: %u", (uint32_t)stats.fastestWPM);
                tft.drawString(buf, 15, sy+space*3, 2);
                
                sprintf(buf, "LONG SESSION: %um", (uint32_t)(stats.longestSessionSec / 60));
                tft.drawString(buf, 15, sy+space*4, 2);
                
                tft.setTextDatum(MC_DATUM);
                drawTouchButton(40, 255, 160, 40, "MAIN MENU", false);
                uiDirty = false;
            }
            break;
        }

        case STATE_SETTINGS: {
            if(btnUp.pressed || btnUp.repeated) {
                if(isEditingSetting) {
                    switch(settingsIndex) {
                        case SET_THEME: configTheme = (configTheme + 1) % 3; applyTheme(); break;
                        case SET_BRIGHTNESS: configBrightness = min(255, configBrightness + 15); break;
                        case SET_WPM: configWPM = min(50, configWPM + 1); unitTimeMs = 1200 / configWPM; break;
                        case SET_SOUND: configSound = !configSound; break;
                        case SET_LED: configLed = !configLed; break;
                        case SET_RESET_STATS: break;
                        case SET_FACTORY_RESET: break;
                    }
                } else {
                    settingsIndex = (settingsIndex - 1 + SET_COUNT) % SET_COUNT;
                }
                requestRedraw();
            }
            if(btnDown.pressed || btnDown.repeated) {
                if(isEditingSetting) {
                    switch(settingsIndex) {
                        case SET_THEME: configTheme = (configTheme - 1 + 3) % 3; applyTheme(); break;
                        case SET_BRIGHTNESS: configBrightness = max(0, configBrightness - 15); break;
                        case SET_WPM: configWPM = max(5, configWPM - 1); unitTimeMs = 1200 / configWPM; break;
                        case SET_SOUND: configSound = !configSound; break;
                        case SET_LED: configLed = !configLed; break;
                        case SET_RESET_STATS: break;
                        case SET_FACTORY_RESET: break;
                    }
                } else {
                    settingsIndex = (settingsIndex + 1) % SET_COUNT;
                }
                requestRedraw();
            }
            if(btnSelect.pressed) {
                if(settingsIndex == SET_RESET_STATS) {
                    resetStats();
                    changeState(STATE_HOME); return;
                } else if(settingsIndex == SET_FACTORY_RESET) {
                    factoryReset();
                    changeState(STATE_HOME); return;
                } else {
                    isEditingSetting = !isEditingSetting;
                    if(!isEditingSetting) saveConfig();
                    requestRedraw();
                }
            }
            if(btnBack.pressed && !btnBack.longPressed) {
                if(isEditingSetting) {
                    isEditingSetting = false;
                    loadConfig(); 
                    requestRedraw();
                } else {
                    changeState(STATE_HOME); return;
                }
            }

            if(uiDirty) {
                drawStatusBar("SETTINGS");
                tft.setTextDatum(TL_DATUM);
                const char* sNames[] = {"THEME", "BRIGHTNESS", "WPM", "SOUND", "LED", "RESET STATS", "FACTORY RESET"};
                
                int startY = 40;
                for(int i = 0; i < SET_COUNT; i++) {
                    int y = startY + (i * 26);
                    char valStr[16] = "";
                    
                    if(i == SET_THEME) sprintf(valStr, "%s", configTheme==0?"GRN":(configTheme==1?"AMB":"CYN"));
                    else if(i == SET_BRIGHTNESS) sprintf(valStr, "%d", configBrightness);
                    else if(i == SET_WPM) sprintf(valStr, "%d", configWPM);
                    else if(i == SET_SOUND) sprintf(valStr, "%s", configSound?"ON":"OFF");
                    else if(i == SET_LED) sprintf(valStr, "%s", configLed?"ON":"OFF");

                    if(i == settingsIndex) {
                        tft.fillRect(0, y, 240, 23, isEditingSetting ? clrHl : clrFg);
                        tft.setTextColor(clrBg);
                    } else {
                        tft.setTextColor(clrFg, clrBg);
                    }
                    
                    tft.drawString(sNames[i], 10, y + 3, 2);
                    if(strlen(valStr) > 0) {
                        tft.setTextDatum(TR_DATUM);
                        tft.drawString(valStr, 230, y + 3, 2);
                        tft.setTextDatum(TL_DATUM);
                    }
                }
                
                tft.setTextDatum(MC_DATUM);
                drawTouchButton(10, 270, 105, 38, "CALIBRATE", false);
                drawTouchButton(125, 270, 105, 38, "EXIT SET", false);
                uiDirty = false;
            }
            break;
        }

        case STATE_ABOUT: {
            if(btnBack.pressed && !btnBack.longPressed) { changeState(STATE_HOME); return; }
            if(uiDirty) {
                drawStatusBar("ABOUT");
                tft.setTextDatum(MC_DATUM);
                tft.drawString("FIRMWARE: v1.0.1 (TOUCH)", 120, 60, 2);
                
                char buf[32];
                sprintf(buf, "CORES: %d", ESP.getChipCores());
                tft.drawString(buf, 120, 100, 2);
                
                sprintf(buf, "CPU: %u MHz", (uint32_t)ESP.getCpuFreqMHz());
                tft.drawString(buf, 120, 140, 2);
                
                sprintf(buf, "FLASH: %u MB", (uint32_t)(ESP.getFlashChipSize() / (1024 * 1024)));
                tft.drawString(buf, 120, 180, 2);
                
                sprintf(buf, "RAM: %u KB", (uint32_t)(ESP.getFreeHeap() / 1024));
                tft.drawString(buf, 120, 220, 2);
                
                drawTouchButton(40, 255, 160, 40, "BACK TO MENU", false);
                uiDirty = false;
            }
            break;
        }
    }
}

// ==========================================
// HELPERS & SYSTEM LOGIC
// ==========================================
void applyTheme() {
    if(configTheme == 0) { clrBg = TFT_BLACK; clrFg = TFT_GREEN; clrHl = TFT_WHITE; }
    else if(configTheme == 1) { clrBg = TFT_BLACK; clrFg = TFT_ORANGE; clrHl = TFT_WHITE; }
    else if(configTheme == 2) { clrBg = TFT_BLACK; clrFg = TFT_CYAN; clrHl = TFT_MAGENTA; }
    uiDirty = true;
}

void loadConfig() {
    prefs.begin("mstation", true);
    configTheme = prefs.getInt("th", 0);
    configBrightness = prefs.getInt("br", 255);
    configWPM = prefs.getInt("wpm", 15);
    configSound = prefs.getBool("snd", true);
    configLed = prefs.getBool("led", true);
    prefs.end();
    applyTheme();
}

void saveConfig() {
    prefs.begin("mstation", false);
    prefs.putInt("th", configTheme);
    prefs.putInt("br", configBrightness);
    prefs.putInt("wpm", configWPM);
    prefs.putBool("snd", configSound);
    prefs.putBool("led", configLed);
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
    prefs.end();
}

void resetStats() {
    stats = {0,0,0,0,0,0};
    saveStats();
}

void factoryReset() {
    prefs.begin("mstation", false); prefs.clear(); prefs.end();
    prefs.begin("mstats", false); prefs.clear(); prefs.end();
    prefs.begin("mtouch", false); prefs.clear(); prefs.end();
    loadConfig();
    loadStats();
    loadTouchCalibration();
    if(!touchCalib.isValid) changeState(STATE_CALIBRATE);
}

void changeState(AppState newState) {
    uint32_t now = millis();
    if((currentState == STATE_PRACTICE || currentState == STATE_LEARN || currentState == STATE_TRANSLATE || currentState == STATE_RECEIVE) && sessionStartTime != 0) {
        uint32_t dur = (now - sessionStartTime) / 1000;
        stats.practiceTimeSec += dur;
        if(dur > stats.longestSessionSec) stats.longestSessionSec = dur;
        saveStats();
    }
    
    previousState = currentState;
    currentState = newState;
    uiDirty = true;
    
    textBuffer[0] = '\0';
    morseBuffer[0] = '\0';
    isTypingMorse = false;
    pendingCharDecode = false;
    pendingWordDecode = false;
    isEditingSetting = false;
    isSending = false;
    quizState = 0;           
    showLearnResult = false; 
    cursorState = false;     
    
    updateOutputs(false);

    if(newState == STATE_PRACTICE || newState == STATE_LEARN || newState == STATE_TRANSLATE || newState == STATE_RECEIVE) {
        sessionStartTime = now;
    } else {
        sessionStartTime = 0;
    }
}

void drawStatusBar(const char* title) {
    tft.fillScreen(clrBg);
    tft.fillRect(0, 0, 240, 20, clrFg);
    tft.setTextColor(clrBg);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(title, 120, 10, 2);
    
    tft.drawRect(210, 4, 20, 12, clrBg);
    tft.fillRect(212, 7, 12, 6, clrBg);
    tft.drawLine(208, 7, 208, 13, clrBg);
    
    tft.drawLine(192, 12, 192, 16, clrBg);
    tft.drawLine(196, 9, 196, 16, clrBg);
    tft.drawLine(200, 6, 200, 16, clrBg);
    tft.drawLine(204, 3, 204, 16, clrBg);
    
    tft.setTextColor(clrFg);
}

void requestRedraw() {
    uiDirty = true;
}

void updateOutputs(bool active) {
    if(active) {
        if(configSound) tone(PIN_BUZZER, 800);
        if(configLed) digitalWrite(PIN_LED, HIGH);
    } else {
        noTone(PIN_BUZZER);
        digitalWrite(PIN_LED, LOW);
    }
}

void processMorseInput() {
    uint32_t now = millis();
    if(btnKey.pressed) {
        keyPressTime = now;
        isTypingMorse = true;
        updateOutputs(true);
        pendingCharDecode = false;
        pendingWordDecode = false;
    }
    
    if(btnKey.released) {
        keyReleaseTime = now;
        updateOutputs(false);
        uint32_t duration = keyReleaseTime - keyPressTime;
        
        if(strlen(morseBuffer) < MAX_MORSE_BUFFER - 1) {
            if(duration < (unitTimeMs * 2)) {
                strcat(morseBuffer, ".");
            } else {
                strcat(morseBuffer, "-");
            }
            requestRedraw();
        }
    }
    
    if(isTypingMorse && btnKey.state == HIGH) {
        uint32_t gap = now - keyReleaseTime;
        if(gap > (unitTimeMs * 3) && gap < (unitTimeMs * 6) && strlen(morseBuffer) > 0) {
            pendingCharDecode = true;
        } else if(gap >= (unitTimeMs * 7)) {
            if(strlen(morseBuffer) > 0) pendingCharDecode = true;
            else pendingWordDecode = true;
            isTypingMorse = false;
        }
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
        for(int i=0; i<len; i++) {
            quizTargetWord[i] = morseDict[random(0, MORSE_DICT_SIZE)].ch;
        }
        quizTargetWord[len] = '\0';
    }
}

// ----------------------------------------------------------------------
// SECTION 4: LOW-LEVEL XPT2046 DRIVER LOGIC
// ----------------------------------------------------------------------
bool readRawTouch(uint16_t* x, uint16_t* y) {
    // Check if touch controller hardware is active by polling pressure/coordinate responses
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(PIN_T_CS, LOW);
    
    // Command sequence to poll raw X axis data
    SPI.transfer(0x90); 
    uint16_t rawX = SPI.transfer(0x00) << 8;
    rawX |= SPI.transfer(0x00);
    rawX >>= 3;
    
    // Command sequence to poll raw Y axis data
    SPI.transfer(0xD0); 
    uint16_t rawY = SPI.transfer(0x00) << 8;
    rawY |= SPI.transfer(0x00);
    rawY >>= 3;
    
    digitalWrite(PIN_T_CS, HIGH);
    SPI.endTransaction();
    
    // Verify touch is within realistic, functional range boundaries
    if (rawX > 100 && rawX < 4000 && rawY > 100 && rawY < 4000) {
        *x = rawX;
        *y = rawY;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------
// SECTION 5: HIGH-LEVEL INTERACTIVE TOUCH TRANSLATION LAYER
// ----------------------------------------------------------------------
void processTouchInput() {
    uint32_t now = millis();
    uint16_t rawX = 0, rawY = 0;
    
    if (readRawTouch(&rawX, &rawY)) {
        if (!isTouchActive && (now - lastTouchTime > TOUCH_DEBOUNCE_MS)) {
            isTouchActive = true;
            lastTouchTime = now;
            
            // Map raw ADC data values into linear screen display pixels
            if (touchCalib.isValid) {
                touchX = map(rawX, touchCalib.xMin, touchCalib.xMax, 0, 240);
                touchY = map(rawY, touchCalib.yMin, touchCalib.yMax, 0, 320);
                touchX = constrain(touchX, 0, 239);
                touchY = constrain(touchY, 0, 319);
                
                // Visual feedback highlight logic on interaction
                tft.drawPixel(touchX, touchY, clrHl); 
            } else {
                touchX = rawX;
                touchY = rawY;
                return; // Let the calibration handle uncalibrated coordinate sequences directly
            }
            
            // Map the parsed touch inputs to the active finite state machine context
            switch(currentState) {
                case STATE_HOME: {
                    if (touchY >= 40 && touchY < 40 + (MENU_ITEMS * 30)) {
                        int indexSelected = (touchY - 40) / 30;
                        if (indexSelected >= 0 && indexSelected < MENU_ITEMS) {
                            menuIndex = indexSelected;
                            btnSelect.pressed = true; // Inject click event seamlessly into the state flow
                        }
                    }
                    break;
                }
                
                case STATE_LEARN: {
                    if (touchY >= 265 && touchY <= 300) {
                        if (touchX >= 10 && touchX <= 75) { btnUp.pressed = true; } // PREV
                        else if (touchX >= 85 && touchX <= 155) { btnSelect.pressed = true; } // RANDOM
                        else if (touchX >= 165 && touchX <= 230) { btnDown.pressed = true; } // NEXT
                    }
                    break;
                }
                
                case STATE_PRACTICE: {
                    if (quizState == 0) {
                        if (touchY >= 85 && touchY <= 215) {
                            int item = (touchY - 85) / 40;
                            if (item >= 0 && item < 3) {
                                quizDiff = (QuizDifficulty)item;
                                requestRedraw();
                            }
                        }
                        if (touchY >= 265 && touchY <= 303 && touchX >= 40 && touchX <= 200) {
                            btnSelect.pressed = true; // START QUIZ target zone click mapping
                        }
                    } else if (quizState == 1) {
                        if (touchY >= 265 && touchY <= 300 && touchX >= 50 && touchX <= 190) {
                            btnBack.pressed = true; // Handle exit request configuration gracefully
                        }
                    } else if (quizState == 2) {
                        if (touchY >= 240 && touchY <= 280 && touchX >= 40 && touchX <= 200) {
                            btnSelect.pressed = true; // Confirm end screen acknowledgement clear
                        }
                    }
                    break;
                }
                
                case STATE_TRANSLATE:
                case STATE_RECEIVE: {
                    if (touchY >= 265 && touchY <= 303) {
                        if (touchX >= 15 && touchX <= 115) { btnBack.pressed = true; } // Simulate precise deletion tap
                        else if (touchX >= 125 && touchX <= 225) { textBuffer[0] = '\0'; morseBuffer[0] = '\0'; requestRedraw(); } // Reset buffers
                    }
                    break;
                }
                
                case STATE_TEXT_TO_MORSE: {
                    // Map virtual keyboard grid targets
                    if (touchY >= 164 && touchY <= 255) {
                        int r = (touchY - 164) / 26;
                        int col = (touchX - 1) / 26;
                        int keyIdx = (r * 9) + col;
                        if (keyIdx >= 0 && keyIdx < 26) {
                            addCharToBuffer(virtualKeypad[keyIdx]);
                            requestRedraw();
                        }
                    }
                    // Map the lower horizontal navigation rows
                    if (touchY >= 265 && touchY <= 303) {
                        if (touchX >= 10 && touchX <= 70) { changeState(STATE_HOME); } // Return Home
                        else if (touchX >= 75 && touchX <= 130) { addCharToBuffer(' '); requestRedraw(); } // Virtual spacebar element injection
                        else if (touchX >= 135 && touchX <= 180) { deleteLastChar(); requestRedraw(); } // Backspace handling
                        else if (touchX >= 185 && touchX <= 230 && strlen(textBuffer) > 0) { changeState(STATE_SEND); } // Transition directly to transmission pipeline
                    }
                    break;
                }
                
                case STATE_SEND: {
                    if (strlen(textBuffer) == 0) {
                        if (touchY >= 240 && touchY <= 280 && touchX >= 40 && touchX <= 200) { changeState(STATE_HOME); }
                    } else {
                        if (touchY >= 265 && touchY <= 303) {
                            if (isSending) {
                                if (touchX >= 50 && touchX <= 190) { btnBack.pressed = true; } // Trigger termination clear
                            } else {
                                if (touchX >= 10 && touchX <= 115) { btnSelect.pressed = true; } // Trigger start signal engine run
                                else if (touchX >= 125 && touchX <= 230) { changeState(STATE_HOME); } // Cancel route home execution
                            }
                        }
                    }
                    break;
                }
                
                case STATE_STATISTICS: {
                    if (touchY >= 255 && touchY <= 295 && touchX >= 40 && touchX <= 200) {
                        changeState(STATE_HOME);
                    }
                    break;
                }
                
                case STATE_SETTINGS: {
                    if (touchY >= 40 && touchY < 40 + (SET_COUNT * 26)) {
                        int item = (touchY - 40) / 26;
                        if (item >= 0 && item < SET_COUNT) {
                            settingsIndex = item;
                            btnSelect.pressed = true; // Select or cycle items seamlessly using standard logic routines
                        }
                    } else if (touchY >= 270 && touchY <= 308) {
                        if (touchX >= 10 && touchX <= 115) { changeState(STATE_CALIBRATE); } // Re-trigger explicit calibration layout step
                        else if (touchX >= 125 && touchX <= 230) { changeState(STATE_HOME); } // Exit Settings
                    }
                    break;
                }
                
                case STATE_ABOUT: {
                    if (touchY >= 255 && touchY <= 295 && touchX >= 40 && touchX <= 200) {
                        changeState(STATE_HOME);
                    }
                    break;
                }
                
                default: break;
            }
        }
    } else {
        isTouchActive = false; // Reset trigger tracking cleanly when contact ceases
    }
}

// ----------------------------------------------------------------------
// SECTION 6: CALIBRATION PARSING AND VOLATILE MEMORY PREFERENCES MANAGEMENT
// ----------------------------------------------------------------------
void loadTouchCalibration() {
    prefs.begin("mtouch", true);
    touchCalib.xMin = prefs.getUInt("xmin", 0);
    touchCalib.xMax = prefs.getUInt("xmax", 0);
    touchCalib.yMin = prefs.getUInt("ymin", 0);
    touchCalib.yMax = prefs.getUInt("ymax", 0);
    touchCalib.isValid = prefs.getBool("valid", false);
    prefs.end();
}

void saveTouchCalibration() {
    prefs.begin("mtouch", false);
    prefs.putUInt("xmin", touchCalib.xMin);
    prefs.putUInt("xmax", touchCalib.xMax);
    prefs.putUInt("ymin", touchCalib.yMin);
    prefs.putUInt("ymax", touchCalib.yMax);
    prefs.putBool("valid", touchCalib.isValid);
    prefs.end();
}

void executeCalibrationSequence() {
    uint16_t rx1 = 0, ry1 = 0, rx2 = 0, ry2 = 0;
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_WHITE);
    tft.setTextDatum(MC_DATUM);
    
    tft.drawString("TOUCH CALIBRATION", 120, 40, 2);
    tft.drawString("Tap crosshair precisely", 120, 80, 2);
    
    // Corner Point 1: Top Left Target Point Render and Sampling Loop
    tft.drawCircle(15, 15, 8, TFT_RED);
    tft.drawFastHLine(5, 15, 20, TFT_RED);
    tft.drawFastVLine(15, 5, 20, TFT_RED);
    while (!readRawTouch(&rx1, &ry1)) { delay(10); }
    tft.fillCircle(15, 15, 12, TFT_BLACK); // Extinguish anchor target visual marker safely
    delay(500); 
    
    // Corner Point 2: Bottom Right Target Point Render and Sampling Loop
    tft.drawCircle(225, 305, 8, TFT_RED);
    tft.drawFastHLine(215, 305, 20, TFT_RED);
    tft.drawFastVLine(225, 295, 20, TFT_RED);
    while (!readRawTouch(&rx2, &ry2)) { delay(10); }
    
    // Compute exact delta scaling layout matrices mapping display grid anchors accurately
    touchCalib.xMin = rx1;
    touchCalib.xMax = rx2;
    touchCalib.yMin = ry1;
    touchCalib.yMax = ry2;
    touchCalib.isValid = true;
    
    saveTouchCalibration();
    
    tft.fillScreen(TFT_BLACK);
    tft.drawString("CALIBRATION OK!", 120, 160, 2);
    delay(1000);
    changeState(STATE_BOOT);
}

// ----------------------------------------------------------------------
// SECTION 7: GRAPHICAL USER INTERFACE EXTENSIONS
// ----------------------------------------------------------------------
void drawTouchButton(int16_t x, int16_t y, int16_t w, int16_t h, const char* label, bool pressed) {
    uint16_t borderClr = clrFg;
    uint16_t fillClr = clrBg;
    uint16_t textClr = clrFg;
    
    if (pressed) {
        fillClr = clrFg;
        textClr = clrBg;
    }
    
    tft.fillRect(x, y, w, h, fillClr);
    tft.drawRect(x, y, w, h, borderClr);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(textClr);
    tft.drawString(label, x + (w / 2), y + (h / 2), 2);
    tft.setTextColor(clrFg); // Restore system theme foreground fallback tracking color context
}