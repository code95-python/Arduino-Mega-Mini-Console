/*
  MEGA CONSOLE - 15 games for Arduino Mega 2560
  Display : 1.3" OLED SH1106 128x64, I2C (Adafruit SH110X library)
  MEMORY USE
    Flash  : all program code, menu/help text, shapes, sounds
    SRAM   : screen buffer (1 KB) + the one game being played + small variables
    EEPROM : high scores and sound setting

  Libraries (Library Manager): "Adafruit SH110X" and "Adafruit GFX Library"

  WIRING
    OLED  VCC->5V  GND->GND  SDA->20  SCL->21
    UP->D2   DOWN->D3   LEFT->D4   RIGHT->D5   A->D6   B->D7
      (each button goes between the pin and GND, no resistors needed)
    Passive buzzer +  -> D8,  - -> GND

  In any game: HOLD B for 1 second to pause or quit.
*/

#include <Wire.h>
#include <EEPROM.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#define OLED_ADDR 0x3C          // some modules use 0x3D
#define PIN_BUZZ  8
#define FRAME_MS  40            // 25 frames per second

// types used by functions (must be declared up here for the Arduino IDE)
struct Obj { float x, y, vx, vy; uint8_t t; };
typedef const __FlashStringHelper *(*LabelFn)(uint8_t);

Adafruit_SH1106G display(128, 64, &Wire, -1);
#define WHITE SH110X_WHITE
#define BLACK SH110X_BLACK

// ===================== INPUT =====================
enum { UP, DOWN, LEFT, RIGHT, BA, BB, NBTN };
const uint8_t BTN_PIN[NBTN] PROGMEM = {2, 3, 4, 5, 6, 7};
volatile uint8_t isrHeld = 0, isrLatch = 0;
uint8_t heldBits = 0, pressBits = 0;
uint16_t holdFrames[NBTN];

// runs about every 1 ms, so no button press is ever missed
ISR(TIMER0_COMPA_vect) {
  static uint8_t cnt[NBTN];
  for (uint8_t i = 0; i < NBTN; i++) {
    bool down = digitalRead(pgm_read_byte(&BTN_PIN[i])) == LOW;
    if (down == (bool)bitRead(isrHeld, i)) cnt[i] = 0;
    else if (++cnt[i] >= 8) {                  // stable for 8 ms
      cnt[i] = 0;
      bitWrite(isrHeld, i, down);
      if (down) bitSet(isrLatch, i);
    }
  }
}
bool held(uint8_t b)    { return bitRead(heldBits, b); }
bool pressed(uint8_t b) { return bitRead(pressBits, b); }
// true on first press, then auto-repeats while held
bool repeatKey(uint8_t b) {
  return pressed(b) || (held(b) && holdFrames[b] > 6 && holdFrames[b] % 2 == 0);
}
void clearPresses() { pressBits = 0; }
void flushInput() { noInterrupts(); isrLatch = 0; interrupts(); pressBits = 0; }

// ===================== SOUND =====================
uint8_t soundMode = 1;                         // 0 off, 1 loud, 2 soft
// small buzzers are much louder at high pitch, so LOUD plays 3x higher
void beep(uint16_t f, uint16_t ms) {
  if (soundMode) tone(PIN_BUZZ, soundMode == 1 ? f * 3 : f, ms);
}
void sfxMove()  { beep(600, 25); }
void sfxSel()   { beep(1200, 60); }
void sfxPoint() { beep(1600, 45); }
const uint16_t J_START[] PROGMEM = {523, 659, 784, 1047};
const uint16_t J_OVER[]  PROGMEM = {392, 330, 262, 196};
const uint16_t J_WIN[]   PROGMEM = {784, 988, 1175, 1568, 1175, 1568};
const uint16_t *tune; uint8_t tuneLen = 0; unsigned long tuneNext = 0;
void jingle(const uint16_t *notes, uint8_t n) { tune = notes; tuneLen = n; tuneNext = 0; }
void musicUpdate() {                           // plays tunes without stopping the game
  if (tuneLen && millis() >= tuneNext) {
    beep(pgm_read_word(tune++), 90); tuneLen--; tuneNext = millis() + 100;
  }
}
uint8_t flash = 0;                             // frames of screen flash after a hit
void sfxHit() { beep(250, 150); flash = 4; }

unsigned long lastFrame = 0;
void nextFrame() {
  do { musicUpdate(); } while (millis() - lastFrame < FRAME_MS);
  lastFrame = millis();
  noInterrupts();
  uint8_t latch = isrLatch; isrLatch = 0;
  heldBits = isrHeld | latch;
  interrupts();
  pressBits = latch;
  for (uint8_t i = 0; i < NBTN; i++) {
    if (held(i)) { if (holdFrames[i] < 60000) holdFrames[i]++; }
    else holdFrames[i] = 0;
  }
  display.invertDisplay(flash > 0);
  if (flash) flash--;
}
void pause_ms(uint16_t ms) {                   // wait, but keep music playing
  unsigned long t = millis();
  while (millis() - t < ms) nextFrame();
}

// ===================== GAME STATE =====================
uint16_t score;
uint8_t  lives, level;
uint16_t tick;                  // frames since game start
bool     gameOver, gameWon;
bool     tapB;                  // B pressed and released quickly

// All games share the same memory (only one runs at a time)
union State {
  struct { uint8_t x[200], y[200]; uint8_t head, len, dir, nextDir, fx, fy; } snake;
  struct { float bx, by, vx, vy, me, cpu; } pong;
  struct { uint16_t rows[5]; float px, bx, by, vx, vy; bool stuck; } brk;
  struct { uint8_t rows[3]; int16_t ox, oy; int8_t dir; int16_t px, sx, sy; Obj bomb[3]; uint8_t wait; } inv;
  struct { float x, y, vx, vy, ang; Obj rock[14]; Obj shot[4]; uint8_t safe; } ast;
  struct { uint16_t board[20]; int8_t px, py; uint8_t type, rot, next, fall; uint16_t lines; } tet;
  struct { uint8_t lane; Obj car[4]; uint8_t road; } race;
  struct { float y, vy; int16_t px[2]; uint8_t gap[2]; bool passed[2]; } flap;
  struct { float y, vy, speed; Obj ob[2]; } run;
  struct { int16_t fx; uint8_t row; float off[5]; } frog;
  struct { float x, y, vx, vy; int16_t fuel; uint8_t ground[33]; uint8_t pad; } land;
  struct { uint32_t wall[13]; uint8_t x, y; int16_t timeLeft; uint8_t stack[100]; } maze;
  struct { uint8_t g[7][16]; uint8_t cx, cy; bool placed; uint16_t frames; } mine;
  struct { uint8_t t[4][4]; } n2048;
  struct { uint8_t seq[100]; uint8_t len, pos, phase, lit; uint16_t timer; } simon;
} S;

void addScore(uint16_t n) { score = (65535u - score < n) ? 65535u : score + n; }
void loseLife() { sfxHit(); if (lives) lives--; if (!lives) gameOver = true; }

// ===================== PICTURES (stored in flash) =====================
const uint8_t SP_HEART[] PROGMEM = {0x50,0xF8,0xF8,0x70,0x20};
const uint8_t SP_INV1[] PROGMEM = {0x24,0x18,0x7E,0xDB,0xFF,0xA5};
const uint8_t SP_INV2[] PROGMEM = {0x24,0x99,0xBD,0xE7,0x7E,0x42};
const uint8_t SP_CRAB1[] PROGMEM = {0x18,0x3C,0x7E,0xDB,0xFF,0x5A};
const uint8_t SP_CRAB2[] PROGMEM = {0x18,0x3C,0x7E,0xDB,0xFF,0xA5};
const uint8_t SP_FROG[] PROGMEM = {0xC3,0xA5,0x7E,0x3C,0x7E,0xBD,0xA5,0xC3};
const uint8_t SP_CAR[] PROGMEM = {0x1E,0x00,0xDE,0xC0,0xFF,0xC0,0xD2,0xC0,0x12,0x00,0x1E,0x00,0x1E,0x00,0xD2,0xC0,0xFF,0xC0,0xDE,0xC0,0x21,0x00};
const uint8_t SP_ENEMY[] PROGMEM = {0x3F,0x00,0xFF,0xC0,0xDE,0xC0,0x12,0x00,0x12,0x00,0x1E,0x00,0x1E,0x00,0xD2,0xC0,0xFF,0xC0,0xDE,0xC0};
const uint8_t SP_DINO1[] PROGMEM = {0x0F,0x80,0x0B,0x80,0x0F,0x80,0x0E,0x00,0x8F,0x80,0xDE,0x00,0xFF,0x00,0x7E,0x00,0x3C,0x00,0x24,0x00,0x26,0x00,0x60,0x00};
const uint8_t SP_DINO2[] PROGMEM = {0x0F,0x80,0x0B,0x80,0x0F,0x80,0x0E,0x00,0x8F,0x80,0xDE,0x00,0xFF,0x00,0x7E,0x00,0x3C,0x00,0x24,0x00,0x64,0x00,0x06,0x00};
const uint8_t SP_DUCK[] PROGMEM = {0x80,0x18,0xC1,0x58,0xFF,0xF8,0x7F,0x80,0x3E,0x00,0x24,0x00,0x66,0x00};
const uint8_t SP_BIRD1[] PROGMEM = {0x10,0x00,0x30,0x00,0x70,0x00,0xFF,0x00,0x1F,0x80,0x00,0x00};
const uint8_t SP_BIRD2[] PROGMEM = {0x00,0x00,0x60,0x00,0xFF,0x00,0x1F,0x80,0x1C,0x00,0x18,0x00};
const uint8_t SP_FLAP[] PROGMEM = {0x3C,0x76,0xFF,0x9F,0x93,0x78};
const uint8_t SP_CACTUS[] PROGMEM = {0x20,0xA0,0xA8,0xE8,0x38,0x20,0x20};
const uint8_t SP_TREE[] PROGMEM = {0x18,0x3C,0x7E,0x3C,0x7E,0xFF,0x18,0x18};
const uint8_t SP_BOMB[] PROGMEM = {0x08,0x10,0x70,0xF8,0xF8,0xF8,0x70};
const uint8_t IC0[] PROGMEM = {0x00,0x00,0x00,0x00,0x3F,0xC0,0x3F,0xC0,0x30,0x00,0x30,0x00,0x3F,0xC0,0x3F,0xC0,0x00,0xC0,0x00,0xC0,0x3F,0xCC,0x3F,0xCC,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
const uint8_t IC1[] PROGMEM = {0x00,0x00,0xC0,0x00,0xC0,0x00,0xC1,0x00,0xC0,0x00,0xC0,0x00,0xC0,0x30,0x00,0x30,0x00,0x00,0x01,0x03,0x00,0x03,0x00,0x03,0x01,0x03,0x00,0x03,0x00,0x03,0x00,0x00};
const uint8_t IC2[] PROGMEM = {0xFF,0xFF,0x00,0x00,0xEE,0xEE,0x00,0x00,0x77,0x77,0x00,0x00,0xEE,0xEE,0x00,0x00,0x00,0x00,0x01,0x80,0x01,0x80,0x00,0x00,0x00,0x00,0x0F,0xF0,0x0F,0xF0,0x00,0x00};
const uint8_t IC3[] PROGMEM = {0x00,0x00,0x08,0x10,0x04,0x20,0x0F,0xF0,0x1B,0xD8,0x3F,0xFC,0x2F,0xF4,0x28,0x14,0x06,0x60,0x00,0x00,0x01,0x80,0x01,0x80,0x00,0x00,0x03,0xC0,0x0F,0xF0,0x0F,0xF0};
const uint8_t IC4[] PROGMEM = {0x00,0x00,0x3C,0x00,0x42,0x00,0x81,0x00,0x81,0x00,0x42,0x00,0x3C,0x00,0x00,0x00,0x00,0x20,0x00,0x00,0x01,0x00,0x00,0x1C,0x00,0x22,0x00,0xC2,0x03,0x44,0x00,0xB8};
const uint8_t IC5[] PROGMEM = {0x00,0x00,0x01,0xE0,0x01,0xE0,0x01,0xE0,0x01,0xE0,0x00,0x00,0x00,0x00,0x78,0x00,0x78,0x00,0x7B,0xC0,0x7B,0xC0,0x07,0xBC,0x07,0xBC,0xF7,0xBC,0xF7,0xBC,0x00,0x00};
const uint8_t IC6[] PROGMEM = {0x07,0xE0,0x0F,0xF0,0x6F,0xF6,0x7F,0xFE,0x6C,0x36,0x08,0x10,0x08,0x10,0x0F,0xF0,0x0F,0xF0,0x08,0x10,0x68,0x16,0x6C,0x36,0x7F,0xFE,0x6F,0xF6,0x0F,0xF0,0x00,0x00};
const uint8_t IC7[] PROGMEM = {0x00,0x0F,0x00,0x0F,0x00,0x0F,0x00,0x0F,0x00,0x00,0x07,0x80,0x0E,0xC0,0x3F,0xF0,0x27,0xF0,0x24,0xF8,0x1E,0x38,0x00,0x00,0x00,0x00,0x00,0x0F,0x00,0x0F,0x00,0x0F};
const uint8_t IC8[] PROGMEM = {0x00,0x00,0x00,0xFC,0x00,0xBC,0x00,0xFC,0x00,0xE0,0x80,0xF8,0xC1,0xC0,0xE7,0xC0,0xFF,0xD0,0x7F,0xC0,0x3F,0x80,0x1F,0x00,0x0D,0x00,0x09,0x00,0x0D,0x80,0xFF,0xFF};
const uint8_t IC9[] PROGMEM = {0x00,0x00,0x38,0x1C,0x28,0x14,0x38,0x1C,0x1F,0xF8,0x3F,0xFC,0x37,0xEC,0x38,0x1C,0x1F,0xF8,0x07,0xE0,0xCF,0xF3,0xEF,0xF7,0xBB,0xDD,0xD8,0x1B,0x00,0x00,0x00,0x00};
const uint8_t IC10[] PROGMEM = {0x00,0x00,0x03,0xC0,0x0C,0x30,0x09,0x90,0x09,0x90,0x0C,0x30,0x07,0xE0,0x0B,0xD0,0x11,0x88,0x39,0x9C,0x00,0x00,0x01,0x80,0x00,0x00,0xF0,0x0F,0xFF,0xFF,0xFF,0xFF};
const uint8_t IC11[] PROGMEM = {0xFF,0xFF,0x80,0x81,0xBE,0xBD,0xA2,0x85,0xAA,0xF5,0xA8,0x85,0xAF,0xB5,0xA0,0x25,0xBF,0xED,0x80,0x09,0xFF,0xDB,0x80,0x41,0xBF,0x7D,0x84,0x05,0xF7,0xFD,0xFF,0xFF};
const uint8_t IC12[] PROGMEM = {0x01,0x00,0x01,0x00,0x27,0xC8,0x1F,0xF0,0x0C,0xF0,0x19,0xF8,0x1F,0xF0,0x7F,0xFC,0x1F,0xF0,0x1F,0xF0,0x0F,0xE0,0x1F,0xF0,0x27,0xC8,0x01,0x00,0x01,0x00,0x00,0x00};
const uint8_t IC13[] PROGMEM = {0xFF,0xFF,0x81,0x81,0xBD,0xBD,0x85,0xA5,0xBD,0xA5,0xA1,0xA5,0xBD,0xBD,0xFF,0xFF,0xFF,0xFF,0xA5,0xBD,0xA5,0xA5,0xBD,0xBD,0x85,0xA5,0x85,0xBD,0x81,0x81,0xFF,0xFF};
const uint8_t IC14[] PROGMEM = {0x00,0x00,0x07,0xE0,0x07,0xE0,0x07,0xE0,0x00,0x00,0x78,0x1E,0x48,0x12,0x48,0x12,0x48,0x12,0x78,0x1E,0x00,0x00,0x07,0xE0,0x04,0x20,0x04,0x20,0x07,0xE0,0x00,0x00};
const uint8_t *const ICONS[] PROGMEM = {IC0,IC1,IC2,IC3,IC4,IC5,IC6,IC7,IC8,IC9,IC10,IC11,IC12,IC13,IC14};

const uint8_t MI_PAD[] PROGMEM = {0x00,0x00,0x00,0x00,0x00,0x00,0x1F,0xF8,0x3F,0xFC,0x77,0xFF,0x63,0xCB,0x77,0xFD,0x7F,0xD7,0x7F,0xFE,0x7C,0x3E,0x78,0x1E,0x30,0x0C,0x00,0x00,0x00,0x00,0x00,0x00};
const uint8_t MI_CUP[] PROGMEM = {0x00,0x00,0x1F,0xF8,0x7F,0xFE,0x5F,0xFA,0x5B,0xFA,0x7F,0xFE,0x1F,0xF8,0x0F,0xF0,0x07,0xE0,0x01,0x80,0x01,0x80,0x07,0xE0,0x0F,0xF0,0x0F,0xF0,0x00,0x00,0x00,0x00};
const uint8_t MI_GEAR[] PROGMEM = {0x00,0x00,0x03,0xC0,0x33,0xCC,0x3F,0xFC,0x1F,0xF8,0x1E,0x78,0x78,0x1E,0x70,0x0E,0x70,0x0E,0x78,0x1E,0x1E,0x78,0x1F,0xF8,0x3F,0xFC,0x33,0xCC,0x03,0xC0,0x00,0x00};
const uint8_t MI_HELP[] PROGMEM = {0x00,0x00,0x07,0xE0,0x0F,0xF0,0x1C,0x38,0x18,0x18,0x00,0x18,0x00,0x38,0x00,0x70,0x00,0xE0,0x01,0xC0,0x01,0x80,0x01,0x80,0x00,0x00,0x01,0x80,0x01,0x80,0x00,0x00};
const uint8_t MI_SND[] PROGMEM = {0x00,0x00,0x00,0x80,0x01,0x90,0x03,0x88,0x07,0xA4,0x7F,0x92,0x7F,0x92,0x7F,0x92,0x7F,0x92,0x7F,0x92,0x7F,0x92,0x07,0xA4,0x03,0x88,0x01,0x90,0x00,0x80,0x00,0x00};
const uint8_t MI_BACK[] PROGMEM = {0x00,0x00,0x00,0x00,0x06,0x00,0x0E,0x00,0x1E,0x00,0x3F,0xF8,0x7F,0xFC,0x3F,0xFE,0x1E,0x0E,0x0E,0x06,0x06,0x06,0x00,0x06,0x00,0x0E,0x00,0xFC,0x00,0xF8,0x00,0x00};
const uint8_t *const MAIN_ICONS[] PROGMEM = {MI_PAD, MI_CUP, MI_GEAR, MI_HELP};
const uint8_t *const SET_ICONS[]  PROGMEM = {MI_SND, MI_PAD, MI_CUP, MI_BACK};
// draw a 16x16 picture from flash, 2x bigger
void bigPic(int x, int y, const uint8_t *p) {
  for (uint8_t r = 0; r < 16; r++)
    for (uint8_t c = 0; c < 16; c++)
      if (pgm_read_byte(p + r * 2 + c / 8) & (0x80 >> (c & 7)))
        display.fillRect(x + c * 2, y + r * 2, 2, 2, WHITE);
}

void sprite(int x, int y, const uint8_t *img, uint8_t w, uint8_t h) {
  display.drawBitmap(x, y, img, w, h, WHITE);
}
void icon(int x, int y, uint8_t g, uint8_t scale) {      // 16x16 game icon
  const uint8_t *p = (const uint8_t *)pgm_read_ptr(&ICONS[g]);
  if (scale == 1) { sprite(x, y, p, 16, 16); return; }
  for (uint8_t r = 0; r < 16; r++)
    for (uint8_t c = 0; c < 16; c++)
      if (pgm_read_byte(p + r * 2 + c / 8) & (0x80 >> (c & 7)))
        display.fillRect(x + c * scale, y + r * scale, scale, scale, WHITE);
}
void stars(uint8_t scroll) {
  for (uint8_t i = 0; i < 14; i++)
    display.drawPixel((i * 37 + 11) % 128, 9 + (i * 23 + scroll) % 55, WHITE);
}

void hearts() {
  for (uint8_t i = 0; i < lives && i < 3; i++) sprite(122 - i * 7, 1, SP_HEART, 5, 5);
}
void hud() {
  display.setCursor(0, 0);   display.print(F("S:")); display.print(score);
  display.setCursor(56, 0);  display.print(F("L:")); display.print(level);
  hearts();
}
bool overlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

// ===================== 1. SNAKE =====================
void snakeFood() {
  bool bad;
  do {
    S.snake.fx = random(31); S.snake.fy = random(13); bad = false;
    for (uint8_t i = 0; i < S.snake.len; i++) {
      uint8_t k = (S.snake.head + 200 - i) % 200;
      if (S.snake.x[k] == S.snake.fx && S.snake.y[k] == S.snake.fy) bad = true;
    }
  } while (bad);
}
void snakeInit() {
  S.snake.len = 4; S.snake.head = 3; S.snake.dir = S.snake.nextDir = RIGHT; lives = 1;
  for (uint8_t i = 0; i < 4; i++) { S.snake.x[i] = 5 + i; S.snake.y[i] = 6; }
  snakeFood();
}
void snakeStep() {
  uint8_t d = S.snake.dir;
  if (pressed(UP)    && d != DOWN)  S.snake.nextDir = UP;
  if (pressed(DOWN)  && d != UP)    S.snake.nextDir = DOWN;
  if (pressed(LEFT)  && d != RIGHT) S.snake.nextDir = LEFT;
  if (pressed(RIGHT) && d != LEFT)  S.snake.nextDir = RIGHT;
  uint8_t every = level < 5 ? 6 - level : 1;
  if (held(BA)) every = 1;
  if (tick % every == 0) {
    S.snake.dir = S.snake.nextDir;
    int8_t x = S.snake.x[S.snake.head], y = S.snake.y[S.snake.head];
    if (S.snake.dir == UP) y--; else if (S.snake.dir == DOWN) y++;
    else if (S.snake.dir == LEFT) x--; else x++;
    if (x < 0 || x >= 31 || y < 0 || y >= 13) { loseLife(); return; }
    bool eat = (x == S.snake.fx && y == S.snake.fy);
    for (uint8_t i = 0; i < S.snake.len - (eat ? 0 : 1); i++) {
      uint8_t k = (S.snake.head + 200 - i) % 200;
      if (S.snake.x[k] == x && S.snake.y[k] == y) { loseLife(); return; }
    }
    S.snake.head = (S.snake.head + 1) % 200;
    S.snake.x[S.snake.head] = x; S.snake.y[S.snake.head] = y;
    if (eat) {
      sfxPoint(); addScore(10);
      if (S.snake.len < 199) S.snake.len++; else { gameWon = gameOver = true; }
      level = 1 + score / 50;
      snakeFood();
    }
  }
  hud();
  display.drawRect(0, 8, 128, 56, WHITE);
  for (uint8_t i = 0; i < S.snake.len; i++) {
    uint8_t k = (S.snake.head + 200 - i) % 200;
    int x = 2 + S.snake.x[k] * 4, y = 10 + S.snake.y[k] * 4;
    if (i == 0) { display.fillRect(x - 1, y - 1, 5, 5, WHITE); display.drawPixel(x + 1, y + 1, BLACK); }
    else display.fillRect(x, y, 3, 3, WHITE);
  }
  display.fillCircle(3 + S.snake.fx * 4, 11 + S.snake.fy * 4, (tick & 8) ? 2 : 1, WHITE);
  display.drawPixel(4 + S.snake.fx * 4, 8 + S.snake.fy * 4, WHITE);
}

// ===================== 2. PONG =====================
void pongServe() {
  S.pong.bx = 64; S.pong.by = 36;
  S.pong.vx = -2.0; S.pong.vy = random(2) ? 1.0 : -1.0;
}
void pongInit() { lives = 3; S.pong.me = S.pong.cpu = 29; pongServe(); }
void pongStep() {
  if (held(UP))   S.pong.me -= 2.5;
  if (held(DOWN)) S.pong.me += 2.5;
  S.pong.me = constrain(S.pong.me, 9, 50);
  float spd = 0.8 + level * 0.15; if (spd > 2.2) spd = 2.2;
  if (S.pong.by > S.pong.cpu + 9) S.pong.cpu += spd;
  else if (S.pong.by < S.pong.cpu + 5) S.pong.cpu -= spd;
  S.pong.cpu = constrain(S.pong.cpu, 9, 50);
  S.pong.bx += S.pong.vx; S.pong.by += S.pong.vy;
  if (S.pong.by < 9)  { S.pong.by = 9;  S.pong.vy = -S.pong.vy; sfxMove(); }
  if (S.pong.by > 62) { S.pong.by = 62; S.pong.vy = -S.pong.vy; sfxMove(); }
  if (S.pong.vx < 0 && S.pong.bx <= 5 && S.pong.bx > 1 &&
      S.pong.by >= S.pong.me - 2 && S.pong.by <= S.pong.me + 15) {
    S.pong.vx = -S.pong.vx * 1.04; if (S.pong.vx > 3.5) S.pong.vx = 3.5;
    S.pong.vy = (S.pong.by - (S.pong.me + 7)) / 4.0;
    addScore(1); sfxSel();
  }
  if (S.pong.vx > 0 && S.pong.bx >= 121 && S.pong.bx < 126 &&
      S.pong.by >= S.pong.cpu - 2 && S.pong.by <= S.pong.cpu + 15) {
    S.pong.vx = -S.pong.vx;
    S.pong.vy = (S.pong.by - (S.pong.cpu + 7)) / 4.0; sfxMove();
  }
  if (S.pong.bx < 0)   { loseLife(); pongServe(); }
  if (S.pong.bx > 127) { addScore(10); level++; sfxPoint(); pongServe(); }
  hud();
  for (uint8_t y = 9; y < 64; y += 6) display.drawFastVLine(64, y, 3, WHITE);
  display.fillRoundRect(1, (int)S.pong.me, 4, 14, 2, WHITE);
  display.fillRoundRect(123, (int)S.pong.cpu, 4, 14, 2, WHITE);
  display.fillCircle((int)S.pong.bx, (int)S.pong.by, 2, WHITE);
  display.drawPixel((int)(S.pong.bx - S.pong.vx * 3), (int)(S.pong.by - S.pong.vy * 3), WHITE);
}

// ===================== 3. BREAKOUT =====================
void brkWall() {
  for (uint8_t r = 0; r < 5; r++) S.brk.rows[r] = 0x0FFF;
  S.brk.stuck = true;
}
void brkInit() { lives = 3; S.brk.px = 53; brkWall(); }
void brkStep() {
  if (held(LEFT))  S.brk.px -= 3.5;
  if (held(RIGHT)) S.brk.px += 3.5;
  S.brk.px = constrain(S.brk.px, 0, 106);
  if (S.brk.stuck) {
    S.brk.bx = S.brk.px + 11; S.brk.by = 58;
    if (pressed(BA)) {
      S.brk.stuck = false; S.brk.vx = random(2) ? 1.2 : -1.2;
      S.brk.vy = -(1.5 + min((int)level, 6) * 0.2);
    }
  } else {
    S.brk.bx += S.brk.vx; S.brk.by += S.brk.vy;
    if (S.brk.bx < 1)   { S.brk.bx = 1;   S.brk.vx = -S.brk.vx; }
    if (S.brk.bx > 126) { S.brk.bx = 126; S.brk.vx = -S.brk.vx; }
    if (S.brk.by < 9)   { S.brk.by = 9;   S.brk.vy = -S.brk.vy; }
    int col = ((int)S.brk.bx - 4) / 10, row = ((int)S.brk.by - 12) / 5;
    if (S.brk.bx >= 4 && S.brk.by >= 12 && col < 12 && row < 5 && bitRead(S.brk.rows[row], col)) {
      bitClear(S.brk.rows[row], col); S.brk.vy = -S.brk.vy; addScore(5); sfxPoint();
    }
    if (S.brk.vy > 0 && S.brk.by >= 59 && S.brk.by < 63 &&
        S.brk.bx >= S.brk.px - 2 && S.brk.bx <= S.brk.px + 24) {
      S.brk.vy = -S.brk.vy; S.brk.vx = (S.brk.bx - (S.brk.px + 11)) / 5.0; sfxMove();
    }
    if (S.brk.by > 64) { loseLife(); S.brk.stuck = true; }
    bool any = false;
    for (uint8_t r = 0; r < 5; r++) if (S.brk.rows[r]) any = true;
    if (!any) { level++; brkWall(); sfxSel(); }
  }
  hud();
  for (uint8_t r = 0; r < 5; r++)
    for (uint8_t c = 0; c < 12; c++)
      if (bitRead(S.brk.rows[r], c)) {
        if (r & 1) display.drawRect(4 + c * 10, 12 + r * 5, 9, 4, WHITE);
        else display.fillRoundRect(4 + c * 10, 12 + r * 5, 9, 4, 1, WHITE);
      }
  display.fillRoundRect((int)S.brk.px, 60, 22, 4, 2, WHITE);
  display.fillCircle((int)S.brk.bx, (int)S.brk.by, 2, WHITE);
}

// ===================== 4. INVADERS =====================
void invWave() {
  for (uint8_t r = 0; r < 3; r++) S.inv.rows[r] = 0xFF;
  S.inv.ox = 4; S.inv.oy = 10; S.inv.dir = 1; S.inv.sy = -1; S.inv.wait = 0;
  for (uint8_t i = 0; i < 3; i++) S.inv.bomb[i].t = 0;
}
void invInit() { lives = 3; S.inv.px = 60; invWave(); }
void invStep() {
  if (held(LEFT))  S.inv.px -= 3;
  if (held(RIGHT)) S.inv.px += 3;
  S.inv.px = constrain(S.inv.px, 0, 119);
  if (pressed(BA) && S.inv.sy < 0) { S.inv.sx = S.inv.px + 4; S.inv.sy = 56; beep(900, 20); }
  if (S.inv.sy >= 0) {
    S.inv.sy -= 4;
    for (uint8_t r = 0; r < 3 && S.inv.sy >= 0; r++)
      for (uint8_t c = 0; c < 8; c++)
        if (bitRead(S.inv.rows[r], c) &&
            overlap(S.inv.sx, S.inv.sy, 1, 4, S.inv.ox + c * 12, S.inv.oy + r * 9, 8, 6)) {
          bitClear(S.inv.rows[r], c); S.inv.sy = -1; addScore(10); sfxPoint(); break;
        }
  }
  uint8_t alive = 0, cols = 0, low = 0;
  for (uint8_t r = 0; r < 3; r++) {
    cols |= S.inv.rows[r];
    if (S.inv.rows[r]) low = r;
    for (uint8_t c = 0; c < 8; c++) alive += bitRead(S.inv.rows[r], c);
  }
  if (!alive) { level++; invWave(); sfxSel(); return; }
  int speed = 2 + alive / 2 - level; if (speed < 1) speed = 1;
  if (++S.inv.wait >= speed) {
    S.inv.wait = 0;
    int lc = 0, rc = 7;
    while (!bitRead(cols, lc)) lc++;
    while (!bitRead(cols, rc)) rc--;
    S.inv.ox += S.inv.dir * 2;
    if (S.inv.ox + lc * 12 <= 0 || S.inv.ox + rc * 12 + 8 >= 128) { S.inv.dir = -S.inv.dir; S.inv.oy += 3; }
  }
  if (S.inv.oy + low * 9 + 6 >= 57) { gameOver = true; sfxHit(); }
  for (uint8_t i = 0; i < 3; i++) {
    Obj &b = S.inv.bomb[i];
    if (!b.t && random(40) == 0) {
      uint8_t c = random(8);
      for (int8_t r = 2; r >= 0; r--)
        if (bitRead(S.inv.rows[r], c)) { b.t = 1; b.x = S.inv.ox + c * 12 + 4; b.y = S.inv.oy + r * 9 + 6; break; }
    }
    if (b.t) {
      b.y += 1.5;
      if (overlap(b.x, b.y, 1, 3, S.inv.px, 58, 9, 5)) { b.t = 0; loseLife(); }
      if (b.y > 63) b.t = 0;
      display.drawFastVLine(b.x, b.y, 3, WHITE);
    }
  }
  hud();
  for (uint8_t r = 0; r < 3; r++)
    for (uint8_t c = 0; c < 8; c++)
      if (bitRead(S.inv.rows[r], c)) {
        int x = S.inv.ox + c * 12, y = S.inv.oy + r * 9;
        const uint8_t *img = (tick & 8) ? (r ? SP_INV1 : SP_CRAB1) : (r ? SP_INV2 : SP_CRAB2);
        sprite(x, y, img, 8, 6);
      }
  stars(0);
  display.fillRect(S.inv.px, 60, 9, 3, WHITE);
  display.fillRect(S.inv.px + 3, 58, 3, 2, WHITE);
  if (S.inv.sy >= 0) display.drawFastVLine(S.inv.sx, S.inv.sy, 4, WHITE);
}

// ===================== 5. ASTEROIDS =====================
void astWave() {
  for (uint8_t i = 0; i < 14; i++) S.ast.rock[i].t = 0;
  uint8_t n = min(2 + level, 7);
  for (uint8_t i = 0; i < n; i++) {
    Obj &r = S.ast.rock[i];
    r.t = 7; r.x = random(2) ? random(0, 30) : random(98, 128); r.y = random(8, 64);
    r.vx = random(-10, 11) / 12.0; r.vy = random(-10, 11) / 12.0;
  }
  S.ast.safe = 40;
}
void astShip() { S.ast.x = 64; S.ast.y = 36; S.ast.vx = S.ast.vy = 0; S.ast.ang = -1.57; S.ast.safe = 50; }
void astInit() { lives = 3; astShip(); for (uint8_t i = 0; i < 4; i++) S.ast.shot[i].t = 0; astWave(); }
void wrap(float &x, float &y) {
  if (x < 0) x += 128; if (x >= 128) x -= 128;
  if (y < 8) y += 56;  if (y >= 64) y -= 56;
}
void astStep() {
  stars(0);
  if (held(LEFT))  S.ast.ang -= 0.18;
  if (held(RIGHT)) S.ast.ang += 0.18;
  float cs = cos(S.ast.ang), sn = sin(S.ast.ang);
  if (held(UP)) { S.ast.vx += cs * 0.12; S.ast.vy += sn * 0.12; }
  S.ast.vx *= 0.98; S.ast.vy *= 0.98;
  S.ast.x += S.ast.vx; S.ast.y += S.ast.vy; wrap(S.ast.x, S.ast.y);
  if (pressed(BA))
    for (uint8_t i = 0; i < 4; i++) if (!S.ast.shot[i].t) {
      Obj &s = S.ast.shot[i];
      s.t = 22; s.x = S.ast.x; s.y = S.ast.y; s.vx = cs * 3; s.vy = sn * 3; beep(1000, 20); break;
    }
  for (uint8_t i = 0; i < 4; i++) {
    Obj &s = S.ast.shot[i];
    if (!s.t) continue;
    s.t--; s.x += s.vx; s.y += s.vy; wrap(s.x, s.y);
    display.fillRect(s.x, s.y, 2, 2, WHITE);
  }
  if (S.ast.safe) S.ast.safe--;
  uint8_t left = 0;
  for (uint8_t i = 0; i < 14; i++) {
    Obj &r = S.ast.rock[i];
    if (!r.t) continue;
    r.x += r.vx; r.y += r.vy; wrap(r.x, r.y);
    for (uint8_t k = 0; k < 4; k++) {
      Obj &s = S.ast.shot[k];
      if (s.t && fabs(s.x - r.x) <= r.t && fabs(s.y - r.y) <= r.t) {
        s.t = 0; addScore(r.t > 4 ? 10 : 20); sfxPoint();
        if (r.t > 4) {                       // split in two
          r.t = 3; r.vx = random(-15, 16) / 10.0; r.vy = random(-15, 16) / 10.0;
          for (uint8_t j = 0; j < 14; j++) if (!S.ast.rock[j].t) {
            S.ast.rock[j] = r; S.ast.rock[j].vx = -r.vx; S.ast.rock[j].vy = -r.vy; break;
          }
        } else r.t = 0;
        break;
      }
    }
    if (!r.t) continue;
    left++;
    if (!S.ast.safe && fabs(S.ast.x - r.x) < r.t + 2 && fabs(S.ast.y - r.y) < r.t + 2) { loseLife(); astShip(); }
    display.drawCircle(r.x, r.y, r.t, WHITE);
  }
  if (!left) { level++; astWave(); sfxSel(); }
  cs = cos(S.ast.ang); sn = sin(S.ast.ang);
  if (!(S.ast.safe & 4))
    display.drawTriangle(S.ast.x + cs * 5, S.ast.y + sn * 5,
                         S.ast.x + cos(S.ast.ang + 2.5) * 4, S.ast.y + sin(S.ast.ang + 2.5) * 4,
                         S.ast.x + cos(S.ast.ang - 2.5) * 4, S.ast.y + sin(S.ast.ang - 2.5) * 4, WHITE);
  hud();
}

// ===================== 6. BLOCKS =====================
const uint16_t SHAPES[7][4] PROGMEM = {
  {0x0F00, 0x2222, 0x00F0, 0x4444}, {0x6600, 0x6600, 0x6600, 0x6600},
  {0x4E00, 0x4640, 0x0E40, 0x4C40}, {0x6C00, 0x4620, 0x06C0, 0x8C40},
  {0xC600, 0x2640, 0x0C60, 0x4C80}, {0x8E00, 0x6440, 0x0E20, 0x44C0},
  {0x2E00, 0x4460, 0x0E80, 0xC440}
};
bool tetCell(uint8_t type, uint8_t rot, uint8_t r, uint8_t c) {
  return pgm_read_word(&SHAPES[type][rot]) & (0x8000 >> (r * 4 + c));
}
bool tetFits(int8_t px, int8_t py, uint8_t rot) {
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++)
      if (tetCell(S.tet.type, rot, r, c)) {
        int8_t x = px + c, y = py + r;
        if (x < 0 || x >= 10 || y >= 20) return false;
        if (y >= 0 && bitRead(S.tet.board[y], x)) return false;
      }
  return true;
}
void tetSpawn() {
  S.tet.type = S.tet.next; S.tet.next = random(7);
  S.tet.px = 3; S.tet.py = 0; S.tet.rot = 0; S.tet.fall = 0;
  if (!tetFits(3, 0, 0)) { gameOver = true; sfxHit(); }
}
void tetInit() {
  lives = 1; S.tet.lines = 0;
  for (uint8_t i = 0; i < 20; i++) S.tet.board[i] = 0;
  S.tet.next = random(7); tetSpawn();
}
void tetLock() {
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++)
      if (tetCell(S.tet.type, S.tet.rot, r, c) && S.tet.py + r >= 0)
        bitSet(S.tet.board[S.tet.py + r], S.tet.px + c);
  uint8_t cleared = 0;
  for (int8_t y = 19; y >= 0; y--)
    if (S.tet.board[y] == 0x03FF) {
      for (int8_t k = y; k > 0; k--) S.tet.board[k] = S.tet.board[k - 1];
      S.tet.board[0] = 0; cleared++; y++;
    }
  if (cleared) {
    static const uint16_t pts[5] PROGMEM = {0, 40, 100, 300, 1200};
    addScore((uint32_t)pgm_read_word(&pts[cleared]) * level / 4); S.tet.lines += cleared; level = 1 + S.tet.lines / 8; sfxPoint();
  } else sfxMove();
  tetSpawn();
}
void tetStep() {
  if (repeatKey(LEFT)  && tetFits(S.tet.px - 1, S.tet.py, S.tet.rot)) S.tet.px--;
  if (repeatKey(RIGHT) && tetFits(S.tet.px + 1, S.tet.py, S.tet.rot)) S.tet.px++;
  if (pressed(BA) || pressed(UP)) {
    uint8_t nr = (S.tet.rot + 1) & 3;
    static const int8_t kick[5] PROGMEM = {0, -1, 1, -2, 2};
    for (uint8_t i = 0; i < 5; i++)
    {
      int8_t k = pgm_read_byte(&kick[i]);
      if (tetFits(S.tet.px + k, S.tet.py, nr)) { S.tet.px += k; S.tet.rot = nr; sfxMove(); break; }
    }
  }
  if (tapB) {
    while (tetFits(S.tet.px, S.tet.py + 1, S.tet.rot)) { S.tet.py++; addScore(1); }
    tetLock();
  } else {
    int delayF = 14 - level; if (delayF < 2) delayF = 2;
    if (held(DOWN)) delayF = 1;
    if (++S.tet.fall >= delayF) {
      S.tet.fall = 0;
      if (tetFits(S.tet.px, S.tet.py + 1, S.tet.rot)) S.tet.py++; else tetLock();
    }
  }
  display.drawRect(48, 1, 32, 62, WHITE);
  for (uint8_t y = 0; y < 20; y++)
    for (uint8_t x = 0; x < 10; x++)
      if (bitRead(S.tet.board[y], x)) display.fillRect(49 + x * 3, 2 + y * 3, 2, 2, WHITE);
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++) {
      if (tetCell(S.tet.type, S.tet.rot, r, c))
        display.fillRect(49 + (S.tet.px + c) * 3, 2 + (S.tet.py + r) * 3, 3, 3, WHITE);
      if (tetCell(S.tet.next, 0, r, c)) display.fillRect(90 + c * 4, 18 + r * 4, 3, 3, WHITE);
    }
  display.setCursor(0, 4);   display.print(F("SCORE"));
  display.setCursor(0, 14);  display.print(score);
  display.setCursor(0, 30);  display.print(F("LINES"));
  display.setCursor(0, 40);  display.print(S.tet.lines);
  display.setCursor(90, 4);  display.print(F("NEXT"));
}

// ===================== 7. RACER =====================
void raceInit() {
  lives = 3; S.race.lane = 1; S.race.road = 0;
  for (uint8_t i = 0; i < 4; i++) { S.race.car[i].t = random(3); S.race.car[i].y = -20 - i * 30; }
}
void raceStep() {
  if (pressed(LEFT)  && S.race.lane > 0) { S.race.lane--; sfxMove(); }
  if (pressed(RIGHT) && S.race.lane < 2) { S.race.lane++; sfxMove(); }
  float v = 1.5 + level * 0.3; if (v > 4) v = 4;
  if (held(BA)) v += 2;
  S.race.road = (S.race.road + (int)v) % 12;
  for (int y = -12; y < 64; y += 12) {
    display.drawFastVLine(54, y + S.race.road, 6, WHITE);
    display.drawFastVLine(74, y + S.race.road, 6, WHITE);
  }
  display.drawFastVLine(34, 0, 64, WHITE); display.drawFastVLine(94, 0, 64, WHITE);
  static uint8_t scroll = 0;
  scroll = (scroll + (int)v) % 32;
  for (int y = -32; y < 64; y += 32) {
    sprite(22, y + scroll + 12, SP_TREE, 8, 8);
    sprite(100, y + scroll + 24, SP_TREE, 8, 8);
    sprite(116, y + scroll + 8, SP_TREE, 8, 8);
  }
  for (uint8_t i = 0; i < 4; i++) {
    Obj &c = S.race.car[i];
    c.y += v;
    int x = 39 + c.t * 20;
    if (c.y > 64) {
      float top = 0;
      for (uint8_t k = 0; k < 4; k++) if (S.race.car[k].y < top) top = S.race.car[k].y;
      c.y = top - 28 - random(12); c.t = random(3);
      addScore(held(BA) ? 2 : 1); level = 1 + score / 15; sfxPoint();
      continue;
    }
    if (c.t == S.race.lane && c.y + 10 > 51 && c.y < 62) { loseLife(); c.y = -90; continue; }
    sprite(x, c.y, SP_ENEMY, 10, 10);
  }
  int px = 39 + S.race.lane * 20;
  sprite(px, 51, SP_CAR, 10, 11);
  display.fillRect(0, 0, 32, 19, BLACK); display.fillRect(100, 0, 28, 8, BLACK);
  display.setCursor(0, 0);  display.print(F("SCORE"));
  display.setCursor(0, 10); display.print(score);
  hearts();
}

// ===================== 8. FLAPPY =====================
void flapInit() {
  lives = 1; S.flap.y = 30; S.flap.vy = -2;
  for (uint8_t i = 0; i < 2; i++) { S.flap.px[i] = 128 + i * 70; S.flap.gap[i] = random(10, 36); S.flap.passed[i] = false; }
}
void flapStep() {
  if (pressed(BA) || pressed(UP)) { S.flap.vy = -2.4; beep(700, 15); }
  S.flap.vy += 0.3; if (S.flap.vy > 3) S.flap.vy = 3;
  S.flap.y += S.flap.vy;
  if (S.flap.y < 0) { S.flap.y = 0; S.flap.vy = 0; }
  if (S.flap.y > 59) loseLife();
  for (uint8_t i = 0; i < 2; i++) {
    S.flap.px[i] -= 2;
    if (S.flap.px[i] < -12) { S.flap.px[i] += 140; S.flap.gap[i] = random(6, 36); S.flap.passed[i] = false; }
    int x = S.flap.px[i], g = S.flap.gap[i], h = 24 - min((int)level, 5);
    if (!S.flap.passed[i] && x + 10 < 24) { S.flap.passed[i] = true; addScore(1); level = 1 + score / 10; sfxPoint(); }
    if (overlap(24, S.flap.y, 5, 4, x, 0, 10, g) || overlap(24, S.flap.y, 5, 4, x, g + h, 10, 64 - g - h)) loseLife();
    display.fillRect(x, 0, 10, g, WHITE);
    display.fillRect(x, g + h, 10, 64 - g - h, WHITE);
    display.fillRect(x - 2, g - 3, 14, 3, WHITE); display.fillRect(x - 2, g + h, 14, 3, WHITE);
    display.drawFastVLine(x + 2, 0, g - 3, BLACK); display.drawFastVLine(x + 2, g + h + 3, 61 - g - h, BLACK);
  }
  sprite(22, (int)S.flap.y - 1, SP_FLAP, 8, 6);
  display.fillRect(0, 0, 20, 9, BLACK);
  display.setCursor(1, 1); display.print(score);
}

// ===================== 9. RUNNER =====================
void runSpawn(Obj &o, int x) {
  o.x = x; o.t = (score > 8 && random(3) == 0) ? 1 : 0;   // 0 cactus, 1 bird
  o.y = random(8, 15);                                    // cactus height
}
void runInit() {
  lives = 1; S.run.y = 0; S.run.vy = 0; S.run.speed = 2.5;
  runSpawn(S.run.ob[0], 140); runSpawn(S.run.ob[1], 230);
}
void runStep() {
  if ((pressed(BA) || pressed(UP)) && S.run.y == 0) { S.run.vy = 4.6; beep(800, 30); }
  S.run.vy -= held(DOWN) ? 1.0 : 0.45;
  S.run.y += S.run.vy;
  if (S.run.y <= 0) { S.run.y = 0; S.run.vy = 0; }
  bool duck = held(DOWN) && S.run.y == 0;
  int h = duck ? 7 : 13, top = 57 - h - (int)S.run.y;
  for (uint8_t i = 0; i < 2; i++) {
    Obj &o = S.run.ob[i];
    o.x -= S.run.speed;
    if (o.x < -12) {
      int other = S.run.ob[1 - i].x;
      runSpawn(o, max(128, other + 70) + random(50));
      addScore(1); level = 1 + score / 10; sfxPoint();
      if (S.run.speed < 5) S.run.speed += 0.1;
    }
    int ox = o.x, oh = o.t ? 5 : (int)o.y, oy = o.t ? 43 : 57 - oh, ow = o.t ? 9 : 5;
    if (overlap(16, top, 8, h, ox, oy, ow, oh)) loseLife();
    if (o.t) sprite(ox, oy, (tick & 4) ? SP_BIRD1 : SP_BIRD2, 9, 6);
    else {
      sprite(ox, 50, SP_CACTUS, 5, 7);
      if (oh > 7) { display.drawFastVLine(ox + 2, oy, oh - 7, WHITE); display.drawFastVLine(ox + 3, oy, oh - 6, WHITE); }
    }
  }
  if (duck) sprite(14, 50, SP_DUCK, 13, 7);
  else sprite(15, 45 - (int)S.run.y, (S.run.y == 0 && (tick & 2)) ? SP_DINO2 : SP_DINO1, 9, 12);
  for (int i = 0; i < 6; i++)                       // moving ground pebbles
    display.drawPixel(127 - (tick * 3 + i * 23) % 128, 59 + (i & 1) * 2, WHITE);
  display.drawCircle(100, 17, 5, WHITE); display.fillCircle(103, 15, 4, BLACK);
  display.drawFastHLine(0, 57, 128, WHITE);
  hud();
}

// ===================== 10. FROG =====================
void frogInit() { lives = 3; S.frog.fx = 60; S.frog.row = 6; for (uint8_t i = 0; i < 5; i++) S.frog.off[i] = random(64); }
static const int8_t  FROG_SPD[5] PROGMEM = {6, -9, 5, -7, 8};
int8_t spd_dir(uint8_t i) { return pgm_read_byte(&FROG_SPD[i]); }
void frogStep() {        // tenths of pixel per frame
  static const uint8_t lenT[5] PROGMEM = {14, 10, 18, 12, 10};
  static const uint8_t gapT[5] PROGMEM = {64, 48, 64, 56, 44};
  if (pressed(UP))                         { S.frog.row--; sfxMove(); }
  if (pressed(DOWN) && S.frog.row < 6)     { S.frog.row++; sfxMove(); }
  if (pressed(LEFT) && S.frog.fx >= 8)     { S.frog.fx -= 8; sfxMove(); }
  if (pressed(RIGHT) && S.frog.fx <= 112)  { S.frog.fx += 8; sfxMove(); }
  if (S.frog.row == 0) {
    addScore(10); if (score % 30 == 0) level++;
    S.frog.row = 6; sfxPoint();
  }
  for (uint8_t i = 0; i < 5; i++) {
    const uint8_t len = pgm_read_byte(&lenT[i]), gap = pgm_read_byte(&gapT[i]);
    S.frog.off[i] += spd_dir(i) * (0.08 + level * 0.02);
    while (S.frog.off[i] >= gap) S.frog.off[i] -= gap;
    while (S.frog.off[i] < 0) S.frog.off[i] += gap;
    int y = 8 + (i + 1) * 8;
    for (int x = (int)S.frog.off[i] - gap; x < 128; x += gap) {
      display.fillRoundRect(x, y + 1, len, 5, 2, WHITE);
      display.drawFastVLine(spd_dir(i) > 0 ? x + len - 4 : x + 3, y + 2, 3, BLACK);
      display.drawPixel(x + 2, y + 6, WHITE); display.drawPixel(x + len - 3, y + 6, WHITE);
      if (S.frog.row == i + 1 && overlap(S.frog.fx + 1, 0, 5, 1, x, 0, len, 1)) {
        loseLife(); S.frog.row = 6; S.frog.fx = 60;
      }
    }
  }
  int y = 8 + S.frog.row * 8;
  sprite(S.frog.fx, y, SP_FROG, 8, 8);
  for (uint8_t x = 0; x < 128; x += 4) display.drawPixel(x, 15, WHITE);
  hud();
}

// ===================== 11. LANDER =====================
void landLevel() {
  S.land.x = random(10, 118); S.land.y = 12; S.land.vx = random(-5, 6) / 20.0; S.land.vy = 0;
  S.land.fuel = max(150, 320 - level * 20);
  S.land.pad = random(2, 27);
  int h = 54;
  for (uint8_t i = 0; i < 33; i++) {
    h = constrain(h + (int)random(-4, 5), 42, 62);
    S.land.ground[i] = h;
  }
  for (uint8_t i = 1; i <= 4; i++) S.land.ground[S.land.pad + i] = S.land.ground[S.land.pad];
}
void landInit() { lives = 3; landLevel(); }
void landStep() {
  S.land.vy += 0.025;
  bool jet = (held(BA) || held(UP)) && S.land.fuel > 0;
  if (jet) { S.land.vy -= 0.065; S.land.fuel -= 2; if (tick % 3 == 0) beep(90, 30); }
  if (held(LEFT)  && S.land.fuel > 0) { S.land.vx -= 0.025; S.land.fuel--; }
  if (held(RIGHT) && S.land.fuel > 0) { S.land.vx += 0.025; S.land.fuel--; }
  if (S.land.fuel < 0) S.land.fuel = 0;
  S.land.x += S.land.vx; S.land.y += S.land.vy;
  if (S.land.x < 3)   { S.land.x = 3;   S.land.vx = 0; }
  if (S.land.x > 124) { S.land.x = 124; S.land.vx = 0; }
  if (S.land.y < 10)  { S.land.y = 10;  S.land.vy = 0; }
  int x = S.land.x, feet = (int)S.land.y + 4;
  int gl = S.land.ground[(x - 3) / 4], gr = S.land.ground[(x + 3) / 4 + 1], gm = S.land.ground[x / 4];
  int ground = min(gm, min(gl, gr));
  int padL = S.land.pad * 4 + 4, padR = padL + 12;
  bool onPad = x >= padL && x <= padR;
  if (onPad) ground = S.land.ground[S.land.pad];
  if (feet >= ground) {
    if (onPad && S.land.vy < 0.55 && fabs(S.land.vx) < 0.3) {
      addScore(50 + S.land.fuel / 4); level++; jingle(J_WIN, 4); landLevel();
    } else { loseLife(); if (!gameOver) { pause_ms(400); flushInput(); landLevel(); } }
    return;
  }
  stars(0);
  for (uint8_t i = 0; i < 32; i++)
    display.drawLine(i * 4, S.land.ground[i], i * 4 + 4, S.land.ground[i + 1], WHITE);
  display.fillRect(padL, S.land.ground[S.land.pad], 13, 2, WHITE);
  int y = S.land.y;
  display.drawCircle(x, y, 2, WHITE);
  display.drawLine(x - 1, y + 2, x - 3, y + 4, WHITE);
  display.drawLine(x + 1, y + 2, x + 3, y + 4, WHITE);
  if (jet && (tick & 1)) display.drawFastVLine(x, y + 4, 3, WHITE);
  display.setCursor(0, 0);  display.print(F("F:")); display.print(S.land.fuel);
  display.setCursor(48, 0); display.print(S.land.vy < 0.55 && fabs(S.land.vx) < 0.3 ? F("SAFE") : F("FAST"));
  hearts();
}

// ===================== 12. MAZE =====================
bool mazeWall(int x, int y) { return (S.maze.wall[y] >> x) & 1UL; }
void mazeOpen(int x, int y) { S.maze.wall[y] &= ~(1UL << x); }
void mazeBuild() {
  for (uint8_t y = 0; y < 13; y++) S.maze.wall[y] = 0x7FFFFFFFUL;
  uint8_t sp = 0;
  S.maze.stack[sp++] = 0; mazeOpen(1, 1);
  static const int8_t dx[4] PROGMEM = {0, 0, -1, 1}, dy[4] PROGMEM = {-1, 1, 0, 0};
  while (sp) {
    uint8_t c = S.maze.stack[sp - 1];
    int cx = (c % 15) * 2 + 1, cy = (c / 15) * 2 + 1;
    uint8_t opt[4], n = 0;
    for (uint8_t d = 0; d < 4; d++) {
      int nx = cx + (int8_t)pgm_read_byte(&dx[d]) * 2, ny = cy + (int8_t)pgm_read_byte(&dy[d]) * 2;
      if (nx > 0 && nx < 30 && ny > 0 && ny < 12 && mazeWall(nx, ny)) opt[n++] = d;
    }
    if (!n) { sp--; continue; }
    uint8_t d = opt[random(n)];
    int8_t ox = pgm_read_byte(&dx[d]), oy = pgm_read_byte(&dy[d]);
    int nx = cx + ox * 2, ny = cy + oy * 2;
    mazeOpen(cx + ox, cy + oy); mazeOpen(nx, ny);
    S.maze.stack[sp++] = (ny / 2) * 15 + nx / 2;
  }
  S.maze.x = 1; S.maze.y = 1;
  S.maze.timeLeft = max(15, 50 - level * 5) * 25;
}
void mazeInit() { lives = 1; mazeBuild(); }
void mazeStep() {
  int x = S.maze.x, y = S.maze.y;
  if (repeatKey(UP)) y--; else if (repeatKey(DOWN)) y++;
  else if (repeatKey(LEFT)) x--; else if (repeatKey(RIGHT)) x++;
  if ((x != S.maze.x || y != S.maze.y) && !mazeWall(x, y)) { S.maze.x = x; S.maze.y = y; sfxMove(); }
  if (S.maze.x == 29 && S.maze.y == 11) {
    addScore(10 + S.maze.timeLeft / 25); level++; jingle(J_WIN, 4); mazeBuild();
  }
  if (--S.maze.timeLeft <= 0) { gameOver = true; sfxHit(); }
  for (uint8_t r = 0; r < 13; r++)
    for (uint8_t c = 0; c < 31; c++)
      if (mazeWall(c, r)) display.fillRect(2 + c * 4, 11 + r * 4, 4, 4, WHITE);
  display.fillRect(2 + S.maze.x * 4, 11 + S.maze.y * 4, 4, 4, WHITE);
  if (tick & 4) display.drawRect(2 + 29 * 4, 11 + 11 * 4, 4, 4, WHITE);
  display.setCursor(0, 0);  display.print(F("S:")); display.print(score);
  display.setCursor(56, 0); display.print(F("L:")); display.print(level);
  display.setCursor(98, 0); display.print(F("T:")); display.print(S.maze.timeLeft / 25);
}

// ===================== 13. MINES =====================
#define M_MINE 1
#define M_OPEN 2
#define M_FLAG 4
#define MINES  16
uint8_t mineCount(int x, int y) {
  uint8_t n = 0;
  for (int j = y - 1; j <= y + 1; j++)
    for (int i = x - 1; i <= x + 1; i++)
      if (i >= 0 && i < 16 && j >= 0 && j < 7 && (S.mine.g[j][i] & M_MINE)) n++;
  return n;
}
void mineInit() {
  lives = 1; S.mine.cx = 8; S.mine.cy = 3; S.mine.placed = false; S.mine.frames = 0;
  memset(S.mine.g, 0, sizeof(S.mine.g));
}
void mineOpen() {
  int cx = S.mine.cx, cy = S.mine.cy;
  if (!S.mine.placed) {                 // first dig is always safe
    for (uint8_t n = 0; n < MINES;) {
      int x = random(16), y = random(7);
      if ((abs(x - cx) <= 1 && abs(y - cy) <= 1) || (S.mine.g[y][x] & M_MINE)) continue;
      S.mine.g[y][x] |= M_MINE; n++;
    }
    S.mine.placed = true;
  }
  uint8_t &c = S.mine.g[cy][cx];
  if (c & (M_OPEN | M_FLAG)) return;
  c |= M_OPEN;
  if (c & M_MINE) { gameOver = true; sfxHit(); return; }
  bool changed = true;
  while (changed) {                     // flood open empty areas
    changed = false;
    for (int y = 0; y < 7; y++)
      for (int x = 0; x < 16; x++)
        if ((S.mine.g[y][x] & M_OPEN) && mineCount(x, y) == 0)
          for (int j = max(0, y - 1); j <= min(6, y + 1); j++)
            for (int i = max(0, x - 1); i <= min(15, x + 1); i++)
              if (!(S.mine.g[j][i] & M_OPEN)) { S.mine.g[j][i] = (S.mine.g[j][i] & M_MINE) | M_OPEN; changed = true; }
  }
  sfxPoint();
  uint16_t opened = 0;
  for (int y = 0; y < 7; y++) for (int x = 0; x < 16; x++) if (S.mine.g[y][x] & M_OPEN) opened++;
  score = opened;
  if (opened == 16 * 7 - MINES) {
    int secs = S.mine.frames / 25;
    addScore(secs < 500 ? 500 - secs : 0);
    gameWon = gameOver = true;
  }
}
void mineStep() {
  if (S.mine.placed && S.mine.frames < 65000) S.mine.frames++;
  if (repeatKey(UP))    S.mine.cy = (S.mine.cy + 6) % 7;
  if (repeatKey(DOWN))  S.mine.cy = (S.mine.cy + 1) % 7;
  if (repeatKey(LEFT))  S.mine.cx = (S.mine.cx + 15) % 16;
  if (repeatKey(RIGHT)) S.mine.cx = (S.mine.cx + 1) % 16;
  if (tapB && !(S.mine.g[S.mine.cy][S.mine.cx] & M_OPEN)) { S.mine.g[S.mine.cy][S.mine.cx] ^= M_FLAG; sfxMove(); }
  if (pressed(BA)) mineOpen();
  uint8_t flags = 0;
  for (int y = 0; y < 7; y++)
    for (int x = 0; x < 16; x++) {
      uint8_t c = S.mine.g[y][x];
      int px = x * 8, py = 8 + y * 8;
      if (c & M_FLAG) flags++;
      if (gameOver && (c & M_MINE)) sprite(px, py, SP_BOMB, 7, 7);
      else if (c & M_OPEN) {
        uint8_t n = mineCount(x, y);
        if (n) { display.setCursor(px + 1, py); display.print(n); }
        else display.drawPixel(px + 3, py + 3, WHITE);
      } else if (c & M_FLAG) {
        display.drawFastVLine(px + 2, py + 1, 6, WHITE); display.fillRect(px + 3, py + 1, 3, 3, WHITE);
      } else display.fillRect(px + 1, py + 1, 5, 5, WHITE);
    }
  if (tick & 4) display.drawRect(S.mine.cx * 8, 8 + S.mine.cy * 8, 8, 8, WHITE);
  display.setCursor(0, 0);  display.print(F("MINES:")); display.print(MINES - flags);
  display.setCursor(80, 0); display.print(F("T:")); display.print(S.mine.frames / 25);
}

// ===================== 14. 2048 =====================
void add2048() {
  uint8_t free = 0;
  for (uint8_t i = 0; i < 16; i++) if (!S.n2048.t[i / 4][i % 4]) free++;
  if (!free) return;
  uint8_t pick = random(free);
  for (uint8_t i = 0; i < 16; i++)
    if (!S.n2048.t[i / 4][i % 4] && pick-- == 0) { S.n2048.t[i / 4][i % 4] = random(10) ? 1 : 2; return; }
}
void init2048() { lives = 1; memset(S.n2048.t, 0, sizeof(S.n2048.t)); add2048(); add2048(); }
uint8_t &cell2048(uint8_t dir, uint8_t line, uint8_t i) {
  if (dir == LEFT)  return S.n2048.t[line][i];
  if (dir == RIGHT) return S.n2048.t[line][3 - i];
  if (dir == UP)    return S.n2048.t[i][line];
  return S.n2048.t[3 - i][line];
}
bool move2048(uint8_t dir) {
  bool moved = false;
  for (uint8_t line = 0; line < 4; line++) {
    uint8_t out[4] = {0, 0, 0, 0}, n = 0;
    bool merged = false;
    for (uint8_t i = 0; i < 4; i++) {
      uint8_t v = cell2048(dir, line, i);
      if (!v) continue;
      if (n && out[n - 1] == v && !merged) { out[n - 1]++; addScore(1u << out[n - 1]); merged = true; }
      else { out[n++] = v; merged = false; }
    }
    for (uint8_t i = 0; i < 4; i++)
      if (cell2048(dir, line, i) != out[i]) { cell2048(dir, line, i) = out[i]; moved = true; }
  }
  return moved;
}
bool stuck2048() {
  for (uint8_t y = 0; y < 4; y++)
    for (uint8_t x = 0; x < 4; x++) {
      uint8_t v = S.n2048.t[y][x];
      if (!v || (x < 3 && v == S.n2048.t[y][x + 1]) || (y < 3 && v == S.n2048.t[y + 1][x])) return false;
    }
  return true;
}
void step2048() {
  for (uint8_t d = UP; d <= RIGHT; d++)
    if (pressed(d)) {
      if (move2048(d)) { add2048(); sfxMove(); if (stuck2048()) { gameOver = true; sfxHit(); } }
      break;
    }
  for (uint8_t y = 0; y < 4; y++)
    for (uint8_t x = 0; x < 4; x++) {
      uint8_t v = S.n2048.t[y][x];
      display.drawRect(x * 24, y * 16, 25, 16 + (y == 3 ? 0 : 1), WHITE);
      if (v) {
        uint16_t n = 1u << v;
        uint8_t digits = n < 10 ? 1 : n < 100 ? 2 : n < 1000 ? 3 : 4;
        if (v >= 14) digits = 5;
        display.setCursor(x * 24 + (v >= 14 ? 0 : 12 - digits * 3), y * 16 + 4);
        if (v >= 14) { display.print(1u << (v - 10)); display.print('K'); }
        else display.print(n);
      }
    }
  display.setCursor(98, 4);  display.print(F("SCORE"));
  display.setCursor(98, 16); display.print(score);
}

// ===================== 15. SIMON =====================
void simonAdd() {
  if (S.simon.len < 100) S.simon.seq[S.simon.len++] = random(4);
  S.simon.phase = 0; S.simon.pos = 0; S.simon.timer = 20; S.simon.lit = 255;
}
void simonInit() { lives = 1; S.simon.len = 0; simonAdd(); }
void simonTone(uint8_t p) { static const uint16_t f[4] PROGMEM = {880, 330, 440, 660}; beep(pgm_read_word(&f[p]), 200); }
void simonStep() {
  if (S.simon.phase == 0) {                       // show the sequence
    int onTime = 12 - min((int)S.simon.len / 3, 7);
    if (S.simon.timer) S.simon.timer--;
    else if (S.simon.lit != 255) {
      S.simon.lit = 255; S.simon.timer = 3; S.simon.pos++;
      if (S.simon.pos >= S.simon.len) { S.simon.phase = 1; S.simon.pos = 0; S.simon.timer = 125; }
    } else { S.simon.lit = S.simon.seq[S.simon.pos]; S.simon.timer = onTime; simonTone(S.simon.lit); }
  } else {                                        // your turn
    if (S.simon.timer) S.simon.timer--;
    if (S.simon.timer < 118) S.simon.lit = 255;
    for (uint8_t d = UP; d <= RIGHT; d++)
      if (pressed(d)) {
        S.simon.lit = d; simonTone(d);
        if (d != S.simon.seq[S.simon.pos]) { gameOver = true; sfxHit(); }
        else if (++S.simon.pos >= S.simon.len) {
          score = S.simon.len; level = S.simon.len + 1;
          if (S.simon.len >= 100) { gameWon = gameOver = true; }
          else { simonAdd(); S.simon.lit = d; S.simon.phase = 2; S.simon.timer = 15; }
        } else S.simon.timer = 125;
        break;
      }
    if (S.simon.phase == 1 && !S.simon.timer) { gameOver = true; sfxHit(); }
  }
  if (S.simon.phase == 2) {                       // short pause between rounds
    if (S.simon.timer) S.simon.timer--;
    else { S.simon.phase = 0; S.simon.lit = 255; S.simon.timer = 8; }
  }
  static const uint8_t px[4] PROGMEM = {52, 52, 26, 78}, py[4] PROGMEM = {8, 44, 26, 26};
  for (uint8_t i = 0; i < 4; i++) {
    uint8_t x = pgm_read_byte(&px[i]), y = pgm_read_byte(&py[i]);
    if (S.simon.lit == i) display.fillRect(x, y, 24, 18, WHITE);
    else display.drawRect(x, y, 24, 18, WHITE);
  }
  display.setCursor(0, 0);  display.print(F("S:")); display.print(score);
  display.setCursor(0, 56); display.print(S.simon.phase == 1 ? F("GO!") : F("WATCH"));
}

// ===================== GAME TABLE =====================
struct Game { const char *name; const char *help; void (*init)(); void (*step)(); };

#define TXT(id, s) const char id[] PROGMEM = s;
TXT(n0, "SNAKE")     TXT(h0,  "Arrows: steer\nHold A: speed up\nEat dots to grow.\nDon't hit walls or\nyour own tail!")
TXT(n1, "PONG")      TXT(h1,  "UP/DOWN: move bat\nLeft bat is yours.\nBeat the CPU for\nbig points.\n3 misses = game over")
TXT(n2, "BREAKOUT")  TXT(h2,  "LEFT/RIGHT: paddle\nA: launch ball\nSmash all bricks.\nBall angle depends\non where you hit it.")
TXT(n3, "INVADERS")  TXT(h3,  "LEFT/RIGHT: move\nA: fire\nDodge the bombs.\nStop the aliens\nbefore they land!")
TXT(n4, "ASTEROIDS") TXT(h4,  "LEFT/RIGHT: rotate\nUP: thrust\nA: fire\nBig rocks split.\nDon't crash!")
TXT(n5, "BLOCKS")    TXT(h5,  "LEFT/RIGHT: move\nUP or A: rotate\nDOWN: fall faster\nTap B: drop\nFill rows to clear.")
TXT(n6, "RACER")     TXT(h6,  "LEFT/RIGHT: lane\nHold A: turbo\n(double points)\nAvoid other cars.\n3 lives.")
TXT(n7, "FLAPPY")    TXT(h7,  "A or UP: flap\nFly through the\ngaps in the pipes.\nOne crash ends it.")
TXT(n8, "RUNNER")    TXT(h8,  "A or UP: jump\nDOWN: duck\nJump the cactus,\nduck under birds.")
TXT(n9, "FROG")      TXT(h9,  "Arrows: hop\nCross the road to\nthe top. Don't get\nsquashed!\n3 lives.")
TXT(n10, "LANDER")   TXT(h10, "A or UP: main jet\nLEFT/RIGHT: side jet\nLand on the thick\npad when it says\nSAFE. Watch fuel!")
TXT(n11, "MAZE")     TXT(h11, "Arrows: walk\nReach the blinking\nexit at bottom right\nbefore the time\nruns out.")
TXT(n12, "MINES")    TXT(h12, "Arrows: move\nA: dig\nTap B: flag\nNumbers = mines\ntouching that box.")
TXT(n13, "2048")     TXT(h13, "Arrows: slide tiles\nEqual tiles merge\nand double.\nBuild 2048 and\nkeep going!")
TXT(n14, "SIMON")    TXT(h14, "Watch the boxes,\nthen repeat with\nthe arrow buttons.\nIt gets longer and\nfaster.")

#define NGAMES 15
const Game GAMES[NGAMES] PROGMEM = {
  {n0, h0, snakeInit, snakeStep}, {n1, h1, pongInit, pongStep},   {n2, h2, brkInit, brkStep},
  {n3, h3, invInit, invStep},     {n4, h4, astInit, astStep},     {n5, h5, tetInit, tetStep},
  {n6, h6, raceInit, raceStep},   {n7, h7, flapInit, flapStep},   {n8, h8, runInit, runStep},
  {n9, h9, frogInit, frogStep},   {n10, h10, landInit, landStep}, {n11, h11, mazeInit, mazeStep},
  {n12, h12, mineInit, mineStep}, {n13, h13, init2048, step2048}, {n14, h14, simonInit, simonStep}
};
const __FlashStringHelper *gameName(uint8_t g) {
  return (const __FlashStringHelper *)pgm_read_ptr(&GAMES[g].name);
}

// ===================== EEPROM HIGH SCORES =====================
#define EE_MAGIC  0xC0DE
#define EE_SOUND  2
#define EE_TABLE  8
#define TOPN      3
struct Entry { char name[3]; uint16_t val; };

int eeAddr(uint8_t g, uint8_t rank) { return EE_TABLE + (g * TOPN + rank) * sizeof(Entry); }
void resetScores() {
  Entry e = {{'-', '-', '-'}, 0};
  for (uint8_t g = 0; g < NGAMES; g++)
    for (uint8_t r = 0; r < TOPN; r++) EEPROM.put(eeAddr(g, r), e);
}
void eeSetup() {
  uint16_t magic;
  EEPROM.get(0, magic);
  if (magic != EE_MAGIC) {
    resetScores();
    EEPROM.update(EE_SOUND, 1);
    magic = EE_MAGIC;
    EEPROM.put(0, magic);
  }
  soundMode = EEPROM.read(EE_SOUND);
  if (soundMode > 2) soundMode = 1;
}
uint16_t bestScore(uint8_t g) { Entry e; EEPROM.get(eeAddr(g, 0), e); return e.val; }

// ===================== SCREENS =====================
void title(const __FlashStringHelper *t) {
  display.fillRect(0, 0, 128, 10, WHITE);
  display.setTextColor(BLACK);
  display.setCursor(3, 1); display.print(t);
  display.setTextColor(WHITE);
}
void show() { display.display(); }
void frameStart() { nextFrame(); display.clearDisplay(); }

uint8_t anim = 0;                              // menu animation clock
int8_t bounce() { uint8_t t = anim % 16; return t < 8 ? t / 2 : (15 - t) / 2; }  // 0..3..0
void fancyTitle(const __FlashStringHelper *t) {
  title(t);
  display.fillRect(100, 0, 28, 10, BLACK);     // little alien flying by
  display.drawFastHLine(100, 0, 28, WHITE);
  sprite(104 + bounce() * 4, 2, (anim & 8) ? SP_INV1 : SP_INV2, 8, 6);
  display.drawFastHLine(0, 11, 128, WHITE);
}

// animated menu. Returns chosen index, or -1 for B (back)
int8_t menu(const __FlashStringHelper *head, LabelFn label, const uint8_t *const *icons,
            uint8_t count, uint8_t &sel) {
  flushInput();
  int barY = 14 + sel * 12, iconX = 128;       // picture slides in from the right
  for (;;) {
    frameStart(); anim++;
    uint8_t old = sel;
    if (repeatKey(UP))   { sel = (sel + count - 1) % count; sfxMove(); }
    if (repeatKey(DOWN)) { sel = (sel + 1) % count; sfxMove(); }
    if (pressed(BA)) { sfxSel(); clearPresses(); return sel; }
    if (pressed(BB)) { sfxMove(); clearPresses(); return -1; }
    clearPresses();
    if (old != sel) iconX = 128;
    iconX -= (iconX - 90 + 1) / 2;
    int target = 14 + sel * 12;
    barY += (target - barY) / 2;               // smooth gliding bar
    if (abs(target - barY) < 2) barY = target;

    stars(anim / 2);
    display.fillRect(0, 12, 86, 52, BLACK);
    fancyTitle(head);
    display.fillRoundRect(0, barY - 2, 84, 11, 3, WHITE);
    for (uint8_t i = 0; i < count; i++) {
      int y = 14 + i * 12;
      display.setTextColor(abs(y - barY) < 6 ? BLACK : WHITE);
      display.setCursor(i == sel ? 8 : 4, y); display.print(label(i));
    }
    display.setTextColor(WHITE);
    bigPic(iconX, 19 + bounce(), (const uint8_t *)pgm_read_ptr(&icons[sel]));
    show();
  }
}

const __FlashStringHelper *mainLabel(uint8_t i) {
  switch (i) { case 0: return F("PLAY GAMES"); case 1: return F("HIGH SCORES");
               case 2: return F("SETTINGS");   default: return F("HOW TO USE"); }
}
const __FlashStringHelper *settingLabel(uint8_t i) {
  switch (i) { case 0: return soundMode == 1 ? F("SOUND: LOUD") : soundMode == 2 ? F("SOUND: SOFT") : F("SOUND: OFF");
               case 1: return F("BUTTON TEST"); case 2: return F("RESET SCORES");
               default: return F("BACK"); }
}

// wait until A (true) or B (false) is pressed
bool waitAB() {
  flushInput();
  for (;;) {
    nextFrame();
    if (pressed(BA)) { sfxSel(); clearPresses(); return true; }
    if (pressed(BB)) { sfxMove(); clearPresses(); return false; }
    clearPresses();
  }
}

// big picture game picker. Returns game number, or -1 for back
int8_t gameMenu(uint8_t &sel) {
  flushInput();
  int off = 112;                               // slide-in distance
  for (;;) {
    frameStart(); anim++;
    if (repeatKey(LEFT)  || repeatKey(UP))   { sel = (sel + NGAMES - 1) % NGAMES; off = -56; sfxMove(); }
    if (repeatKey(RIGHT) || repeatKey(DOWN)) { sel = (sel + 1) % NGAMES; off = 56; sfxMove(); }
    if (pressed(BA)) {                         // zoom effect on select
      sfxSel(); clearPresses();
      for (uint8_t r = 20; r <= 80; r += 12) {
        display.drawRoundRect(64 - r, 29 - r / 2, r * 2, r, 5, WHITE);
        show(); nextFrame();
      }
      return sel;
    }
    if (pressed(BB)) { sfxMove(); clearPresses(); return -1; }
    clearPresses();
    off = off * 3 / 5;

    for (int8_t i = -2; i <= 2; i++) {
      int x = 48 + i * 56 + off;
      uint8_t g = (sel + NGAMES + i) % NGAMES;
      if (x <= -32 || x >= 128) continue;
      if (abs(x - 48) < 28) icon(x, 13 + (off ? 0 : bounce() / 2), g, 2);
      else icon(x + 8, 22, g, 1);
    }
    if (!off) {
      display.drawRoundRect(44, 12, 40, 36, 5, WHITE);
      display.fillTriangle(30 - bounce(), 29, 36 - bounce(), 24, 36 - bounce(), 34, WHITE);
      display.fillTriangle(97 + bounce(), 29, 91 + bounce(), 24, 91 + bounce(), 34, WHITE);
    }
    fancyTitle(F("SELECT GAME"));
    display.setCursor(64 - strlen_P((PGM_P)gameName(sel)) * 3, 50);
    display.print(gameName(sel));
    for (uint8_t i = 0; i < NGAMES; i++) {     // position dots
      if (i == sel) display.fillRect(34 + i * 4, 60, 3, 3, WHITE);
      else display.drawPixel(35 + i * 4, 61, WHITE);
    }
    show();
  }
}

bool loadingScreen(uint8_t g) {
  for (uint8_t p = 0; p <= 100; p += 25) {       // loading bar
    frameStart();
    icon(48, 4, g, 2);
    display.setCursor(64 - strlen_P((PGM_P)gameName(g)) * 3, 41); display.print(gameName(g));
    display.drawRoundRect(10, 52, 108, 9, 3, WHITE);
    display.fillRect(14, 54, p, 5, WHITE);
    show(); beep(300 + p * 8, 25);
  }
  frameStart();                                  // instructions
  title(gameName(g));
  display.setCursor(0, 13);
  display.print((const __FlashStringHelper *)pgm_read_ptr(&GAMES[g].help));
  display.setCursor(0, 56); display.print(F("A:START B:BACK"));
  show();
  return waitAB();
}

void scoreTable(uint8_t g) {
  frameStart();
  title(gameName(g));
  for (uint8_t r = 0; r < TOPN; r++) {
    Entry e; EEPROM.get(eeAddr(g, r), e);
    display.setCursor(10, 16 + r * 12);
    display.print(r + 1); display.print(F(".  "));
    for (uint8_t i = 0; i < 3; i++) display.print(e.name[i]);
    display.print(F("   ")); display.print(e.val);
  }
  icon(108, 24 + bounce(), g, 1);
  if (anim & 8) sprite(110, 15, SP_HEART, 5, 5);
  display.setCursor(0, 56); display.print(F("<  >: GAME   B:BACK"));
  show();
}
void highScores() {
  uint8_t g = 0;
  flushInput();
  for (;;) {
    nextFrame(); anim++;
    if (pressed(BB) || pressed(BA)) { clearPresses(); return; }
    if (repeatKey(LEFT)  || repeatKey(UP))   { g = (g + NGAMES - 1) % NGAMES; sfxMove(); }
    if (repeatKey(RIGHT) || repeatKey(DOWN)) { g = (g + 1) % NGAMES; sfxMove(); }
    clearPresses();
    scoreTable(g);
  }
}

void saveScore(uint8_t g) {
  Entry e[TOPN];
  for (uint8_t r = 0; r < TOPN; r++) EEPROM.get(eeAddr(g, r), e[r]);
  if (score == 0 || score <= e[TOPN - 1].val) return;
  uint8_t rank = 0;
  while (score <= e[rank].val) rank++;
  static char name[3] = {'A', 'A', 'A'};
  uint8_t pos = 0;
  jingle(J_WIN, 6);
  flushInput();
  for (;;) {
    frameStart();
    if (repeatKey(UP))   name[pos] = name[pos] >= 'Z' ? 'A' : name[pos] + 1;
    if (repeatKey(DOWN)) name[pos] = name[pos] <= 'A' ? 'Z' : name[pos] - 1;
    if (pressed(LEFT))  pos = (pos + 2) % 3;
    if (pressed(RIGHT)) pos = (pos + 1) % 3;
    bool done = pressed(BA);
    clearPresses();
    if (done) break;
    title(F("NEW HIGH SCORE!"));
    display.setCursor(10, 14); display.print(F("SCORE: ")); display.print(score);
    display.setTextSize(2);
    for (uint8_t i = 0; i < 3; i++) { display.setCursor(40 + i * 18, 28); display.print(name[i]); }
    display.setTextSize(1);
    display.drawFastHLine(40 + pos * 18, 45, 10, WHITE);
    display.setCursor(0, 56); display.print(F("UP/DN letter  A:SAVE"));
    show();
  }
  for (uint8_t r = TOPN - 1; r > rank; r--) e[r] = e[r - 1];
  memcpy(e[rank].name, name, 3); e[rank].val = score;
  for (uint8_t r = 0; r < TOPN; r++) EEPROM.put(eeAddr(g, r), e[r]);
  sfxSel();
}

// returns true to keep playing, false to quit
bool pauseScreen() {
  frameStart(); title(F("PAUSED"));
  display.setCursor(20, 24); display.print(F("A: CONTINUE"));
  display.setCursor(20, 38); display.print(F("B: QUIT"));
  show();
  bool r = waitAB();
  holdFrames[BB] = 0;
  return r;
}

void playGame(uint8_t g) {
  if (!loadingScreen(g)) return;
  void (*init)() = (void (*)())pgm_read_ptr(&GAMES[g].init);
  void (*step)() = (void (*)())pgm_read_ptr(&GAMES[g].step);
  for (;;) {                                     // replay loop
    randomSeed(micros() ^ analogRead(A0));
    score = 0; level = 1; lives = 1; tick = 0; gameOver = gameWon = false;
    memset(&S, 0, sizeof(S));
    init();
    jingle(J_START, 4);
    flushInput();
    bool quit = false, bArmed = false;
    while (!gameOver && !quit) {
      frameStart();
      if (pressed(BB)) bArmed = true;
      tapB = bArmed && !held(BB);
      if (tapB) bArmed = false;
      if (bArmed && held(BB) && holdFrames[BB] >= 25) {
        bArmed = false;
        if (!pauseScreen()) quit = true;
        flushInput();
        continue;
      }
      tick++;
      step();
      clearPresses();
      show();
    }
    jingle(gameWon ? J_WIN : J_OVER, 4);
    if (!quit) pause_ms(500);
    saveScore(g);
    if (quit) return;
    frameStart();
    title(gameWon ? F("YOU WIN!") : F("GAME OVER"));
    display.setCursor(20, 18); display.print(F("SCORE: ")); display.print(score);
    display.setCursor(20, 30); display.print(F("BEST : ")); display.print(bestScore(g));
    display.setCursor(0, 56);  display.print(F("A:AGAIN  B:MENU"));
    show();
    if (!waitAB()) return;
  }
}

void buttonTest() {
  static const uint8_t xT[NBTN] PROGMEM = {28, 28, 10, 46, 108, 86}, yT[NBTN] PROGMEM = {18, 42, 30, 30, 26, 38};
  static const char lbl[NBTN] PROGMEM = {'U', 'D', 'L', 'R', 'A', 'B'};
  flushInput();
  uint16_t both = 0;
  for (;;) {
    frameStart(); title(F("BUTTON TEST"));
    for (uint8_t i = 0; i < NBTN; i++) {
      uint8_t x = pgm_read_byte(&xT[i]), y = pgm_read_byte(&yT[i]);
      if (held(i)) { display.fillRect(x, y, 11, 11, WHITE); display.setTextColor(BLACK); beep(400 + i * 150, 50); }
      else display.drawRect(x, y, 11, 11, WHITE);
      display.setCursor(x + 3, y + 2); display.print((char)pgm_read_byte(&lbl[i]));
      display.setTextColor(WHITE);
    }
    display.setCursor(0, 56); display.print(F("Hold A+B to exit"));
    show(); clearPresses();
    both = (held(BA) && held(BB)) ? both + 1 : 0;
    if (both > 20) break;
  }
  while (held(BA) || held(BB)) nextFrame();
  clearPresses();
}

void settings() {
  uint8_t sel = 0;
  for (;;) {
    int8_t c = menu(F("SETTINGS"), settingLabel, SET_ICONS, 4, sel);
    if (c < 0 || c == 3) return;
    if (c == 0) { soundMode = (soundMode + 1) % 3; EEPROM.update(EE_SOUND, soundMode); sfxSel(); }
    if (c == 1) buttonTest();
    if (c == 2) {
      frameStart(); title(F("RESET SCORES?"));
      display.setCursor(10, 24); display.print(F("A: YES, ERASE ALL"));
      display.setCursor(10, 38); display.print(F("B: NO"));
      show();
      if (waitAB()) resetScores();
    }
  }
}

void howTo() {
  frameStart(); title(F("HOW TO USE"));
  display.setCursor(0, 13);
  display.print(F("UP/DOWN: scroll\nA: select\nB: back\nIn a game hold B\nto pause or quit."));
  display.setCursor(0, 56); display.print(F("A/B: BACK"));
  show();
  waitAB();
}

// ===================== MAIN =====================
void setup() {
  for (uint8_t i = 0; i < NBTN; i++) pinMode(pgm_read_byte(&BTN_PIN[i]), INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);
  Serial.begin(115200);
  delay(250);                                    // OLED power-up
  if (!display.begin(OLED_ADDR, true)) {
    Serial.println(F("OLED not found"));
    for (;;) {}
  }
  eeSetup();
  display.setTextColor(WHITE);
  display.setTextSize(1);
  display.setTextWrap(false);

  OCR0A = 128;                                   // start button interrupt
  TIMSK0 |= _BV(OCIE0A);

  jingle(J_START, 4);                            // animated boot logo
  for (uint8_t f = 0; f < 36; f++) {
    frameStart();
    stars(f * 2);
    int y = f < 12 ? f * 3 - 24 : 12;
    display.setTextSize(2);
    display.setCursor(40, y);      display.print(F("MEGA"));
    display.setCursor(22, y + 18); display.print(F("CONSOLE"));
    display.setTextSize(1);
    if (f >= 12) { display.setCursor(40, 52); display.print(F("15 GAMES")); }
    sprite((f * 4) % 136 - 8, 2, (f & 4) ? SP_INV1 : SP_INV2, 8, 6);
    show();
  }
}

void loop() {
  static uint8_t mainSel = 0, gameSel = 0;
  int8_t c = menu(F("MEGA CONSOLE"), mainLabel, MAIN_ICONS, 4, mainSel);
  if (c == 0) {
    for (;;) {
      int8_t g = gameMenu(gameSel);
      if (g < 0) break;
      playGame(g);
    }
  } else if (c == 1) highScores();
  else if (c == 2) settings();
  else if (c == 3) howTo();
}
