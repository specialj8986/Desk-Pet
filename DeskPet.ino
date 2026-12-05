// ============================================================================
//  DESK PET "BLOOP"
//  Waveshare ESP32-S3-LCD-1.47 (172x320 ST7789)  -  LovyanGFX
//  Custom anti-aliased renderer + spring-animated face
//  Library needed: LovyanGFX (Library Manager)
// ============================================================================
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <math.h>
#include <string.h>
#include <stdio.h>

// ----------------------------- USER SETTINGS --------------------------------
#define SCREEN_ROTATION  1          // 1 or 3 (landscape). Flip if upside-down.
#define BACKLIGHT_LEVEL  200        // 0..255
#define SPI_FREQ_HZ      40000000   // try 80000000 for faster; lower if glitchy
#define PANEL_INVERT     1          // set 0 if colours look inverted
#define PANEL_BGR        0          // set 1 if red/blue are swapped
#define IDLE_MIN_S       36.0f      // plain-face time
#define IDLE_MAX_S       44.0f
#define EMO_MIN_S        5.0f       // emotion time
#define EMO_MAX_S        10.0f
#define FIRST_IDLE_S     12.0f      // shorter first wait so you see it quickly
#define USE_RGB_LED      1          // 1 = on-board RGB LED animates with the mood
#define RGB_LED_PIN      38         // WS2812 pin on the Waveshare ESP32-S3-LCD-1.47
#define LED_BRIGHTNESS   0.35f      // 0.0 - 1.0 (the LED is very bright up close)
#define SHOW_FPS         0          // 1 = print fps to Serial
#define SKIN_R           95         // face colour (0-255 each). Blue by default.
#define SKIN_G           170        // original peach was 255,176,158
#define SKIN_B           255

// ------------------------------ DISPLAY SETUP -------------------------------
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI      _bus;
  lgfx::Light_PWM    _light;
public:
  LGFX() {
    { auto c = _bus.config();
      c.spi_host = SPI2_HOST; c.spi_mode = 0;
      c.freq_write = SPI_FREQ_HZ; c.freq_read = 16000000;
      c.spi_3wire = true; c.use_lock = true; c.dma_channel = SPI_DMA_CH_AUTO;
      c.pin_sclk = 40; c.pin_mosi = 45; c.pin_miso = -1; c.pin_dc = 41;
      _bus.config(c); _panel.setBus(&_bus); }
    { auto c = _panel.config();
      c.pin_cs = 42; c.pin_rst = 39; c.pin_busy = -1;
      c.panel_width = 172; c.panel_height = 320;
      c.offset_x = 34; c.offset_y = 0; c.offset_rotation = 0;
      c.dummy_read_pixel = 8; c.dummy_read_bits = 1; c.readable = false;
      c.invert = PANEL_INVERT; c.rgb_order = PANEL_BGR;
      c.dlen_16bit = false; c.bus_shared = false;
      _panel.config(c); }
    { auto c = _light.config();
      c.pin_bl = 46; c.invert = false; c.freq = 44100; c.pwm_channel = 7;
      _light.config(c); _panel.setLight(&_light); }
    setPanel(&_panel);
  }
};

static LGFX tft;
static LGFX_Sprite fb(&tft);
static uint16_t* buf = nullptr;
static bool swapped = true;
static int SCRW = 320, SCRH = 172;

// ------------------------------- MATH HELPERS -------------------------------
static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float sat(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float smooth01(float t) { t = sat(t); return t * t * (3 - 2 * t); }
static inline float easeOutCubic(float t) { t = 1 - sat(t); return 1 - t * t * t; }
static inline float easeOutBack(float t) { t = sat(t) - 1; return 1 + 2.70158f * t * t * t + 1.70158f * t * t; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static float frand(float a, float b) { return a + (b - a) * (random(0, 10001) / 10000.0f); }
static int irand(int a, int b) { return (int)random(a, b + 1); }

#define RGBC(r,g,b) ((((uint32_t)(r))<<16)|(((uint32_t)(g))<<8)|((uint32_t)(b)))
#define COL_DARK  RGBC(28,18,24)
#define COL_WHITE RGBC(253,253,250)
#define COL_PUPIL RGBC(20,12,18)

// ------------------------------ PIXEL ACCESS --------------------------------
static inline uint16_t pk(int r, int g, int b) {
  uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  return swapped ? (uint16_t)((c >> 8) | (c << 8)) : c;
}
static inline void upk(uint16_t v, int &r, int &g, int &b) {
  if (swapped) v = (v >> 8) | (v << 8);
  r = (v >> 8) & 0xF8; r |= r >> 5;
  g = (v >> 3) & 0xFC; g |= g >> 6;
  b = (v << 3) & 0xF8; b |= b >> 5;
}
static inline void mixc(int &r, int &g, int &b, uint32_t c, int a) {
  if (a <= 0) return; if (a > 255) a = 255;
  r += ((int)((c >> 16) & 255) - r) * a / 255;
  g += ((int)((c >> 8) & 255) - g) * a / 255;
  b += ((int)(c & 255) - b) * a / 255;
}
static inline void blendPx(int x, int y, uint32_t c, int a) {
  if (a <= 0 || x < 0 || y < 0 || x >= SCRW || y >= SCRH) return;
  uint16_t* p = &buf[y * SCRW + x];
  if (a >= 255) { *p = pk((c >> 16) & 255, (c >> 8) & 255, c & 255); return; }
  int r, g, b; upk(*p, r, g, b); mixc(r, g, b, c, a); *p = pk(r, g, b);
}
static inline int cov(float d) { float c = 0.5f - d; if (c <= 0) return 0; if (c >= 1) return 255; return (int)(c * 255.0f); }

static void fillBG(int r, int g, int b) {
  uint16_t v = pk(r, g, b); uint32_t v2 = ((uint32_t)v << 16) | v;
  uint32_t* p = (uint32_t*)buf; int n = (SCRW * SCRH) / 2;
  for (int i = 0; i < n; i++) p[i] = v2;
}

// ------------------------------ DRAW PRIMITIVES -----------------------------
// approximate signed distance to an ellipse (negative inside), in pixels
static inline float sdEll(float px, float py, float irx, float iry) {
  float ax = px * irx, ay = py * iry; float k0 = sqrtf(ax * ax + ay * ay);
  float bx = ax * irx, by = ay * iry; float k1 = sqrtf(bx * bx + by * by);
  return k1 > 1e-6f ? k0 * (k0 - 1.0f) / k1 : -fminf(1.0f / irx, 1.0f / iry);
}

// anti-aliased thick line with round caps
static void capsule(float x0, float y0, float x1, float y1, float w, uint32_t col, int alpha = 255) {
  float r = w * 0.5f, pad = r + 1.0f;
  int bx0 = imax(0, (int)floorf(fminf(x0, x1) - pad)), bx1 = imin(SCRW - 1, (int)ceilf(fmaxf(x0, x1) + pad));
  int by0 = imax(0, (int)floorf(fminf(y0, y1) - pad)), by1 = imin(SCRH - 1, (int)ceilf(fmaxf(y0, y1) + pad));
  float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, il2 = l2 > 1e-5f ? 1.0f / l2 : 0;
  float rin = r - 1.0f, rin2 = rin > 0 ? rin * rin : -1.0f, rout = r + 1.0f, rout2 = rout * rout;
  for (int y = by0; y <= by1; y++) {
    float py = y + 0.5f - y0;
    for (int x = bx0; x <= bx1; x++) {
      float px = x + 0.5f - x0;
      float t = (px * dx + py * dy) * il2; t = t < 0 ? 0 : (t > 1 ? 1 : t);
      float ex = px - t * dx, ey = py - t * dy, d2 = ex * ex + ey * ey;
      if (d2 >= rout2) continue;
      int a = (d2 <= rin2) ? 255 : cov(sqrtf(d2) - r);
      if (alpha < 255) a = a * alpha / 255;
      blendPx(x, y, col, a);
    }
  }
}

static void polyline(const float* px, const float* py, int n, bool closed, float w, uint32_t col) {
  for (int i = 0; i + 1 < n; i++) capsule(px[i], py[i], px[i + 1], py[i + 1], w, col);
  if (closed && n > 2) capsule(px[n - 1], py[n - 1], px[0], py[0], w, col);
}

// scanline even-odd polygon fill (edges are softened by fillPolyAA)
static void fillPoly(const float* px, const float* py, int n, uint32_t col, int alpha = 255) {
  float miny = 1e9f, maxy = -1e9f;
  for (int i = 0; i < n; i++) { miny = fminf(miny, py[i]); maxy = fmaxf(maxy, py[i]); }
  int y0 = imax(0, (int)floorf(miny)), y1 = imin(SCRH - 1, (int)ceilf(maxy));
  float xs[32];
  for (int y = y0; y <= y1; y++) {
    float yc = y + 0.5f; int k = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
      float ay = py[j], by = py[i];
      if ((ay <= yc && by > yc) || (by <= yc && ay > yc)) {
        if (k < 32) xs[k++] = px[j] + (yc - ay) * (px[i] - px[j]) / (by - ay);
      }
    }
    for (int a = 1; a < k; a++) { float v = xs[a]; int b = a - 1; while (b >= 0 && xs[b] > v) { xs[b + 1] = xs[b]; b--; } xs[b + 1] = v; }
    for (int a = 0; a + 1 < k; a += 2) {
      int xa = imax(0, (int)ceilf(xs[a] - 0.5f)), xb = imin(SCRW - 1, (int)floorf(xs[a + 1] - 0.5f));
      for (int x = xa; x <= xb; x++) blendPx(x, y, col, alpha);
    }
  }
}
static void fillPolyAA(const float* px, const float* py, int n, uint32_t col) {
  fillPoly(px, py, n, col); polyline(px, py, n, true, 1.5f, col);
}

// anti-aliased ellipse with optional fill + stroke
static void ellipseAA(float cx, float cy, float rx, float ry, uint32_t fill, int fa, uint32_t stroke, float sw, int sa = 255) {
  if (rx < 0.3f || ry < 0.3f) return;
  float pad = (sw > 0 ? sw * 0.5f : 0.0f) + 1.0f;
  int x0 = imax(0, (int)floorf(cx - rx - pad)), x1 = imin(SCRW - 1, (int)ceilf(cx + rx + pad));
  int y0 = imax(0, (int)floorf(cy - ry - pad)), y1 = imin(SCRH - 1, (int)ceilf(cy + ry + pad));
  float irx = 1.0f / rx, iry = 1.0f / ry, m = pad / fminf(rx, ry);
  float qin = (m < 1.0f) ? (1 - m) * (1 - m) : -1.0f, qout = (1 + m) * (1 + m);
  for (int y = y0; y <= y1; y++) {
    float fy = y + 0.5f - cy, ay = fy * iry, ay2 = ay * ay;
    for (int x = x0; x <= x1; x++) {
      float fx = x + 0.5f - cx, ax = fx * irx, q = ax * ax + ay2;
      if (q >= qout) continue;
      if (q < qin) { if (fa > 0) blendPx(x, y, fill, fa); continue; }
      float d = sdEll(fx, fy, irx, iry);
      if (fa > 0) { int a = cov(d); if (fa < 255) a = a * fa / 255; blendPx(x, y, fill, a); }
      if (sw > 0) { int a = cov(fabsf(d) - sw * 0.5f); if (sa < 255) a = a * sa / 255; blendPx(x, y, stroke, a); }
    }
  }
}

// soft radial gradient (blush, steam)
static void softCircle(float cx, float cy, float r, uint32_t col, int maxA) {
  int x0 = imax(0, (int)floorf(cx - r)), x1 = imin(SCRW - 1, (int)ceilf(cx + r));
  int y0 = imax(0, (int)floorf(cy - r)), y1 = imin(SCRH - 1, (int)ceilf(cy + r));
  float ir2 = 1.0f / (r * r);
  for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
    float dx = x + 0.5f - cx, dy = y + 0.5f - cy, t = (dx * dx + dy * dy) * ir2;
    if (t >= 1.0f) continue; float k = 1.0f - t;
    blendPx(x, y, col, (int)(maxA * k * k));
  }
}

// anti-aliased (optionally rotated) rounded rectangle with fill + stroke
static void rrect(float cx, float cy, float w, float h, float rad, float ang,
                  uint32_t fill, int fa, uint32_t stroke, float sw, int sa = 255) {
  float hw = w * 0.5f, hh = h * 0.5f; rad = fminf(rad, fminf(hw, hh));
  float c = cosf(ang), s = sinf(ang), pad = (sw > 0 ? sw * 0.5f : 0.0f) + 1.0f;
  float ex = fabsf(c) * hw + fabsf(s) * hh + pad, ey = fabsf(s) * hw + fabsf(c) * hh + pad;
  int x0 = imax(0, (int)floorf(cx - ex)), x1 = imin(SCRW - 1, (int)ceilf(cx + ex));
  int y0 = imax(0, (int)floorf(cy - ey)), y1 = imin(SCRH - 1, (int)ceilf(cy + ey));
  for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
    float px = x + 0.5f - cx, py = y + 0.5f - cy;
    float lx = c * px + s * py, ly = -s * px + c * py;
    float qx = fabsf(lx) - (hw - rad), qy = fabsf(ly) - (hh - rad), d;
    if (qx < 0 && qy < 0) d = fmaxf(qx, qy) - rad;
    else { float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0; d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - rad; }
    if (d > pad) continue;
    if (fa > 0) { int a = cov(d); if (fa < 255) a = a * fa / 255; blendPx(x, y, fill, a); }
    if (sw > 0) { int a = cov(fabsf(d) - sw * 0.5f); if (sa < 255) a = a * sa / 255; blendPx(x, y, stroke, a); }
  }
}

// ------------------------------- SHAPE TABLES -------------------------------
#define HN 24
static float HX[HN], HY[HN];     // heart
static float DPX[13], DPY[13];   // tear drop
static float SPX[8] = {0, .22f, 1, .22f, 0, -.22f, -1, -.22f};   // 4-point sparkle
static float SPY[8] = {-1, -.22f, 0, .22f, 1, .22f, 0, -.22f};
static float STX[10], STY[10];   // 5-point star

static void initShapes() {
  for (int i = 0; i < HN; i++) {
    float t = 2 * PI * i / HN;
    HX[i] = powf(sinf(t), 3.0f);
    HY[i] = -(13 * cosf(t) - 5 * cosf(2 * t) - 2 * cosf(3 * t) - cosf(4 * t)) / 16.0f + 0.1f;
  }
  DPX[0] = 0; DPY[0] = -1.5f;
  for (int k = 0; k < 12; k++) {
    float a = -PI / 2 + 0.62f + k * (2 * PI - 1.24f) / 11.0f;
    DPX[k + 1] = 0.8f * cosf(a); DPY[k + 1] = 0.35f + 0.8f * sinf(a);
  }
  for (int k = 0; k < 10; k++) {
    float r = (k % 2 == 0) ? 1.0f : 0.48f, a = -PI / 2 + k * PI / 5;
    STX[k] = r * cosf(a); STY[k] = r * sinf(a);
  }
}

static void shapeT(const float* sx, const float* sy, int n, float cx, float cy, float sc, float rot,
                   uint32_t fill, bool doFill, uint32_t outline, float ow) {
  float tx[32], ty[32], c = cosf(rot), s = sinf(rot);
  for (int i = 0; i < n; i++) { tx[i] = cx + (sx[i] * c - sy[i] * s) * sc; ty[i] = cy + (sx[i] * s + sy[i] * c) * sc; }
  if (doFill) fillPolyAA(tx, ty, n, fill);
  if (ow > 0) polyline(tx, ty, n, true, ow, outline);
}

// ------------------------------- TEXT HELPERS -------------------------------
static void setF(int id) {
  switch (id) {
    case 0: fb.setFont(&lgfx::fonts::DejaVu12); break;
    case 1: fb.setFont(&lgfx::fonts::DejaVu18); break;
    case 2: fb.setFont(&lgfx::fonts::DejaVu24); break;
    default: fb.setFont(&lgfx::fonts::DejaVu40); break;
  }
}
static void drawTextC(const char* s, float cx, float cy, int font, uint32_t col) {
  setF(font);
  fb.setTextColor(fb.color565((col >> 16) & 255, (col >> 8) & 255, col & 255));
  int w = fb.textWidth(s), h = fb.fontHeight();
  fb.drawString(s, (int)(cx - w * 0.5f), (int)(cy - h * 0.5f));
}

// ------------------------------ FACE PARAMETERS -----------------------------
enum {
  P_EDX, P_EY, P_ERX, P_ERY, P_ERS,
  P_LIDL, P_LIDR, P_TILTL, P_TILTR, P_LOW,
  P_PUX, P_PUY, P_PUR, P_CROSS,
  P_BON, P_BY, P_BTILT, P_BARCH, P_BASYM,
  P_MY, P_MHW, P_ML, P_MR, P_MUP, P_MLO, P_MCW, P_MTONG, P_MTOUT, P_MTEETH, P_MX, P_MWAVE,
  P_BLUSH, P_CLOSE, P_WINK,
  P_HEART, P_SPIRAL, P_SHINE, P_SHADES,
  P_SKR, P_SKG, P_SKB,
  P_FS, P_FCX, P_FCY,
  P_COUNT
};
static const float DEF[P_COUNT] = {
  62, 66, 40, 44, 1,
  0.22f, 0.22f, 0, 0, 0,
  0, 0, 7.5f, 0,
  0, 12, 0, 4, 0,
  136, 58, 0, -3, 8, 8, 1.0f, 0, 0, 0, 0, 0,
  0.2f, 0, 0,
  0, 0, 0, 0,
  SKIN_R, SKIN_G, SKIN_B,
  1, 160, 86
};
static float pos[P_COUNT], vel[P_COUNT], tgt[P_COUNT], SK[P_COUNT], SC[P_COUNT];
#define CUR(i) pos[i]
#define TG(i)  tgt[i]

static void initSprings() {
  for (int i = 0; i < P_COUNT; i++) {
    pos[i] = tgt[i] = DEF[i]; vel[i] = 0; SK[i] = 240; float z = 0.62f;
    if (i == P_PUX || i == P_PUY) { SK[i] = 700; z = 0.9f; }
    if (i == P_CLOSE || i == P_WINK) { SK[i] = 500; z = 0.9f; }
    if (i == P_SKR || i == P_SKG || i == P_SKB) { SK[i] = 45; z = 1.0f; }
    if (i == P_BLUSH) { SK[i] = 70; z = 1.0f; }
    if (i == P_FS || i == P_FCX || i == P_FCY) { SK[i] = 130; z = 0.8f; }
    if (i == P_SHADES) { SK[i] = 100; z = 0.45f; }
    if (i == P_HEART || i == P_SPIRAL || i == P_SHINE) { SK[i] = 180; z = 0.7f; }
    if (i == P_BON) { SK[i] = 200; z = 0.8f; }
    SC[i] = 2.0f * z * sqrtf(SK[i]);
  }
}
static void stepSprings(float dt) {
  int n = (int)ceilf(dt / 0.006f); if (n < 1) n = 1; float h = dt / n;
  for (int s = 0; s < n; s++) for (int i = 0; i < P_COUNT; i++) {
    float a = SK[i] * (tgt[i] - pos[i]) - SC[i] * vel[i];
    vel[i] += a * h; pos[i] += vel[i] * h;
  }
}

// ------------------------------- GLOBAL STATE -------------------------------
static double gNow = 0; static float gA = 0;          // time, wrapped time for oscillators
static float gS = 1, gCX = 160, gCY = 86;             // face transform
static float dX = 0, dY = 0, dS = 0;                  // direct (non-spring) offsets
static float blinkAmt = 0, blinkT = -1; static double nextBlink = 2.0; static bool dbl = false;
static float gazeX = 0, gazeY = 0; static double nextGaze = 1.0;
static double nextVar = 0; static float idleLid = 0.22f, idleSmile = 0, idleMR = -3;
static float noseB = 0;

static inline float SX(float x) { return gCX + (x - 160.0f) * gS; }
static inline float SY(float y) { return gCY + (y - 86.0f) * gS; }

// -------------------------------- PARTICLES ---------------------------------
enum { PT_HEART, PT_SPARK, PT_TEAR, PT_CONF, PT_TEXT, PT_STEAM, PT_STAR };
struct Part { bool on; uint8_t type; float x, y, vx, vy, age, life, size, rot, vr, g, ph; uint32_t col; char ch[2]; };
static Part parts[60];
static const uint32_t CONF_COLS[6] = {RGBC(255,86,102), RGBC(255,205,60), RGBC(90,200,255), RGBC(120,220,120), RGBC(190,120,255), RGBC(255,255,255)};

static void spawn(int type, float x, float y, float vx, float vy, float life, float size, uint32_t col, float grav = 0, char ch = 0) {
  for (int i = 0; i < 60; i++) if (!parts[i].on) {
    Part &p = parts[i]; p.on = true; p.type = type; p.x = x; p.y = y; p.vx = vx; p.vy = vy;
    p.age = 0; p.life = life; p.size = size; p.rot = frand(-0.4f, 0.4f); p.vr = frand(-3, 3);
    p.g = grav; p.ph = frand(0, 6.28f); p.col = col; p.ch[0] = ch; p.ch[1] = 0;
    if (type == PT_CONF) p.rot = frand(0, 6.28f);
    return;
  }
}
static void updateParticles(float dt) {
  for (int i = 0; i < 60; i++) if (parts[i].on) {
    Part &p = parts[i]; p.age += dt;
    if (p.age >= p.life) { p.on = false; continue; }
    p.vy += p.g * dt; p.x += p.vx * dt; p.y += p.vy * dt; p.rot += p.vr * dt;
    if (p.type == PT_HEART) p.x += sinf(p.age * 5 + p.ph) * 14 * dt;
    if (p.type == PT_CONF) p.vx *= (1.0f - 1.4f * dt);
  }
}
static void drawParticles() {
  for (int i = 0; i < 60; i++) if (parts[i].on) {
    Part &p = parts[i];
    float e = smooth01(p.age / 0.18f) * smooth01((p.life - p.age) / 0.35f);
    switch (p.type) {
      case PT_HEART: shapeT(HX, HY, HN, p.x, p.y, p.size * e, p.rot * 0.5f, p.col, true, 0, 0); break;
      case PT_SPARK: shapeT(SPX, SPY, 8, p.x, p.y, p.size * e * (0.75f + 0.25f * sinf(p.age * 14 + p.ph)), p.rot, p.col, true, 0, 0); break;
      case PT_STAR:  shapeT(STX, STY, 10, p.x, p.y, p.size * e, p.rot, p.col, true, COL_DARK, 1.6f); break;
      case PT_TEAR:  shapeT(DPX, DPY, 13, p.x, p.y, p.size * e, 0, p.col, true, 0, 0); break;
      case PT_CONF: {
        float len = p.size * (0.35f + 0.65f * fabsf(cosf(p.age * 9 + p.ph)));
        capsule(p.x - cosf(p.rot) * len, p.y - sinf(p.rot) * len, p.x + cosf(p.rot) * len, p.y + sinf(p.rot) * len, 3.6f, p.col);
      } break;
      case PT_STEAM: softCircle(p.x, p.y, p.size * (0.6f + p.age / p.life), p.col, (int)(140 * e)); break;
      case PT_TEXT: {
        int f = p.size < 0.6f ? 0 : (p.size < 0.9f ? 1 : (p.size < 1.2f ? 2 : 3));
        drawTextC(p.ch, p.x, p.y, f, p.col);
      } break;
    }
  }
}

// ------------------------------ SPEECH BUBBLE -------------------------------
static char bubText[96]; static char bubLines[4][48]; static float bubLW[4]; static int bubNL = 0;
static int bubFont = 1; static float bubBW = 100, bubBH = 40; static int bubLH = 22;
static bool bubOn = false; static float bubS = 0, bubV = 0; static double bubSayT = 0;

static int wrapText(const char* s, int font, int maxW, int maxLines) {
  setF(font); bubNL = 0; char cur[48] = ""; bool over = false;
  const char* p = s; char word[32];
  while (*p) {
    while (*p == ' ') p++; if (!*p) break;
    int k = 0; while (*p && *p != ' ' && k < 31) word[k++] = *p++; word[k] = 0;
    char trial[90]; if (cur[0]) snprintf(trial, sizeof trial, "%s %s", cur, word); else snprintf(trial, sizeof trial, "%s", word);
    if (!cur[0] || fb.textWidth(trial) <= maxW) { strncpy(cur, trial, 47); cur[47] = 0; }
    else {
      if (bubNL < maxLines) strcpy(bubLines[bubNL++], cur); else over = true;
      strncpy(cur, word, 47); cur[47] = 0;
    }
  }
  if (cur[0]) { if (bubNL < maxLines) strcpy(bubLines[bubNL++], cur); else over = true; }
  return bubNL + (over ? 1 : 0);
}
static void layoutBubble() {
  bubFont = 1; int n = wrapText(bubText, 1, 266, 2);
  if (n > 2) { bubFont = 0; wrapText(bubText, 0, 266, 4); }
  setF(bubFont); bubLH = fb.fontHeight() + 1;
  float wm = 0; for (int i = 0; i < bubNL; i++) { bubLW[i] = (float)fb.textWidth(bubLines[i]); if (bubLW[i] > wm) wm = bubLW[i]; }
  bubBW = wm + 30; bubBH = bubNL * bubLH + 16;
}
static void say(const char* s) {
  strncpy(bubText, s, 95); bubText[95] = 0; layoutBubble();
  if (bubOn) bubS = 0.55f;
  bubOn = true; bubSayT = gNow;
}
static void hush() { bubOn = false; }

static void drawBubble() {
  if (bubS < 0.02f) return;
  float s = bubS, cx = 160, top = 3;
  float tailX = clampf(SX(160), cx - bubBW * 0.5f + 24, cx + bubBW * 0.5f - 24);
  float ax = tailX, ay = top + bubBH + 9;
  float rcx = ax + (cx - ax) * s, rcy = ay + ((top + bubBH * 0.5f) - ay) * s;
  float w = bubBW * s, h = bubBH * s, r = 14 * s, by = rcy + h * 0.5f;
  rrect(rcx + 2, rcy + 3, w, h, r, 0, RGBC(60, 20, 20), 50, 0, 0);
  rrect(rcx, rcy, w, h, r, 0, RGBC(255, 255, 252), 255, COL_DARK, 3.2f);
  float tx[3] = {ax - 9 * s, ax + 7 * s, ax}, ty[3] = {by - 2.5f, by - 2.5f, ay};
  fillPoly(tx, ty, 3, RGBC(255, 255, 252));
  float lx[3] = {ax - 9 * s, ax, ax + 7 * s}, ly[3] = {by - 1.0f, ay, by - 1.0f};
  polyline(lx, ly, 3, false, 3.2f, COL_DARK);
  if (s > 0.9f) {
    setF(bubFont); fb.setTextColor(fb.color565(30, 20, 28));
    int vis = (int)((gNow - bubSayT) * 28.0f);
    for (int i = 0; i < bubNL; i++) {
      int len = strlen(bubLines[i]), take = vis < len ? vis : len; if (take <= 0) break;
      char tmp[48]; memcpy(tmp, bubLines[i], take); tmp[take] = 0;
      fb.drawString(tmp, (int)(rcx - bubLW[i] * 0.5f), (int)(rcy - bubNL * bubLH * 0.5f + i * bubLH));
      vis -= len + 1;
    }
  }
}
static bool bubTyping() { return bubOn && bubS > 0.8f && (gNow - bubSayT) * 28.0f < strlen(bubText); }

// ---------------------------------- EYES ------------------------------------
static void drawEye(float cx, float cy, float rx, float ry, float lid, float tilt, int inner, float low,
                    float pupx, float pupy, float pr, float sw, int skr, int skg, int skb,
                    float heart, float spiral, float shine, float closeAmt, float spin) {
  if (rx < 2 || ry < 0.4f) return;
  uint32_t skin = RGBC(skr, skg, skb);
  float pad = sw * 0.5f + 1.5f;
  int x0 = imax(0, (int)floorf(cx - rx - pad)), x1 = imin(SCRW - 1, (int)ceilf(cx + rx + pad));
  int y0 = imax(0, (int)floorf(cy - ry - pad)), y1 = imin(SCRH - 1, (int)ceilf(cy + ry + pad));
  float irx = 1.0f / rx, iry = 1.0f / ry, m = pad / fminf(rx, ry);
  float qin = (m < 1.0f) ? (1 - m) * (1 - m) : -1.0f, qout = (1 + m) * (1 + m);
  float lw = sw * 0.9f, lidY = -ry + 2.0f * ry * lid, tn = tanf(tilt), cs = cosf(tilt);
  // lower-lid "cheek" cover: same ellipse shifted down (gives the happy ^ ^ look)
  bool hasB = low > 0.01f; float g = sw * 0.6f;
  float brx = rx + g, bry = ry + g;
  float off0 = 2 * ry + sw + 2 * g, off1 = sw * 0.6f + g, bcy = lerpf(off0, off1, sat(low));
  float bi_rx = 1.0f / brx, bi_ry = 1.0f / bry, bm = pad / fminf(brx, bry);
  float bqin = (bm < 1.0f) ? (1 - bm) * (1 - bm) : -1.0f, bqout = (1 + bm) * (1 + bm);
  // pupil
  float pxc = cx + pupx * fmaxf(0.0f, rx - pr - sw * 0.7f), pyc = cy + pupy * fmaxf(0.0f, ry - pr - sw * 0.7f);
  float pe = pr * (1.0f - sat(fmaxf(heart, spiral)));
  float pin2 = pe > 1.0f ? (pe - 1) * (pe - 1) : -1.0f, pout2 = pe > 0.4f ? (pe + 1) * (pe + 1) : -1.0f;

  for (int y = y0; y <= y1; y++) {
    float fy = y + 0.5f - cy, ay = fy * iry, ay2 = ay * ay;
    float byy = fy - bcy, bqy = byy * bi_ry; bqy *= bqy;
    for (int x = x0; x <= x1; x++) {
      float fx = x + 0.5f - cx, ax = fx * irx, q = ax * ax + ay2;
      if (q >= qout) continue;
      int aE = 255, aO = 0;
      if (q >= qin) { float d = sdEll(fx, fy, irx, iry); aE = cov(d); aO = cov(fabsf(d) - sw * 0.5f); }
      int aB = 0, aBL = 0;
      if (hasB) {
        float bx = fx * bi_rx, bq = bx * bx + bqy;
        if (bq < bqin) aB = 255;
        else if (bq < bqout) { float dB = sdEll(fx, byy, bi_rx, bi_ry); aB = cov(dB); aBL = cov(fabsf(dB) - lw * 0.5f); }
      }
      if (aE == 0 && aO == 0) continue;
      float yl = lidY + tn * (inner * fx), s = (yl - fy) * cs;
      int aL = cov(-s), aLL = (fabsf(s) < lw * 0.5f + 1.0f) ? cov(fabsf(s) - lw * 0.5f) : 0;
      uint16_t* p = &buf[y * SCRW + x];
      int r, gg, b; upk(*p, r, gg, b);
      if (aE > 0) {
        mixc(r, gg, b, COL_WHITE, aE);
        float ddx = x + 0.5f - pxc, ddy = y + 0.5f - pyc, d2 = ddx * ddx + ddy * ddy; int aP = 0;
        if (d2 <= pin2) aP = 255; else if (d2 < pout2) aP = cov(sqrtf(d2) - pe);
        if (aP > 0) mixc(r, gg, b, COL_PUPIL, aP * aE / 255);
        int aC = (aL > aB ? aL : aB) * (aE > aO ? aE : aO) / 255; if (aC > 0) mixc(r, gg, b, skin, aC);
      }
      int aD = aO * (255 - aB) / 255;
      int t1 = aLL * aE / 255; if (t1 > aD) aD = t1;
      t1 = aBL * aE / 255; if (t1 > aD) aD = t1;
      if (aD > 0) mixc(r, gg, b, COL_DARK, aD);
      *p = pk(r, gg, b);
    }
  }
  if (heart > 0.03f && closeAmt < 0.6f) {
    float sz = heart * fminf(rx, ry) * 0.55f, hx = cx + pupx * rx * 0.2f, hy = cy + pupy * ry * 0.2f + sz * 0.08f;
    shapeT(HX, HY, HN, hx, hy, sz, 0, RGBC(255, 58, 96), true, COL_DARK, fmaxf(1.8f, sw * 0.5f));
    capsule(hx - sz * 0.5f, hy - sz * 0.35f, hx - sz * 0.32f, hy - sz * 0.58f, fmaxf(1.6f, sz * 0.16f), COL_WHITE, 210);
  }
  if (spiral > 0.03f && closeAmt < 0.6f) {
    float R = fminf(rx, ry) * 0.8f * spiral, px[32], py[32]; const int N = 30;
    for (int i = 0; i <= N; i++) { float a = spin + i * 0.62f, rr = R * i / N; px[i] = cx + cosf(a) * rr; py[i] = cy + sinf(a) * rr; }
    polyline(px, py, N + 1, false, fmaxf(2.0f, sw * 0.55f), COL_DARK);
  }
  if (shine > 0.03f && closeAmt < 0.5f && pr > 3) {
    ellipseAA(pxc - pr * 0.32f, pyc - pr * 0.38f, pr * 0.30f * shine, pr * 0.30f * shine, COL_WHITE, 255, 0, 0);
    ellipseAA(pxc + pr * 0.38f, pyc + pr * 0.32f, pr * 0.14f * shine, pr * 0.14f * shine, COL_WHITE, 255, 0, 0);
  }
}

// ---------------------------------- BROWS -----------------------------------
static void drawBrows(float look, float lookY) {
  float on = sat(CUR(P_BON)); if (on < 0.04f) return;
  float S = gS, edx = CUR(P_EDX), tilt = CUR(P_BTILT), tn = tanf(tilt);
  for (int side = 0; side < 2; side++) {
    float sc = side ? CUR(P_ERS) : 1.0f, inner = side ? -1.0f : 1.0f;
    float ex = (side ? SX(160 + edx) : SX(160 - edx)) + look * 4 * S;
    float ryS = CUR(P_ERY) * S * sc, cyE = SY(CUR(P_EY)) + lookY * 2.5f * S;
    float lift = CUR(P_BY) + (side ? CUR(P_BASYM) : 0.0f);
    float by = cyE - ryS - lift * S, hl = CUR(P_ERX) * S * sc * 0.85f * (0.5f + 0.5f * on);
    float px[9], py[9];
    for (int i = 0; i < 9; i++) {
      float u = -1.0f + 2.0f * i / 8.0f, dx = u * hl;
      px[i] = ex + dx; py[i] = by + tn * (inner * dx) - CUR(P_BARCH) * S * (1 - u * u);
    }
    polyline(px, py, 9, false, fmaxf(3.0f, 7.0f * S * on), COL_DARK);
  }
}

// ---------------------------------- MOUTH -----------------------------------
static void drawMouth(float look) {
  float S = gS, hw = CUR(P_MHW), my = CUR(P_MY), mx = CUR(P_MX) + look * 2.0f;
  float up = CUR(P_MUP), lo = CUR(P_MLO); if (lo < up) lo = up;
  float cw = CUR(P_MCW), wave = CUR(P_MWAVE);
  float yl = my + CUR(P_ML), yr = my + CUR(P_MR), mw = fmaxf(2.8f, 5.4f * S);
  const int N = 14; float ux[N + 1], uy[N + 1], lx[N + 1], ly[N + 1];
  for (int i = 0; i <= N; i++) {
    float t = (float)i / N, mt = 1 - t, b0 = mt * mt * mt, b1 = 3 * mt * mt * t, b2 = 3 * mt * t * t, b3 = t * t * t;
    float xx = 160.0f + b0 * (-hw) + b1 * (-hw * cw) + b2 * (hw * cw) + b3 * hw + mx;
    float wv = wave * sinf(t * 9.42f + gA * 7.0f) * sinf(t * PI);
    float yu = b0 * yl + b1 * (yl + 1.3333f * up) + b2 * (yr + 1.3333f * up) + b3 * yr + wv;
    float yb = b0 * yl + b1 * (yl + 1.3333f * lo) + b2 * (yr + 1.3333f * lo) + b3 * yr + wv;
    ux[i] = SX(xx); uy[i] = SY(yu); lx[i] = SX(xx); ly[i] = SY(yb);
  }
  bool open = (lo - up) > 1.2f;
  float pxm[2 * (N + 1)], pym[2 * (N + 1)];
  for (int i = 0; i <= N; i++) { pxm[i] = ux[i]; pym[i] = uy[i]; }
  for (int i = 0; i <= N; i++) { pxm[N + 1 + i] = lx[N - i]; pym[N + 1 + i] = ly[N - i]; }
  if (open) {
    fillPoly(pxm, pym, 2 * (N + 1), RGBC(92, 24, 40));
    float tong = sat(CUR(P_MTONG));
    if (tong > 0.03f) {   // tongue inside the mouth
      float tx[20], ty[20]; int n = 0; float th = tong * 0.55f * (lo - up) * S;
      for (int i = 3; i <= 11; i++) { tx[n] = lx[i]; ty[n] = ly[i]; n++; }
      for (int i = 11; i >= 3; i--) { tx[n] = lx[i]; ty[n] = ly[i] - th * sinf(PI * (i - 3) / 8.0f); n++; }
      fillPolyAA(tx, ty, n, RGBC(255, 112, 138));
      capsule(lx[7], ly[7] - th * 0.95f, lx[7], ly[7] - th * 0.35f, fmaxf(1.6f, 2.2f * S), RGBC(214, 70, 100));
    }
    float teeth = sat(CUR(P_MTEETH));
    if (teeth > 0.05f) {  // upper teeth strip
      float tx[32], ty[32]; int n = 0; float td = fminf(0.3f * (lo - up), 11.0f) * S * teeth;
      for (int i = 0; i <= N; i++) { tx[n] = ux[i]; ty[n] = uy[i]; n++; }
      for (int i = N; i >= 0; i--) { tx[n] = ux[i]; ty[n] = uy[i] + td * sinf(PI * i / N); n++; }
      fillPolyAA(tx, ty, n, RGBC(255, 255, 250));
    }
  }
  float tout = sat(CUR(P_MTOUT));
  if (tout > 0.03f) {     // tongue sticking out
    float cx = lx[7], cy = ly[7], tw = 15 * S * sqrtf(tout), th = 26 * S * tout;
    float tx[14], ty[14]; int n = 0;
    tx[n] = cx - tw; ty[n++] = cy - 4 * S;
    for (int k = 0; k <= 8; k++) { float a = PI - PI * k / 8.0f; tx[n] = cx + cosf(a) * tw; ty[n++] = cy + th - tw + sinf(a) * tw; }
    tx[n] = cx + tw; ty[n++] = cy - 4 * S;
    fillPolyAA(tx, ty, n, RGBC(255, 112, 138));
    polyline(tx, ty, n, false, mw * 0.85f, COL_DARK);
    capsule(cx, cy, cx, cy + th * 0.55f, fmaxf(1.8f, 2.4f * S), RGBC(214, 70, 100));
  }
  if (open) polyline(pxm, pym, 2 * (N + 1), true, mw, COL_DARK);
  else polyline(ux, uy, N + 1, false, mw, COL_DARK);
}

static void drawNose(float look) {
  float S = gS, cx = SX(160) + look * 2.5f * S, cy = SY(101); float px[9], py[9];
  for (int i = 0; i < 9; i++) { float a = PI * (0.12f + 0.76f * i / 8.0f); px[i] = cx + cosf(a) * 9 * S; py[i] = cy + sinf(a) * 5 * S; }
  polyline(px, py, 9, false, fmaxf(2.4f, 4.0f * S), COL_DARK);
}

// -------------------------------- SUNGLASSES --------------------------------
static void drawShades(float look) {
  float k = CUR(P_SHADES); if (k < 0.01f) return;
  float S = gS, edx = CUR(P_EDX), dy = (k - 1.0f) * 140.0f * S;
  float cyE = SY(CUR(P_EY)) + dy, cxL = SX(160 - edx) + look * 4 * S, cxR = SX(160 + edx) + look * 4 * S;
  float w = 2 * (CUR(P_ERX) + 9) * S, h = 2 * (CUR(P_ERY) + 6) * S, lw = fmaxf(3.0f, 4.6f * S);
  capsule(cxL + w * 0.5f - 6 * S, cyE - 8 * S, cxR - w * 0.5f + 6 * S, cyE - 8 * S, fmaxf(3.0f, 5.5f * S), COL_DARK);
  capsule(cxL - w * 0.5f + 4 * S, cyE - 12 * S, cxL - w * 0.5f - 44 * S, cyE - 26 * S, fmaxf(3.0f, 5.0f * S), COL_DARK);
  capsule(cxR + w * 0.5f - 4 * S, cyE - 12 * S, cxR + w * 0.5f + 44 * S, cyE - 26 * S, fmaxf(3.0f, 5.0f * S), COL_DARK);
  float cxs[2] = {cxL, cxR};
  for (int i = 0; i < 2; i++) {
    float cx = cxs[i];
    rrect(cx, cyE, w, h, 20 * S, 0, RGBC(24, 24, 34), 255, COL_DARK, lw);
    capsule(cx - 20 * S, cyE + 14 * S, cx - 2 * S, cyE - 20 * S, fmaxf(2.0f, 5 * S), COL_WHITE, 60);
    capsule(cx - 6 * S, cyE + 16 * S, cx + 8 * S, cyE - 8 * S, fmaxf(1.5f, 3 * S), COL_WHITE, 45);
  }
}

// ---------------------------------- FACE ------------------------------------
static void drawFace() {
  const float S = gS;
  int skr = (int)clampf(CUR(P_SKR), 0, 255), skg = (int)clampf(CUR(P_SKG), 0, 255), skb = (int)clampf(CUR(P_SKB), 0, 255);
  fillBG(skr, skg, skb);
  float look = clampf(CUR(P_PUX), -1, 1), lookY = clampf(CUR(P_PUY), -1, 1);

  float bl = CUR(P_BLUSH);                     // blush
  if (bl > 0.02f) {
    int a = (int)clampf(bl * 130, 0, 205); float r = 26 * S * (0.9f + 0.1f * bl);
    softCircle(SX(52) + look * 2 * S, SY(116), r, RGBC(255, 92, 112), a);
    softCircle(SX(268) + look * 2 * S, SY(116), r, RGBC(255, 92, 112), a);
  }
  drawNose(look);

  float edx = CUR(P_EDX), rx = CUR(P_ERX) * S, ry = CUR(P_ERY) * S, rs = CUR(P_ERS);
  float cxL = SX(160 - edx) + look * 4 * S, cxR = SX(160 + edx) + look * 4 * S, cyE = SY(CUR(P_EY)) + lookY * 2.5f * S;
  float sw = fmaxf(2.6f, 5.4f * S);
  float closeAll = sat(fmaxf(CUR(P_CLOSE), blinkAmt)), closeR = sat(fmaxf(closeAll, CUR(P_WINK)));
  float ryL = fmaxf(0.7f, ry * (1.0f - 0.93f * closeAll)), ryR = fmaxf(0.7f, ry * rs * (1.0f - 0.93f * closeR));
  float low = clampf(CUR(P_LOW), 0, 1.1f), pr = CUR(P_PUR) * S;
  float heart = fmaxf(0, CUR(P_HEART)), spiral = fmaxf(0, CUR(P_SPIRAL)), shine = sat(CUR(P_SHINE));
  float pux = CUR(P_PUX), puy = clampf(CUR(P_PUY), -1, 1), cross = CUR(P_CROSS), spin = gA * 3.2f;
  drawEye(cxL, cyE, rx, ryL, sat(CUR(P_LIDL)), CUR(P_TILTL), +1, low, clampf(pux + cross, -1, 1), puy, pr, sw,
          skr, skg, skb, heart, spiral, shine, closeAll, spin);
  drawEye(cxR, cyE, rx * rs, ryR, sat(CUR(P_LIDR)), CUR(P_TILTR), -1, low, clampf(pux - cross, -1, 1), puy, pr, sw,
          skr, skg, skb, heart, spiral, shine, closeR, -spin);
  drawBrows(look, lookY);
  drawMouth(look);
  drawShades(look);
}

// ----------------------------------- PROPS ----------------------------------
static void circ(float x, float y, float r, uint32_t c) { ellipseAA(x, y, r, r, c, 255, 0, 0); }

static void drawAnger(float t) {
  float S = gS, cx = SX(262), cy = SY(22), u = smooth01(t / 0.3f);
  float a = 14 * u * S * (1.0f + 0.18f * sinf(t * 14)), w = fmaxf(2.4f, 3.6f * S);
  for (int sx = -1; sx <= 1; sx += 2) for (int sy = -1; sy <= 1; sy += 2) {
    float px[3] = {cx + sx * 0.2f * a, cx + sx * 0.78f * a, cx + sx * 1.0f * a};
    float py[3] = {cy + sy * 1.0f * a, cy + sy * 0.78f * a, cy + sy * 0.2f * a};
    polyline(px, py, 3, false, w, RGBC(232, 48, 52));
  }
}
static void drawOrbit(float t) {
  float S = gS, cx = SX(160), cy = SY(8);
  for (int i = 0; i < 4; i++) {
    float a = t * 3.2f + i * 1.5708f;
    shapeT(STX, STY, 10, cx + cosf(a) * 78 * S, cy + sinf(a) * 14 * S, (7 + 3 * sinf(a)) * S, a, RGBC(255, 214, 64), true, COL_DARK, 1.4f);
  }
}
static void drawNoseBubble() {
  if (noseB < 0.02f) return;
  float S = gS, x = SX(172), y = SY(108), r = (3 + 17 * noseB) * S;
  ellipseAA(x, y, r, r, COL_WHITE, 70, RGBC(120, 180, 235), fmaxf(1.8f, 2.4f * S));
  capsule(x - r * 0.45f, y - r * 0.4f, x - r * 0.15f, y - r * 0.65f, fmaxf(1.5f, r * 0.14f), COL_WHITE, 190);
}

// ---- gift + items ----
static int giftItem = 0; static uint32_t giftCol = RGBC(255, 72, 96), ribCol = RGBC(255, 236, 170);

static void drawItem(int type, float x, float y, float s, float rot) {
  float c = cosf(rot), sn = sinf(rot);
  #define TXF(ox, oy) (x + ((ox) * c - (oy) * sn) * s)
  #define TYF(ox, oy) (y + ((ox) * sn + (oy) * c) * s)
  if (type == 0) {        // heart
    shapeT(HX, HY, HN, x, y, s, rot, RGBC(255, 64, 100), true, COL_DARK, 3.0f);
    capsule(TXF(-0.55f, -0.4f), TYF(-0.55f, -0.4f), TXF(-0.35f, -0.65f), TYF(-0.35f, -0.65f), 3.0f, COL_WHITE, 220);
  } else if (type == 1) { // star
    shapeT(STX, STY, 10, x, y, s * 1.1f, rot, RGBC(255, 214, 64), true, COL_DARK, 3.0f);
  } else if (type == 2) { // gem
    float gx[5] = {-1, -0.55f, 0.55f, 1, 0}, gy[5] = {-0.35f, -0.95f, -0.95f, -0.35f, 1.05f};
    shapeT(gx, gy, 5, x, y, s, rot, RGBC(90, 215, 255), true, COL_DARK, 3.0f);
    uint32_t fc = RGBC(215, 246, 255);
    capsule(TXF(-1, -0.35f), TYF(-1, -0.35f), TXF(1, -0.35f), TYF(1, -0.35f), 1.8f, fc);
    capsule(TXF(-0.25f, -0.35f), TYF(-0.25f, -0.35f), TXF(0, 1.05f), TYF(0, 1.05f), 1.8f, fc);
    capsule(TXF(0.25f, -0.35f), TYF(0.25f, -0.35f), TXF(0, 1.05f), TYF(0, 1.05f), 1.8f, fc);
  } else {                // pizza slice
    float px[3] = {TXF(0, 1.15f), TXF(-1, -0.85f), TXF(1, -0.85f)}, py[3] = {TYF(0, 1.15f), TYF(-1, -0.85f), TYF(1, -0.85f)};
    fillPolyAA(px, py, 3, RGBC(255, 200, 70)); polyline(px, py, 3, true, 3.0f, COL_DARK);
    capsule(TXF(-0.95f, -0.85f), TYF(-0.95f, -0.85f), TXF(0.95f, -0.85f), TYF(0.95f, -0.85f), s * 0.42f, RGBC(214, 140, 60));
    polyline(px, py, 3, true, 3.0f, COL_DARK);
    circ(TXF(-0.25f, -0.25f), TYF(-0.25f, -0.25f), s * 0.21f, RGBC(220, 60, 60));
    circ(TXF(0.3f, 0.05f), TYF(0.3f, 0.05f), s * 0.21f, RGBC(220, 60, 60));
    circ(TXF(0, 0.55f), TYF(0, 0.55f), s * 0.18f, RGBC(220, 60, 60));
  }
  #undef TXF
  #undef TYF
}

static void loopPoly(float cx, float cy, float rx, float ry, float rot, uint32_t col) {
  float px[16], py[16], c = cosf(rot), s = sinf(rot);
  for (int i = 0; i < 16; i++) { float a = 2 * PI * i / 16, x = cosf(a) * rx, y = sinf(a) * ry; px[i] = cx + x * c - y * s; py[i] = cy + x * s + y * c; }
  fillPolyAA(px, py, 16, col); polyline(px, py, 16, true, 2.6f, COL_DARK);
}

static void giftPos(float t, float &gx, float &gy) {
  gy = 146;
  if (t < 0.9f) { float u = t / 0.9f; gx = lerpf(360, 262, easeOutCubic(u)); gy = 146 - fabsf(sinf(u * PI * 3)) * 20 * (1 - u); }
  else gx = 262;
  if (t > 8.7f) { float u = sat((t - 8.7f) / 1.2f); gx = lerpf(262, 390, u * u); }
}

static void drawGift(float t) {
  float gx, gy; giftPos(t, gx, gy); if (gx > 380) return;
  float wig = 0; if (t > 1.3f && t < 3.4f) wig = sinf(t * 20) * ((t < 2.6f) ? 0.05f : 0.13f);
  float tl = t - 3.4f;
  ellipseAA(gx, gy + 21, 30, 5, RGBC(60, 20, 20), 40, 0, 0);
  if (tl >= 0) {   // item rising out of the box
    float iu = sat((tl - 0.15f) / 0.7f);
    if (iu > 0) {
      float sc = easeOutBack(iu), iy = lerpf(gy - 6, gy - 52, sc) + (iu >= 1 ? sinf(t * 3) * 4 : 0);
      for (int i = 0; i < 8; i++) {
        float a = t * 1.2f + i * PI / 4, a2 = a + 0.16f, R = 36 * sc;
        float px[3] = {gx, gx + cosf(a) * R, gx + cosf(a2) * R}, py[3] = {iy, iy + sinf(a) * R, iy + sinf(a2) * R};
        fillPoly(px, py, 3, RGBC(255, 240, 150), 70);
      }
      drawItem(giftItem, gx, iy, 20 * sc, sinf(t * 2) * 0.15f);
    }
  }
  rrect(gx, gy, 54, 38, 6, wig, giftCol, 255, COL_DARK, 3.4f);
  rrect(gx, gy, 11, 38, 2, wig, ribCol, 255, COL_DARK, 2.6f);
  float lcx = gx + 26 * sinf(wig), lcy = gy - 26 * cosf(wig), ang = wig;
  if (tl >= 0) { lcx += 34 * tl; lcy += -160 * tl + 330 * tl * tl; ang = wig + tl * 7; }
  if (lcy < 220) {
    float c = cosf(ang), s = sinf(ang);
    rrect(lcx, lcy, 62, 14, 4, ang, giftCol, 255, COL_DARK, 3.4f);
    rrect(lcx, lcy, 11, 14, 1, ang, ribCol, 255, COL_DARK, 2.4f);
    float bx1 = lcx + (-9) * c - (-9) * s, by1 = lcy + (-9) * s + (-9) * c;
    float bx2 = lcx + (9) * c - (-9) * s, by2 = lcy + (9) * s + (-9) * c;
    loopPoly(bx1, by1, 9, 5.5f, ang - 0.5f, ribCol);
    loopPoly(bx2, by2, 9, 5.5f, ang + 0.5f, ribCol);
    circ(lcx - (-8) * s, lcy + (-8) * c, 4.2f, COL_DARK); circ(lcx - (-8) * s, lcy + (-8) * c, 2.8f, ribCol);
  }
}

// ---- thought cloud + lightbulb ----
static void drawThink(float t) {
  if (t < 3.5f) {
    float u = easeOutBack(t / 0.5f), k = (t > 3.2f) ? 1.0f - smooth01((t - 3.2f) / 0.3f) : 1.0f, s = u * k;
    if (s < 0.02f) return;
    float cxs[5] = {252, 268, 288, 296, 274}, cys[5] = {48, 36, 40, 54, 56}, rs[5] = {15, 17, 15, 12, 15};
    float ox = 275, oy = 45;
    for (int i = 0; i < 5; i++) circ(ox + (cxs[i] - ox) * s, oy + (cys[i] - oy) * s, (rs[i] + 3) * s, COL_DARK);
    circ(ox + (233 - ox) * s, oy + (82 - oy) * s, 7 * s, COL_DARK); circ(ox + (242 - ox) * s, oy + (68 - oy) * s, 9 * s, COL_DARK);
    for (int i = 0; i < 5; i++) circ(ox + (cxs[i] - ox) * s, oy + (cys[i] - oy) * s, rs[i] * s, COL_WHITE);
    circ(ox + (233 - ox) * s, oy + (82 - oy) * s, 4 * s, COL_WHITE); circ(ox + (242 - ox) * s, oy + (68 - oy) * s, 6 * s, COL_WHITE);
    for (int i = 0; i < 3; i++) circ(258 + 15 * i, 46, 3.5f * (0.5f + 0.5f * sinf(t * 6 - i * 1.0f)) * s + 1.0f * s, COL_DARK);
  } else {
    float tl = t - 3.4f, sc = easeOutBack(tl / 0.4f), cx = 272, cy = 116;
    if (sc < 0.02f) return;
    if (tl > 0.5f || sinf(tl * 40) > 0) {
      for (int i = 0; i < 8; i++) {
        float a = i * PI / 4 + PI / 8;
        capsule(cx + cosf(a) * 25 * sc, cy - 4 + sinf(a) * 25 * sc, cx + cosf(a) * 34 * sc, cy - 4 + sinf(a) * 34 * sc, 3.2f, RGBC(255, 205, 50));
      }
    }
    rrect(cx, cy + 16 * sc, 14 * sc, 8 * sc, 2, 0, RGBC(190, 190, 205), 255, COL_DARK, 2.4f);
    rrect(cx, cy + 23 * sc, 9 * sc, 5 * sc, 2, 0, RGBC(150, 150, 165), 255, COL_DARK, 2.2f);
    ellipseAA(cx, cy - 4, 16 * sc, 17 * sc, RGBC(255, 228, 96), 255, COL_DARK, 3.0f);
    capsule(cx - 8 * sc, cy - 10 * sc, cx - 5 * sc, cy - 15 * sc, 2.6f, COL_WHITE, 220);
    float fx[3] = {cx - 4 * sc, cx, cx + 4 * sc}, fy[3] = {cy + 8 * sc, cy - 2 * sc, cy + 8 * sc};
    polyline(fx, fy, 3, false, 1.8f, RGBC(210, 120, 40));
  }
}

// ============================ EMOTION DIRECTOR ===============================
enum { E_HAPPY, E_SAD, E_EXCITED, E_ANGRY, E_SLEEPY, E_LOVE, E_SURPRISED, E_DIZZY,
       E_SILLY, E_COOL, E_LAUGH, E_GIFT, E_THINK, E_SHY, E_COUNT };

// Add / edit phrases here (keep them under ~50 characters, plain ASCII)
static const char* const PH_HAPPY[]     = {"Today is a very good day!", "I'm 87% sure I'm happy.", "You look nice. Probably.", "Fun fact: I live on your desk."};
static const char* const PH_SAD[]       = {"Nobody pets the desk pet...", "My battery is at 3%. Emotionally.", "I dropped my imaginary ice cream.", "Please don't leave me here..."};
static const char* const PH_EXCITED[]   = {"OH BOY OH BOY OH BOY!", "SOMETHING AMAZING IS HAPPENING!", "I CAN'T FEEL MY PIXELS!", "WE'RE GONNA DO A THING!"};
static const char* const PH_ANGRY[]     = {"WHO TOUCHED MY DESK?!", "I will bite your ankle.", "Don't. Look. At. Me.", "I'm filing a complaint with HR."};
static const char* const PH_SLEEPY[]    = {"...five more minutes...", "zzz... pizza... zzz", "no... not the stapler..."};
static const char* const PH_LOVE[]      = {"I love you. And snacks.", "Be my desk buddy?", "You're my favorite human. Today."};
static const char* const PH_SURPRISED[] = {"WAIT. WHAT?!", "Did the desk just move?!", "Where did that come from?!"};
static const char* const PH_DIZZY[]     = {"The room is spinning...", "I see four of you. Rude.", "Ow. My pixels..."};
static const char* const PH_SILLY[]     = {"Blehhh!", "I licked the screen. It's dusty.", "Look! I'm a lizard now!"};
static const char* const PH_COOL[]      = {"Deal with it.", "Too cool for this desk.", "Sunglasses indoors. Legendary."};
static const char* const PH_LAUGH[]     = {"HA HA HA! Good one!", "I just remembered something dumb.", "Stop it, you're making me leak!"};
static const char* const PH_SHY[]       = {"Oh stop it, you.", "Don't look. I'm having a moment.", "I'm not blushing. You're blushing."};
static const char* const GIFT_LINES[]   = {"It's my heart. Handle with care.", "I caught a star. Don't tell NASA.", "A shiny rock! Very fancy. Very rare.", "Pizza! ...I may have taken a bite."};

struct PhraseSet { const char* const* p; int n; };
#define PS(a) {a, (int)(sizeof(a) / sizeof(a[0]))}
static const PhraseSet PH[E_COUNT] = {PS(PH_HAPPY), PS(PH_SAD), PS(PH_EXCITED), PS(PH_ANGRY), PS(PH_SLEEPY), PS(PH_LOVE),
  PS(PH_SURPRISED), PS(PH_DIZZY), PS(PH_SILLY), PS(PH_COOL), PS(PH_LAUGH), {nullptr, 0}, {nullptr, 0}, PS(PH_SHY)};

static bool inEmo = false; static int emo = 0, lastEmo = -1;
static float stateT = 0, stateDur = FIRST_IDLE_S;
static float tmr[8]; static bool fl[8];
static bool bubPending = false; static float bubAt = 0; static const char* bubPhrase = nullptr;
static int bag[E_COUNT]; static int bagPos = E_COUNT; static int zc = 0;

#if USE_RGB_LED
// ------------------------------- RGB LED SHOW -------------------------------
static void ledRGB(float r, float g, float b) {
  float k = LED_BRIGHTNESS * 255.0f;
  neopixelWrite(RGB_LED_PIN, (uint8_t)(sat(r) * k), (uint8_t)(sat(g) * k), (uint8_t)(sat(b) * k));
}
static void ledHSV(float h, float sv, float v) {      // h in turns (wraps), sv = saturation, v = value
  h = h - floorf(h); float i = floorf(h * 6.0f), f = h * 6.0f - i;
  float p = v * (1 - sv), q = v * (1 - f * sv), t = v * (1 - (1 - f) * sv), r, g, b;
  switch ((int)i % 6) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
                        case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; break; }
  ledRGB(r, g, b);
}
static float breathe(float t, float hz) { return 0.5f - 0.5f * cosf(t * hz * 6.2832f); }

static void ledUpdate() {
  static uint32_t last = 0; uint32_t ms = millis(); if (ms - last < 20) return; last = ms;
  float t = stateT, T = gA;
  if (!inEmo) {                                  // plain face: slow rainbow drift, gentle breathing
    ledHSV(T * 0.04f, 0.85f, 0.18f + 0.22f * breathe(T, 0.25f)); return;
  }
  switch (emo) {
    case E_HAPPY:     ledHSV(0.12f + 0.03f * sinf(T * 3), 0.9f, 0.5f + 0.5f * breathe(T, 1.2f)); break;           // sunny yellow-orange
    case E_SAD:       ledHSV(0.62f, 0.9f, 0.08f + 0.35f * breathe(T, 0.3f)); break;                               // slow deep-blue sigh
    case E_EXCITED:   ledHSV(T * 1.6f, 1.0f, 1.0f); break;                                                         // fast rainbow
    case E_ANGRY: {   float f = 0.45f + 0.55f * powf(breathe(T, 2.2f), 2.0f); if (random(0, 100) < 12) f *= 0.4f;  // flickering red
                      ledHSV(0.0f + 0.02f * sinf(T * 9), 1.0f, f); } break;
    case E_SLEEPY:    ledHSV(0.75f, 0.8f, 0.03f + 0.14f * breathe(T, 0.18f)); break;                              // dim purple
    case E_LOVE: {    float b = powf(fmaxf(0.0f, sinf(T * 7)), 6.0f); ledHSV(0.93f, 0.85f, 0.25f + 0.75f * b); } break;  // heartbeat pink
    case E_SURPRISED: if (t < 0.12f) ledRGB(1, 1, 1); else ledHSV(0.55f, 0.6f, 0.9f * expf(-(t - 0.12f) * 1.6f)); break;  // white flash
    case E_DIZZY:     ledHSV(T * 2.2f, 1.0f, 0.5f + 0.5f * sinf(T * 9)); break;                                   // spinning, wobbling
    case E_SILLY: {   static float hue = 0, held = 0; held += 0.02f; if (held > 0.18f) { held = 0; hue = frand(0, 1); } ledHSV(hue, 1.0f, 1.0f); } break; // random pops
    case E_COOL:      ledHSV(0.52f + 0.04f * sinf(T * 1.5f), 1.0f, 0.55f + 0.25f * breathe(T, 0.6f)); break;      // cyan
    case E_LAUGH:     ledHSV(floorf(T * 7.0f) * 0.19f, 1.0f, 0.65f + 0.35f * sinf(T * 24)); break;                 // bouncy colour hops
    case E_SHY:       ledHSV(0.95f, 0.5f, 0.15f + 0.45f * breathe(T, 0.5f)); break;                               // soft blush pink
    case E_THINK:     if (t < 3.4f) ledHSV(0.11f, 1.0f, 0.12f + 0.25f * breathe(T, 0.8f));                         // amber thinking pulse
                      else ledHSV(0.15f, 0.8f, (t < 3.8f ? 1.0f : 0.7f + 0.3f * sinf(T * 6))); break;              // lightbulb flash!
    case E_GIFT:      if (t < 3.4f) ledHSV(0.9f + 0.1f * sinf(T * 8), 1.0f, 0.3f + 0.4f * breathe(T, 3.0f));        // excited shimmer
                      else ledHSV(T * 1.4f, 1.0f, 1.0f); break;                                                    // reveal: rainbow burst
  }
}
#endif

static bool tick(int i, float period, float dt) { tmr[i] += dt; if (tmr[i] >= period) { tmr[i] -= period; return true; } return false; }
static void blinkNow() { if (blinkT < 0) { blinkT = 0; dbl = false; } }

static int pickEmotion() {
  if (bagPos >= E_COUNT) {
    for (int i = 0; i < E_COUNT; i++) bag[i] = i;
    for (int i = E_COUNT - 1; i > 0; i--) { int j = irand(0, i); int t = bag[i]; bag[i] = bag[j]; bag[j] = t; }
    if (bag[0] == lastEmo) { int t = bag[0]; bag[0] = bag[1]; bag[1] = t; }
    bagPos = 0;
  }
  return bag[bagPos++];
}

// helper macros / setters for poses
#define LIDS(v)  { TG(P_LIDL) = (v); TG(P_LIDR) = (v); }
#define TILTS(v) { TG(P_TILTL) = (v); TG(P_TILTR) = (v); }
// mood tints are written for peach (255,176,158) and shifted to whatever base colour you chose
#define SKIN(r, g, b) { TG(P_SKR) = clampf(SKIN_R + ((r) - 255), 0, 255); TG(P_SKG) = clampf(SKIN_G + ((g) - 176), 0, 255); TG(P_SKB) = clampf(SKIN_B + ((b) - 158), 0, 255); }
static void mouth(float my, float hw, float ml, float mr, float up, float lo, float cw) {
  TG(P_MY) = my; TG(P_MHW) = hw; TG(P_ML) = ml; TG(P_MR) = mr; TG(P_MUP) = up; TG(P_MLO) = lo; TG(P_MCW) = cw;
}
static void sparkSpot() {
  bool left = random(0, 2);
  spawn(PT_SPARK, SX(left ? frand(6, 50) : frand(270, 314)), SY(frand(10, 150)), 0, -8, frand(0.7f, 1.1f), frand(5, 9), RGBC(255, 236, 140));
}

static void startEmotion(int e) {
  emo = e; lastEmo = e; inEmo = true; stateT = 0;
  for (int i = 0; i < 8; i++) { tmr[i] = 0; fl[i] = false; }
  stateDur = frand(EMO_MIN_S, EMO_MAX_S);
  if (e == E_GIFT) stateDur = 10.0f;
  if (e == E_THINK) stateDur = 8.5f;
  if (e == E_SLEEPY) stateDur = 9.0f;
  if (e == E_SURPRISED && stateDur > 7.5f) stateDur = 7.5f;
  bubPending = false; hush();
  if (PH[e].n > 0 && stateDur >= 4.8f && random(0, 100) < 75) {
    bubAt = frand(1.0f, 1.8f);
    if (stateDur - 0.7f - bubAt >= 3.3f) { bubPending = true; bubPhrase = PH[e].p[irand(0, PH[e].n - 1)]; }
  }
  if (e == E_GIFT) {
    giftItem = irand(0, 3);
    static const uint32_t cols[4] = {RGBC(255, 72, 96), RGBC(80, 170, 255), RGBC(110, 210, 120), RGBC(255, 190, 60)};
    giftCol = cols[irand(0, 3)]; ribCol = (giftCol == RGBC(255, 190, 60)) ? RGBC(255, 255, 255) : RGBC(255, 236, 170);
  }
  blinkNow();
}

static void poseIdle() {
  if (gNow >= nextVar) { idleLid = frand(0.14f, 0.30f); idleSmile = frand(-1.0f, 5.0f); idleMR = frand(-6.0f, -1.0f); nextVar = gNow + frand(2.5f, 6.0f); }
  LIDS(idleLid); TG(P_MUP) = TG(P_MLO) = 8.0f + idleSmile; TG(P_MR) = idleMR;
  dS += sinf(gA * 1.9f) * 0.006f; dY += sinf(gA * 1.9f + 0.6f) * 1.3f;
}

static void poseEmotion(int e, float t, float dt) {
  switch (e) {
    case E_HAPPY:
      TG(P_LOW) = 1.05f; LIDS(0); TG(P_ERY) = 40; mouth(126, 66, -6, -8, 3, 30, 1.18f);
      TG(P_MTONG) = 0.7f; TG(P_MTEETH) = 1; TG(P_BLUSH) = 1.0f; dY += sinf(t * 6) * 2.2f;
      if (tick(0, 0.5f, dt)) sparkSpot();
      break;
    case E_SAD:
      LIDS(0.38f); TILTS(-0.40f); TG(P_ERY) = 42; TG(P_PUX) = 0; TG(P_PUY) = 0.65f; TG(P_PUR) = 9; TG(P_SHINE) = 0.7f;
      TG(P_BON) = 1; TG(P_BY) = 8; TG(P_BTILT) = -0.38f; TG(P_BARCH) = 0;
      mouth(148, 34, 0, 0, -12, -12, 1.0f); TG(P_MWAVE) = 1.5f; SKIN(236, 172, 170); TG(P_BLUSH) = 0;
      TG(P_FS) = 0.97f; dY += 3;
      if (tick(0, 1.3f, dt)) spawn(PT_TEAR, SX(98 + frand(-10, 10)), SY(100), 0, 25, 1.6f, 6, RGBC(210, 240, 255), 170);
      break;
    case E_EXCITED:
      TG(P_ERX) = 44; TG(P_ERY) = 48; TG(P_EY) = 72; LIDS(0); TG(P_PUR) = 16; TG(P_SHINE) = 1;
      TG(P_BON) = 1; TG(P_BY) = 8; TG(P_BARCH) = 5; mouth(124, 62, -4, -4, 4, 42, 1.2f);
      TG(P_MTONG) = 0.85f; TG(P_MTEETH) = 1; TG(P_BLUSH) = 0.9f;
      dY += -fabsf(sinf(t * 8.5f)) * 11; dS += 0.02f * sinf(t * 17);
      if (tick(0, 0.4f, dt)) sparkSpot();
      if (tick(1, 1.6f, dt)) for (int i = 0; i < 14; i++)
        spawn(PT_CONF, frand(20, 300), -5, frand(-40, 40), frand(30, 80), 2.5f, 6, CONF_COLS[irand(0, 5)], 60);
      break;
    case E_ANGRY:
      LIDS(0.38f); TILTS(0.45f); TG(P_ERX) = 40; TG(P_ERY) = 40; TG(P_PUR) = 5; TG(P_PUX) = 0; TG(P_PUY) = 0.2f;
      TG(P_BON) = 1; TG(P_BY) = 5; TG(P_BTILT) = 0.5f; TG(P_BARCH) = 0;
      mouth(148, 44, 0, 0, -9, -9, 1.0f); TG(P_MWAVE) = 0.6f; SKIN(255, 118, 98); TG(P_BLUSH) = 0;
      if (t > 0.3f) dX += sinf(t * 55) * 1.8f;
      if (tick(0, 0.35f, dt)) {
        spawn(PT_STEAM, SX(40), SY(60), 0, -45, 1.1f, 14, RGBC(255, 245, 240));
        spawn(PT_STEAM, SX(280), SY(60), 0, -45, 1.1f, 14, RGBC(255, 245, 240));
      }
      break;
    case E_SLEEPY: {
      float wakeAt = stateDur - 1.1f;
      if (t < 0.9f) { LIDS(0.5f); TG(P_PUY) = 0.6f; }
      else if (t < 2.8f) { TG(P_CLOSE) = 0.9f; LIDS(0.3f); mouth(132, 22, 0, 0, -20, 26, 1.25f); }
      else if (t < wakeAt) {
        TG(P_CLOSE) = 1; mouth(140, 14, 0, 0, -3, 5 + sinf(t * 1.5f) * 3, 1.1f); SKIN(244, 172, 152);
        dY += sinf(t * 1.4f) * 3;
        if (tick(0, 1.1f, dt)) {
          static const float zs[3] = {0.6f, 0.85f, 1.1f}; zc++;
          spawn(PT_TEXT, SX(215), SY(34), 14, -18, 2.6f, zs[zc % 3], RGBC(90, 110, 200), 0, (zc % 2) ? 'z' : 'Z');
        }
      } else { LIDS(0.45f); }
      noseB = (t > 3.2f && t < wakeAt - 0.2f) ? 0.45f + 0.55f * (0.5f + 0.5f * sinf(t * 1.6f)) : 0;
      if (t > wakeAt - 0.2f && !fl[0]) { fl[0] = true; for (int i = 0; i < 5; i++) spawn(PT_SPARK, SX(172) + frand(-14, 14), SY(108) + frand(-10, 10), frand(-30, 30), frand(-30, 0), 0.6f, 5, RGBC(190, 225, 255)); blinkNow(); }
    } break;
    case E_LOVE: {
      float pulse = powf(fmaxf(0.0f, sinf(t * 7)), 6.0f);
      TG(P_HEART) = 1.0f + 0.14f * pulse; TG(P_ERX) = 44; TG(P_ERY) = 46; LIDS(0);
      mouth(134, 44, -2, -2, 6, 20, 1.1f); TG(P_BLUSH) = 1.2f; SKIN(255, 168, 168); dX += sinf(t * 2.2f) * 5;
      if (tick(0, 0.3f, dt)) spawn(PT_HEART, SX(random(0, 2) ? frand(10, 60) : frand(260, 310)), SY(frand(60, 140)), 0, -frand(30, 50), 1.8f, frand(6, 11), RGBC(255, 80, 120));
    } break;
    case E_SURPRISED:
      TG(P_ERX) = 47; TG(P_ERY) = 50; TG(P_EY) = 76; LIDS(0); TG(P_PUR) = 4.5f; TG(P_BON) = 1; TG(P_BY) = 9; TG(P_BARCH) = 6;
      mouth(142, 15, 0, 0, -16, 17, 1.35f); SKIN(255, 192, 176); TG(P_FS) = (t < 0.2f) ? 1.12f : 1.0f;
      if (t > 0.1f && !fl[0]) { fl[0] = true; spawn(PT_TEXT, SX(160), SY(12), 0, -4, 1.5f, 1.5f, RGBC(230, 50, 60), 0, '!'); }
      if (t > 1.2f && !fl[1]) { fl[1] = true; spawn(PT_TEAR, SX(250), SY(40), 0, 30, 1.4f, 6, RGBC(210, 240, 255), 100); }
      break;
    case E_DIZZY:
      TG(P_SPIRAL) = 1; LIDS(0); mouth(140, 40, 0, 0, 2, 2, 1.0f); TG(P_MWAVE) = 4; SKIN(232, 190, 150);
      dX += sinf(t * 2.6f) * 16; dY += sinf(t * 5.2f) * 3;
      break;
    case E_SILLY:
      TG(P_ERX) = 38; TG(P_ERY) = 42; TG(P_ERS) = 1.3f + 0.08f * sinf(t * 7); TG(P_CROSS) = 0.9f; TG(P_PUR) = 10; TG(P_PUX) = 0; TG(P_PUY) = 0.1f;
      TG(P_LIDL) = 0.3f; TG(P_LIDR) = 0; mouth(132, 50, 2, -6, 2, 12, 1.1f); TG(P_MTOUT) = 1; TG(P_BLUSH) = 0.8f;
      TG(P_MX) = sinf(t * 9) * 4;
      break;
    case E_COOL:
      TG(P_SHADES) = (t > 0.5f) ? 1.0f : 0.0f; LIDS(0.1f); mouth(138, 52, 4, -10, 5, 5, 1.0f); TG(P_MX) = 4; TG(P_BLUSH) = 0;
      dY += sinf(t * 3) * 1.5f;
      if (t > 1.2f && tick(0, 2.0f, dt)) spawn(PT_SPARK, SX(76), SY(42), 0, 0, 0.7f, 9, COL_WHITE);
      break;
    case E_LAUGH:
      TG(P_LOW) = 1.05f; LIDS(0); mouth(120, 70, -8, -8, -2, 46, 1.15f); TG(P_MTONG) = 0.6f; TG(P_MTEETH) = 1; TG(P_BLUSH) = 1;
      dY += sinf(t * 24) * 3.2f; dX += sinf(t * 12) * 2; dS += sinf(t * 6) * 0.02f;
      if (tick(0, 0.12f, dt)) { bool l = random(0, 2); spawn(PT_TEAR, SX(160 + (l ? -92 : 92)), SY(80), (l ? -1 : 1) * frand(60, 120), -frand(10, 40), 1.1f, 5, RGBC(210, 240, 255), 220); }
      break;
    case E_SHY:
      LIDS(0.3f); TILTS(-0.15f); TG(P_PUX) = -0.7f; TG(P_PUY) = 0.6f; TG(P_PUR) = 8;
      mouth(140, 26, -2, -2, 4, 4, 1.0f); TG(P_MWAVE) = 0.8f; TG(P_BLUSH) = 1.6f; SKIN(255, 168, 160);
      dX += sinf(t * 1.2f) * 3; TG(P_FS) = 0.98f;
      if (t > 1.0f && !fl[0]) { fl[0] = true; spawn(PT_TEAR, SX(230), SY(34), 0, 20, 1.5f, 6, RGBC(210, 240, 255), 90); }
      if (tick(0, 0.9f, dt)) sparkSpot();
      break;
    case E_THINK:
      if (t < 3.4f) {
        TG(P_FS) = 0.85f; TG(P_FCX) = 138; TG(P_FCY) = 96; TG(P_PUX) = 0.8f; TG(P_PUY) = -0.9f; LIDS(0.12f);
        TG(P_BON) = 1; TG(P_BY) = 9; TG(P_BTILT) = 0.12f; TG(P_BASYM) = 9; TG(P_BARCH) = 3;
        mouth(142, 20, 3, -2, 0, 0, 1.0f); TG(P_MX) = 24;
      } else {
        TG(P_FS) = 0.58f; TG(P_FCX) = 112; TG(P_FCY) = 118;
        TG(P_ERX) = 44; TG(P_ERY) = 48; LIDS(0); TG(P_PUR) = 8; TG(P_PUX) = 0.5f; TG(P_PUY) = -0.6f;
        TG(P_BON) = 1; TG(P_BY) = 16; mouth(128, 52, 0, 0, 4, 24, 1.15f); TG(P_BLUSH) = 0.5f; TG(P_MTEETH) = 1;
        if (!fl[0]) { fl[0] = true; blinkNow(); for (int i = 0; i < 4; i++) spawn(PT_SPARK, 272 + frand(-30, 30), 116 + frand(-30, 20), 0, -10, 0.8f, 7, RGBC(255, 236, 140)); }
        if (t >= 4.0f && !fl[1]) { fl[1] = true; say("I had a great idea. It's gone now."); }
      }
      break;
    case E_GIFT:
      if (t > 0.35f) { TG(P_FS) = 0.58f; TG(P_FCX) = 98; TG(P_FCY) = 118; }
      if (t < 3.4f) {
        TG(P_ERX) = 42; TG(P_ERY) = 48; LIDS(0); TG(P_PUR) = 11; TG(P_SHINE) = 0.8f; TG(P_PUX) = 0.95f; TG(P_PUY) = 0.45f;
        TG(P_BON) = 1; TG(P_BY) = 14; TG(P_BARCH) = 6; mouth(130, 50, 0, 0, 4, 22, 1.15f); TG(P_BLUSH) = 0.7f;
        if (t > 2.4f) mouth(134, 18, 0, 0, -8, 10, 1.2f);
        if (t >= 1.0f && !fl[0]) { fl[0] = true; say("I got you a present!"); }
        if (t >= 3.0f && !fl[1]) { fl[1] = true; hush(); }
      } else {
        TG(P_PUX) = 0.5f; TG(P_PUY) = -0.2f;
        if (t < 5.5f) { TG(P_LOW) = 1.05f; LIDS(0); } else { TG(P_HEART) = 1.0f + 0.1f * powf(fmaxf(0.0f, sinf(t * 7)), 6.0f); TG(P_ERX) = 44; TG(P_ERY) = 46; LIDS(0); }
        mouth(126, 62, -6, -8, 3, 30, 1.18f); TG(P_MTONG) = 0.6f; TG(P_MTEETH) = 1; TG(P_BLUSH) = 1;
        dY += sinf(t * 6) * 2;
        if (!fl[2]) {
          fl[2] = true; float gx, gy; giftPos(t, gx, gy);
          for (int i = 0; i < 36; i++) spawn(PT_CONF, gx, gy - 30, frand(-130, 130), -frand(80, 200), 2.2f, 6, CONF_COLS[irand(0, 5)], 260);
          for (int i = 0; i < 5; i++) spawn(PT_SPARK, gx + frand(-30, 30), gy - 40 + frand(-20, 10), 0, -10, 0.9f, 8, RGBC(255, 236, 140));
        }
        if (t >= 4.0f && !fl[3]) { fl[3] = true; say(GIFT_LINES[giftItem]); }
        if (t > 5.5f && tick(0, 0.4f, dt)) spawn(PT_HEART, SX(frand(10, 150)), SY(frand(50, 120)), 0, -frand(25, 45), 1.6f, frand(5, 9), RGBC(255, 80, 120));
      }
      break;
  }
}

// ------------------------------ UPDATE / RENDER -----------------------------
static void updateBlink(float dt) {
  if (blinkT < 0) { if (gNow >= nextBlink) { blinkT = 0; dbl = (random(0, 100) < 18); } blinkAmt = 0; return; }
  blinkT += dt; float t = blinkT, a;
  if (t < 0.075f) a = t / 0.075f;
  else if (t < 0.115f) a = 1;
  else if (t < 0.26f) a = 1 - (t - 0.115f) / 0.145f;
  else { blinkAmt = 0; blinkT = -1; nextBlink = gNow + (dbl ? 0.10 : frand(2.0f, 5.0f)); dbl = false; return; }
  blinkAmt = smooth01(a);
}
static void updateGaze() {
  if (gNow < nextGaze) return;
  int r = random(0, 100);
  if (r < 22) { gazeX = 0; gazeY = 0; }
  else if (r < 30) { gazeX = frand(-1, 1); gazeY = -0.8f; }
  else { gazeX = frand(-1, 1); gazeY = frand(-0.55f, 0.55f); }
  nextGaze = gNow + frand(0.6f, 2.6f);
}

static void update(float dt) {
  stateT += dt;
  if (!inEmo) { if (stateT >= stateDur) startEmotion(pickEmotion()); }
  else if (stateT >= stateDur) {
    inEmo = false; stateT = 0; stateDur = frand(IDLE_MIN_S, IDLE_MAX_S); hush(); bubPending = false; blinkNow();
  }
  updateBlink(dt); updateGaze();
  memcpy(tgt, DEF, sizeof(tgt)); dX = dY = dS = 0; noseB = 0;
  TG(P_PUX) = gazeX; TG(P_PUY) = gazeY;
  if (inEmo) poseEmotion(emo, stateT, dt); else poseIdle();

  if (inEmo && bubPending && stateT >= bubAt) { bubPending = false; say(bubPhrase); }
  if (inEmo && bubOn && stateT >= stateDur - 0.7f) hush();
  if (bubTyping()) { float tk = 0.5f + 0.5f * sinf(gA * 17); TG(P_MLO) += tk * 7; TG(P_MUP) -= tk * 1.5f; }
  bool custom = inEmo && (emo == E_GIFT || emo == E_THINK);
  if (bubOn && !custom) { TG(P_FS) = 0.58f; TG(P_FCX) = 160; TG(P_FCY) = 118; }

  stepSprings(dt);
  int n = 2; float h = dt / n, k = 300, c = 2 * 0.5f * sqrtf(k), target = bubOn ? 1.0f : 0.0f;
  for (int i = 0; i < n; i++) { bubV += (k * (target - bubS) - c * bubV) * h; bubS += bubV * h; }
  if (bubS < 0) bubS = 0;
  if (!bubOn && bubS < 0.01f && fabsf(bubV) < 0.2f) { bubS = 0; bubV = 0; }
  updateParticles(dt);
}

static void drawProps() {
  if (!inEmo) return;
  float t = stateT;
  switch (emo) {
    case E_ANGRY:  drawAnger(t); break;
    case E_DIZZY:  drawOrbit(t); break;
    case E_SLEEPY: drawNoseBubble(); break;
    case E_GIFT:   drawGift(t); break;
    case E_THINK:  drawThink(t); break;
    default: break;
  }
}

static void render() {
  gS = fmaxf(0.2f, CUR(P_FS) * (1.0f + dS)); gCX = CUR(P_FCX) + dX; gCY = CUR(P_FCY) + dY;
  drawFace(); drawProps(); drawParticles(); drawBubble();
}

// ---------------------------------- ARDUINO ---------------------------------
static uint32_t lastMs = 0;

void setup() {
  Serial.begin(115200);
  tft.init(); tft.setRotation(SCREEN_ROTATION); tft.setBrightness(BACKLIGHT_LEVEL); tft.fillScreen(0x0000);
  SCRW = tft.width(); SCRH = tft.height();
  fb.setColorDepth(16); fb.setPsram(false);
  if (!fb.createSprite(SCRW, SCRH)) {
    fb.setPsram(true);
    if (!fb.createSprite(SCRW, SCRH)) { Serial.println("Out of memory"); while (1) delay(1000); }
  }
  buf = (uint16_t*)fb.getBuffer();
  fb.fillScreen(fb.color565(255, 0, 0));          // detect the sprite's byte order
  swapped = (buf[0] != 0xF800);
  initShapes(); initSprings(); memset(parts, 0, sizeof(parts));
  nextBlink = 2.0; nextGaze = 1.0; stateDur = FIRST_IDLE_S; lastMs = millis();
}

void loop() {
  uint32_t ms = millis(); float dt = (ms - lastMs) * 0.001f; lastMs = ms;
  if (dt > 0.05f) dt = 0.05f; if (dt < 0.001f) dt = 0.001f;
  gNow += dt; gA = (float)fmod(gNow, 1000.0);
  update(dt);
#if USE_RGB_LED
  ledUpdate();
#endif
  render();
  fb.pushSprite(0, 0);
#if SHOW_FPS
  static uint32_t fc = 0, ft = 0; fc++;
  if (ms - ft > 3000) { Serial.printf("fps %.1f\n", fc * 1000.0f / (ms - ft)); fc = 0; ft = ms; }
#endif
}
