// ============================================================
// Clawd-ESP32 桌宠固件（完整 16 状态 + 分层版）
// 目标板：ESP32-S3-Touch-AMOLED-2.16 (Waveshare)
// 功能：AMOLED 屏显示 Clawd on Desk 一模一样的像素螃蟹桌宠，
//       通过 USB 串口接收状态码 + 分层参数切换动画。
//
// 螃蟹本体 100% 复刻自 Clawd on Desk 的 clawd-static-base.svg：
//   视窗 15 x 16 像素网格
//   身体/腿/臂 填充色 #DE886D (珊瑚橙)
//   眼睛 填充色 #000000
//   地面阴影 半透明黑
//
// 状态码协议（两字符：状态码 + 分层参数）：
//   状态码（单字符）：
//     '0' idle       空闲/待机（呼吸 + 眨眼）
//     '1' thinking   思考（气泡）
//     '2' working    工作（分层：1=打字 2=戴耳机 3+=搬砖）
//     '3' juggling   多任务（分层：1=戴耳机 2+=杂耍球）
//     '4' error      报错（X 眼 + ERROR）
//     '5' attention  完成（开心跳 + 星星）
//     '6' notification 通知（气泡）
//     '7' sleeping   睡觉（趴睡 + Zzz）
//     '8' roam       漫游（横向走）
//     '9' yawning    打哈欠
//     'a' dozing     打盹（闭眼）
//     'b' collapsing 趴下（入睡过渡）
//     'c' carrying   搬运（抱箱子）
//     'd' sweeping   扫地（扫把）
//     'e' waking     醒来（伸懒腰）
//     'f' dizzy      晕眩（转圈星星）
//   分层参数（仅 working/juggling 有效，1~3）：
//     状态码后跟一个数字字符 '1'~'9'
//
// 依赖库（版本见微雪文档）：
//   GFX_Library_for_Arduino v1.6.4
//   Mylibrary（含 pin_config.h）
// ============================================================

#include <Arduino.h>
#include "Arduino_GFX_Library.h"
#include "pin_config.h"
#include <Wire.h>
#include <SPIFFS.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Update.h>
#include <ESPmDNS.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <miniz.h>
#include "mirror_usb.h"
static MirrorUsb mirrorUsb;
#include "gifdec_arduino.h"

// ---------- 显示对象 ----------
Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);

Arduino_CO5300 *gfx = new Arduino_CO5300(
    bus, LCD_RESET, 0 /* rotation */, LCD_WIDTH, LCD_HEIGHT, 0, 0, 0, 0);

// 离屏帧缓冲（Canvas）：所有绘制先写入内存缓冲，每帧 flush 一次到实体屏
Arduino_Canvas *canvas = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, gfx);

// ---------- 颜色 ----------
#define C_BLACK     RGB565_BLACK
#define C_WHITE     RGB565_WHITE
#define C_RED       0xF800
#define C_YELLOW    0xFFE0
#define C_GREEN     0x07E0
#define C_GREY      0x8410
#define C_LGREY     0xC618
// Clawd fallback 螃蟹身体色，灰粉色 #D08B71 的 RGB565 近似值
#define C_CRAB      0xD44E
// 地面阴影（半透明黑 → 用深灰近似）
#define C_SHADOW    0x2104
// 附加元素颜色（复刻 SVG 配色，精确 RGB565）
#define C_BLUE_BIT  0x6CBF  // #40C4FF 汗水/数据位
#define C_HP_DARK   0x1AF0  // #1D5C83 耳机深蓝
#define C_HP_MID    0x234E  // #256891 耳机中蓝
#define C_HP_LIGHT  0x2BD3  // #2E7AA8 耳机浅蓝
#define C_BROWN     0x7AA9  // #795548 扫把杆/锤柄
#define C_AMBER     0xFE00  // #FFC107 扫把头
#define C_BRISTLE   0xC9A0  // #C99700 扫把鬃毛纹理
#define C_BOX_BLUE  0x5CFC  // #5C9CE6 箱子/背包
#define C_BOX_DARK  0x3BD8  // #3D7AC7 箱子深
#define C_BOX_DEEP  0x2AF4  // #2D5FA5 箱子最深
#define C_TAG_YEL   0xFEA9  // #FFD54F 标签黄
#define C_NOTE      0xFF33  // #FFE066 音符
#define C_STAR      0xFF33  // #FFE066 星星
#define C_SKY       0x745E  // #88B8E0 晕眩点
#define C_SCR_BG    0x18E5  // #1E1E2E 屏幕背景
#define C_SCR_BAR   0x2967  // #2D2D3D 屏幕标题栏
#define C_SCR_RED   0xFAEA  // #FF5F56 红点
#define C_SCR_YEL   0xFDE5  // #FFBD2E 黄点
#define C_SCR_GRN   0x2647  // #27C93F 绿点
#define C_SCR_CODE  0x4D6A  // #4CAF50 代码绿
#define C_KEY_BG    0x463F  // #455A64 键盘底
#define C_KEY_CAP   0x7C93  // #78909C 键帽
#define C_KEY_HL    0xB5F8  // #B0BEC5 按键高亮
#define C_HELM_A    0xEF73  // #EFA74A 安全帽主橙
#define C_HELM_B    0xB78E  // #B7782E 安全帽深
#define C_HELM_C    0xFAB3  // #FAB253 安全帽浅
#define C_ANVIL_A   0x5370  // #546E7A 铁砧深
#define C_ANVIL_B   0x7C92  // #78909C 铁砧浅
#define C_HOT       0xFE00  // #FFF59D 热金属光（黄色）
#define C_HAMMER    0x9CD3  // #9E9E9E 锤头灰
#define C_ERR_RED   0xF980  // #FF3B30 ERROR 红
#define C_SMOKE_A   0xB5F8  // #B0BEC5 烟雾浅
#define C_SMOKE_B   0xCF5B  // #CFD8DC 烟雾更浅
#define C_DOT_BLUE  0x234E  // #256891 思考点蓝
#define C_FLOW      0xBF5D  // #BFEAFF 气泡边缘流光
#define C_BULB_EDGE 0xFD80  // #FFB000 灯泡描边橙
#define C_BULB_MAIN 0xFE80  // #FFD400 灯泡主体黄
#define C_BULB_DARK 0xE4C0  // #E88900 灯泡暗橙
#define C_BULB_HI   0xFFFF  // #FFFFFF 高光白
#define C_BULB_HI2  0xFFBF  // #FFF8B8 高光奶黄
#define C_FILAMENT  0xCD70  // #C96E00 灯丝橙
#define C_FILAMENT2 0xE500  // #E89500 灯丝亮橙
#define C_BASE_DARK 0x18C3  // #2E2E2E 灯口深
#define C_BASE_GREY 0x9CD3  // #9B9B9B 灯口灰
#define C_BASE_LITE 0xD6BA  // #D7D7D7 灯口浅
#define C_BASE_GREY2 0x630C  // #666666 灯口中灰

// ---------- 渲染几何（全局，绘制函数和渲染函数共用） ----------
int g_scale = 16;
int g_crabW = 15 * 16;   // 240
int g_crabH = 16 * 16;   // 256
int g_crabX = 0;
int g_crabY = 0;

// ---------- 状态枚举 ----------
enum PetState {
  ST_IDLE = 0,
  ST_THINKING,
  ST_WORKING,
  ST_JUGGLING,
  ST_ERROR,
  ST_ATTENTION,
  ST_NOTIFICATION,
  ST_SLEEPING,
  ST_ROAM,
  ST_YAWNING,
  ST_DOZING,
  ST_COLLAPSING,
  ST_CARRYING,
  ST_SWEEPING,
  ST_WAKING,
  ST_DIZZY
};

PetState currentState = ST_IDLE;
uint8_t workTier = 1;   // working 分层：1/2/3+
uint8_t juggleTier = 1; // juggling 分层：1/2+
unsigned long lastFrameMs = 0;
unsigned long stateStartMs = 0;
uint8_t animFrame = 0;

// Bridge-selected visual. The desktop sends the exact SVG basename currently
// visible on the original pet. The ESP32 resolves it to a prerendered GIF.
String selectedVisualFile;
String selectedVisualState;
String selectedVisualSource;
uint8_t selectedMiniMode = 0;
float eyeOffsetX = 0.0f;
float eyeOffsetY = 0.0f;
String serialLine;

// ---------- WLAN / OTA / LAN control ----------
// The standalone firmware keeps its own WLAN credentials in NVS. When no
// credentials are available, it exposes a temporary captive portal so the
// factory desktop is not needed for network setup.
static const uint16_t CLAWD_CONTROL_PORT = 23335;
static const char *WIFI_PREF_NAMESPACE = "clawd-wifi";
static const char *WIFI_PREF_SSID = "ssid";
static const char *WIFI_PREF_PASSWORD = "password";
static const char *WIFI_AP_PASSWORD_PREFIX = "clawd";
static const char *WIFI_OTA_USER = "admin";
static const char *WIFI_OTA_PASSWORD = "clawd-ota";
static const unsigned long WIFI_CONNECT_TIMEOUT_MS = 15000UL;
static const unsigned long WIFI_RETRY_INTERVAL_MS = 30000UL;

WebServer wifiWebServer(80);
DNSServer wifiDnsServer;
Preferences wifiPreferences;
WiFiServer clawdControlServer(CLAWD_CONTROL_PORT);
WiFiClient clawdControlClient;
String wifiSavedSsid;
String wifiSavedPassword;
String wifiApSsid;
String wifiApPassword;
unsigned long wifiConnectStartedMs = 0;
unsigned long wifiLastRetryMs = 0;
bool wifiApActive = false;
bool wifiRoutesReady = false;
bool wifiPortalConfigured = false;
bool wifiRestartPending = false;
unsigned long wifiRestartAtMs = 0;
String wifiControlLine;

struct CrabRect;
struct FallbackDrawRect {
  uint16_t x;
  uint16_t y;
  uint16_t width;
  uint16_t height;
};
struct FallbackSourceRect {
  uint16_t x;
  uint16_t y;
  uint16_t width;
  uint16_t height;
};
enum TouchReadResult : uint8_t {
  TOUCH_READ_ACTIVE,
  TOUCH_READ_RELEASE,
  TOUCH_READ_RETRY
};

struct GifPlayer {
  char path[96] = {0};
  uint8_t *data = nullptr;
  size_t dataSize = 0;
  gd_GIF *gif = nullptr;
  uint16_t width = 0;
  uint16_t height = 0;
  bool ready = false;
  bool fullRedraw = true;
  bool backgroundKeyValid = false;
  uint16_t backgroundKey = C_BLACK;
};
static GifPlayer gifPlayer;
static FallbackDrawRect activeFallbackDrawRect = {0, 0, LCD_WIDTH, LCD_HEIGHT};

// Wire types 1/2 remain compatible with the original sender. Type 3 is a
// sparse delta with a little-endian byte count followed by raw DEFLATE.
static const uint8_t FRAME_MAGIC0 = 0xCA, FRAME_MAGIC1 = 0xFE;
static const uint8_t FRAME_HEADER_BYTES = 24;
static const uint32_t FRAME_MAX_PAYLOAD = LCD_WIDTH * LCD_HEIGHT * 4U;
static const uint32_t FRAME_MAX_DEFLATE = FRAME_MAX_PAYLOAD;
static const unsigned long FRAME_PARSER_TIMEOUT_MS = 1000;
enum FrameInputSource : uint8_t { FRAME_INPUT_NONE, FRAME_INPUT_USB, FRAME_INPUT_WLAN };
enum FrameType : uint8_t { FRAME_FULL = 1, FRAME_DELTA, FRAME_DEFLATE };
static FrameInputSource framePacketSource = FRAME_INPUT_NONE;
static FrameInputSource frameBaseSource = FRAME_INPUT_NONE;
static uint8_t frameHeader[FRAME_HEADER_BYTES];
static uint8_t frameHeaderPos = 0;
static uint8_t framePacketType = 0;
static uint8_t *framePayload = nullptr;
static uint8_t *frameInflated = nullptr;
static uint32_t framePayloadLength = 0, framePayloadRead = 0;
static uint32_t framePacketSeq = 0, framePacketStartUs = 0;
static uint32_t frameReceivedCount = 0;
static uint16_t frameRectX = 0, frameRectY = 0, frameRectW = 0, frameRectH = 0;
static uint16_t *frameRectFlushBuffer = nullptr;
static uint16_t frameDirtyMinX[LCD_HEIGHT], frameDirtyMaxX[LCD_HEIGHT];
static uint16_t frameDirtyGroupCount = 0;
static unsigned long frameParserLastByteMs = 0, lastMirrorFrameMs = 0;
static bool frameMirrorActive = false;
static uint8_t frameWarmupFramesToSkip = 1;
static void flushCanvasFast();
static void flushCanvasRect(uint16_t x, uint16_t y, uint16_t width, uint16_t height);
static void flushFrameDirtySpans();
static void handleProtocolLine(String line);
static void resetAnimationForVisual();
static void serviceUserButton();

// CST9220 touch bridge. The controller reports two 5-byte points at 0xD000
// and acknowledges each read with 0xAB. Touch events are sent over whichever
// control link is currently carrying the desktop mirror.
static const uint8_t CST9220_I2C_ADDRESS = 0x5A;
static const uint16_t CST9220_TOUCH_REGISTER = 0xD000;
static const uint8_t CST9220_TOUCH_ACK = 0xAB;
static const uint8_t CST9220_MAX_POINTS = 2;
static const unsigned long TOUCH_POLL_INTERVAL_MS = 8UL;
static const unsigned long TOUCH_LONG_PRESS_MS = 300UL;
static const int16_t TOUCH_MOVE_THRESHOLD = 4;
static const int16_t TOUCH_HIT_PADDING_X = 30;
static const int16_t TOUCH_HIT_PADDING_Y = 30;

volatile bool touchInterruptPending = false;
bool touchOnline = false;
bool touchContact = false;
bool touchDragActive = false;
int16_t touchDownX = 0, touchDownY = 0;
int16_t touchLastX = 0, touchLastY = 0;
int16_t touchDragDirectionX = 0;
unsigned long touchDownMs = 0;
unsigned long touchLastPollMs = 0;
unsigned long touchLastValidMs = 0;

// QMI8658 orientation sensing. The sensor shares the touch controller I2C
// bus at 0x6B. The canvas remains in the host's logical orientation, while
// the flush layer rotates pixels for the physical panel.
static const uint8_t QMI8658_I2C_ADDRESS = 0x6B;
static const uint8_t QMI8658_REG_WHOAMI = 0x00;
static const uint8_t QMI8658_REG_CTRL1 = 0x02;
static const uint8_t QMI8658_REG_CTRL2 = 0x03;
static const uint8_t QMI8658_REG_CTRL5 = 0x06;
static const uint8_t QMI8658_REG_CTRL7 = 0x08;
static const uint8_t QMI8658_REG_AX_L = 0x35;
static const uint8_t QMI8658_WHOAMI = 0x05;
static const unsigned long ORIENTATION_POLL_INTERVAL_MS = 80UL;
static const unsigned long ORIENTATION_STABLE_MS = 350UL;
static const float ORIENTATION_THRESHOLD_G = 0.75f;

bool qmiOnline = false;
uint8_t displayRotation = 0;
int8_t orientationCandidate = -1;
unsigned long orientationCandidateSinceMs = 0;
unsigned long orientationLastPollMs = 0;

// Key3 / GPIO18 interaction. The key is active-low and intentionally keeps
// BOOT and PWR untouched. Single, double and long presses work both offline
// and through the desktop mirror.
static const unsigned long USER_KEY_DEBOUNCE_MS = 20UL;
static const unsigned long USER_KEY_LONG_PRESS_MS = 700UL;
static const unsigned long USER_KEY_DOUBLE_CLICK_MS = 240UL;
bool userKeyRawPressed = false;
bool userKeyStablePressed = false;
bool userKeyLongActive = false;
bool userKeyClickPending = false;
unsigned long userKeyLastRawChangeMs = 0;
unsigned long userKeyDownMs = 0;
unsigned long userKeyClickReleasedMs = 0;
bool userKeyShortReactionStarted = false;
String localButtonReactionFile;
unsigned long localButtonReactionUntilMs = 0;

static void IRAM_ATTR onTouchInterrupt() {
  touchInterruptPending = true;
}

static bool qmiReadBytes(uint8_t reg, uint8_t *buffer, size_t length) {
  if (!buffer || length == 0) return false;
  Wire.beginTransmission(QMI8658_I2C_ADDRESS);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  const size_t received = Wire.requestFrom((int)QMI8658_I2C_ADDRESS, (int)length, (int)true);
  if (received != length) {
    while (Wire.available()) (void)Wire.read();
    return false;
  }
  for (size_t i = 0; i < length; i++) buffer[i] = Wire.read();
  return true;
}

static bool qmiReadRegister(uint8_t reg, uint8_t *value) {
  return value && qmiReadBytes(reg, value, 1);
}

static bool qmiWriteRegister(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(QMI8658_I2C_ADDRESS);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

static bool beginQmi8658() {
  uint8_t whoami = 0;
  if (!qmiReadRegister(QMI8658_REG_WHOAMI, &whoami) || whoami != QMI8658_WHOAMI) {
    return false;
  }

  // Enable register auto-increment, select the 4G range and 125 Hz output
  // rate, enable the accelerometer and leave the gyroscope disabled.
  uint8_t ctrl1 = 0;
  if (!qmiReadRegister(QMI8658_REG_CTRL1, &ctrl1)
      || !qmiWriteRegister(QMI8658_REG_CTRL1, (uint8_t)(ctrl1 | 0x40))) return false;
  if (!qmiWriteRegister(QMI8658_REG_CTRL2, 0x16)) return false;
  uint8_t ctrl5 = 0;
  if (!qmiReadRegister(QMI8658_REG_CTRL5, &ctrl5)
      || !qmiWriteRegister(QMI8658_REG_CTRL5, (uint8_t)(ctrl5 | 0x01))) return false;
  uint8_t ctrl7 = 0;
  if (!qmiReadRegister(QMI8658_REG_CTRL7, &ctrl7)
      || !qmiWriteRegister(QMI8658_REG_CTRL7, (uint8_t)(ctrl7 | 0x01))) return false;
  delay(10);
  return true;
}

static int8_t orientationFromAcceleration(float ax, float ay) {
  const float absX = fabsf(ax);
  const float absY = fabsf(ay);
  if (absX < ORIENTATION_THRESHOLD_G && absY < ORIENTATION_THRESHOLD_G) return -1;
  if (absX >= absY && absX >= ORIENTATION_THRESHOLD_G) {
    // The QMI8658 X axis is opposite to the panel rotation convention on this board.
    // Swap the two landscape orientations so the physical display follows the board.
    return ax < 0.0f ? 3 : 1;
  }
  if (absY >= ORIENTATION_THRESHOLD_G) return ay < 0.0f ? 2 : 0;
  return -1;
}

static void mapPhysicalToLogical(int16_t *x, int16_t *y) {
  if (!x || !y) return;
  const int16_t px = *x;
  const int16_t py = *y;
  switch (displayRotation & 3U) {
    case 1: *x = py; *y = LCD_HEIGHT - 1 - px; break;
    case 2: *x = LCD_WIDTH - 1 - px; *y = LCD_HEIGHT - 1 - py; break;
    case 3: *x = LCD_WIDTH - 1 - py; *y = px; break;
    default: break;
  }
  *x = constrain(*x, 0, LCD_WIDTH - 1);
  *y = constrain(*y, 0, LCD_HEIGHT - 1);
}

static void serviceOrientation() {
  if (!qmiOnline) return;
  const unsigned long now = millis();
  if (now - orientationLastPollMs < ORIENTATION_POLL_INTERVAL_MS) return;
  orientationLastPollMs = now;

  uint8_t raw[6] = {0};
  if (!qmiReadBytes(QMI8658_REG_AX_L, raw, sizeof(raw))) return;
  const int16_t rawX = (int16_t)((uint16_t)raw[0] | ((uint16_t)raw[1] << 8));
  const int16_t rawY = (int16_t)((uint16_t)raw[2] | ((uint16_t)raw[3] << 8));
  const float ax = (float)rawX * 4.0f / 32768.0f;
  const float ay = (float)rawY * 4.0f / 32768.0f;
  const int8_t next = orientationFromAcceleration(ax, ay);
  if (next < 0 || next == (int8_t)displayRotation) {
    orientationCandidate = -1;
    return;
  }
  if (orientationCandidate != next) {
    orientationCandidate = next;
    orientationCandidateSinceMs = now;
    return;
  }
  if (now - orientationCandidateSinceMs < ORIENTATION_STABLE_MS) return;

  displayRotation = (uint8_t)next;
  orientationCandidate = -1;
  mirrorUsb.printf("[orientation] rotation=%u ax=%.2f ay=%.2f\n",
                   (unsigned)displayRotation, ax, ay);
  // The logical framebuffer is unchanged. Reproject it immediately, and let
  // subsequent delta frames use the same transform in flushCanvasRect().
  flushCanvasFast();
}

static TouchReadResult readCst9220Point(int16_t *x, int16_t *y) {
  if (!x || !y) return TOUCH_READ_RETRY;

  Wire.beginTransmission(CST9220_I2C_ADDRESS);
  Wire.write((uint8_t)(CST9220_TOUCH_REGISTER >> 8));
  Wire.write((uint8_t)(CST9220_TOUCH_REGISTER & 0xff));
  if (Wire.endTransmission(false) != 0) return TOUCH_READ_RETRY;

  uint8_t report[CST9220_MAX_POINTS * 5 + 5] = {0};
  const size_t requested = sizeof(report);
  const size_t received = Wire.requestFrom((int)CST9220_I2C_ADDRESS, (int)requested, (int)true);
  for (size_t i = 0; i < received && i < requested; i++) report[i] = Wire.read();
  while (Wire.available()) (void)Wire.read();
  if (received < requested) return TOUCH_READ_RETRY;

  // CST9220 uses a read/ack transaction. Send the ACK before interpreting the
  // report so a transient malformed frame cannot block the next interrupt.
  Wire.beginTransmission(CST9220_I2C_ADDRESS);
  Wire.write((uint8_t)(CST9220_TOUCH_REGISTER >> 8));
  Wire.write((uint8_t)(CST9220_TOUCH_REGISTER & 0xff));
  Wire.write(CST9220_TOUCH_ACK);
  const bool acknowledged = Wire.endTransmission() == 0;
  if (!acknowledged) return TOUCH_READ_RETRY;

  // The controller can publish an empty or incomplete report while the finger
  // is still down. Preserve the current contact in that case. Treating it as
  // release is what made short gaps lose long-press feedback.
  if (report[0] == 0xAB || report[0] == 0x00 || report[6] != CST9220_TOUCH_ACK) {
    return TOUCH_READ_RETRY;
  }
  const uint8_t count = report[5] & 0x7f;
  if (count == 0) return TOUCH_READ_RELEASE;
  if (count > CST9220_MAX_POINTS) return TOUCH_READ_RETRY;

  const uint8_t *point = report;
  const uint8_t event = point[0] & 0x0f;
  if (event != 0x06) return TOUCH_READ_RELEASE;
  *x = (int16_t)(((uint16_t)point[1] << 4) | (point[3] >> 4));
  *y = (int16_t)(((uint16_t)point[2] << 4) | (point[3] & 0x0f));

  // Match the Waveshare orientation used by the original touch example.
  // It swaps X/Y and mirrors the resulting X axis.
  const int16_t rawX = *x;
  const int16_t rawY = *y;
  *x = LCD_WIDTH - rawY;
  *y = rawX;
  *x = constrain(*x, 0, LCD_WIDTH - 1);
  *y = constrain(*y, 0, LCD_HEIGHT - 1);
  // Touch reports are in physical panel coordinates. Convert them back to
  // the logical canvas coordinates used by hit testing and the desktop host.
  mapPhysicalToLogical(x, y);
  return TOUCH_READ_ACTIVE;
}

static bool touchControllerPresent() {
  Wire.beginTransmission(CST9220_I2C_ADDRESS);
  return Wire.endTransmission() == 0;
}

static bool touchInsidePet(int16_t x, int16_t y) {
  // In mirror mode use the actual framebuffer. This avoids assuming where a
  // themed pet sits inside the 480x480 capture and also handles accessories.
  if (frameMirrorActive && canvas) {
    uint16_t *fb = canvas->getFramebuffer();
    if (fb) {
      const int16_t radius = 18;
      const int16_t left = max<int16_t>(0, x - radius);
      const int16_t top = max<int16_t>(0, y - radius);
      const int16_t right = min<int16_t>(LCD_WIDTH - 1, x + radius);
      const int16_t bottom = min<int16_t>(LCD_HEIGHT - 1, y + radius);
      for (int16_t py = top; py <= bottom; py++) {
        for (int16_t px = left; px <= right; px++) {
          if (fb[(size_t)py * LCD_WIDTH + px] != C_BLACK) return true;
        }
      }
      return false;
    }
  }
  // Offline GIF playback does not update the legacy vector geometry. Use the
  // most recent GIF dirty envelope first so a centered pet is hittable even
  // before the vector fallback has ever rendered a frame.
  if (gifPlayer.ready && gifPlayer.gif && wantedGifPath()) {
    const int16_t left = max<int16_t>(0, activeFallbackDrawRect.x - TOUCH_HIT_PADDING_X);
    const int16_t top = max<int16_t>(0, activeFallbackDrawRect.y - TOUCH_HIT_PADDING_Y);
    const int16_t right = min<int16_t>(LCD_WIDTH - 1,
      activeFallbackDrawRect.x + activeFallbackDrawRect.width + TOUCH_HIT_PADDING_X);
    const int16_t bottom = min<int16_t>(LCD_HEIGHT - 1,
      activeFallbackDrawRect.y + activeFallbackDrawRect.height + TOUCH_HIT_PADDING_Y);
    return x >= left && x <= right && y >= top && y <= bottom;
  }
  const int16_t left = max<int16_t>(0, g_crabX - TOUCH_HIT_PADDING_X);
  const int16_t top = max<int16_t>(0, g_crabY - TOUCH_HIT_PADDING_Y);
  const int16_t right = min<int16_t>(LCD_WIDTH - 1, g_crabX + g_crabW + TOUCH_HIT_PADDING_X);
  const int16_t bottom = min<int16_t>(LCD_HEIGHT - 1, g_crabY + g_crabH + TOUCH_HIT_PADDING_Y);
  return x >= left && x <= right && y >= top && y <= bottom;
}

static void sendTouchEvent(const char *event, const char *direction, int16_t x, int16_t y) {
  char line[96];
  snprintf(line, sizeof(line), "@TOUCH|%s|%s|%d|%d\n", event,
           direction && direction[0] ? direction : "none", (int)x, (int)y);
  const FrameInputSource activeSource = frameMirrorActive ? frameBaseSource : framePacketSource;
  if (activeSource == FRAME_INPUT_WLAN
      || (activeSource == FRAME_INPUT_NONE && clawdControlClient && clawdControlClient.connected())) {
    if (clawdControlClient && clawdControlClient.connected()) clawdControlClient.print(line);
    return;
  }
  mirrorUsb.print(line);
}

static const char *touchDirectionName(int16_t dx) {
  if (dx < 0) return "left";
  if (dx > 0) return "right";
  return "none";
}

static void sendButtonEvent(const char *event, const char *variant) {
  char line[96];
  snprintf(line, sizeof(line), "@BUTTON|%s|%s\n", event && event[0] ? event : "unknown",
           variant && variant[0] ? variant : "none");
  const FrameInputSource activeSource = frameMirrorActive ? frameBaseSource : framePacketSource;
  if (activeSource == FRAME_INPUT_WLAN
      || (activeSource == FRAME_INPUT_NONE && clawdControlClient && clawdControlClient.connected())) {
    if (clawdControlClient && clawdControlClient.connected()) clawdControlClient.print(line);
    return;
  }
  mirrorUsb.print(line);
}

static void setLocalButtonReaction(const char *file, unsigned long durationMs) {
  if (!file) return;
  localButtonReactionFile = file;
  localButtonReactionUntilMs = millis() + durationMs;
  resetAnimationForVisual();
}

static void triggerButtonAction(const char *event, const char *variant) {
  sendButtonEvent(event, variant);
  if (frameMirrorActive) return;
  if (!strcmp(event, "short")) {
    if (!strcmp(variant, "left")) setLocalButtonReaction("/clawd-react-left.gif", 2500UL);
    else if (!strcmp(variant, "right")) setLocalButtonReaction("/clawd-react-right.gif", 2500UL);
    else setLocalButtonReaction("/clawd-react-annoyed.gif", 3500UL);
  } else if (!strcmp(event, "double")) {
    setLocalButtonReaction("/clawd-react-double-jump.gif", 3500UL);
  }
}

static void serviceUserButton() {
  const unsigned long now = millis();
  const bool rawPressed = digitalRead(USER_KEY_PIN) == LOW;

  if (rawPressed != userKeyRawPressed) {
    userKeyRawPressed = rawPressed;
    userKeyLastRawChangeMs = now;
  }
  if (now - userKeyLastRawChangeMs < USER_KEY_DEBOUNCE_MS) return;

  if (userKeyStablePressed != userKeyRawPressed) {
    userKeyStablePressed = userKeyRawPressed;
    if (userKeyStablePressed) {
      userKeyDownMs = now;
      userKeyLongActive = false;
    } else if (userKeyLongActive) {
      userKeyLongActive = false;
      sendButtonEvent("long-end", "drag");
      if (!frameMirrorActive) resetAnimationForVisual();
    } else if (userKeyClickPending
               && now - userKeyClickReleasedMs <= USER_KEY_DOUBLE_CLICK_MS) {
      userKeyClickPending = false;
      userKeyShortReactionStarted = false;
      triggerButtonAction("double", "jump");
    } else {
      userKeyClickPending = true;
      userKeyClickReleasedMs = now;
      userKeyShortReactionStarted = false;

      // Offline fallback should react as soon as the key is released. The
      // short double-click window remains only for upgrading a second press
      // to the stronger double reaction.
      if (!frameMirrorActive) {
        const uint32_t choice = esp_random() % 3U;
        const char *variant = choice == 0 ? "left" : (choice == 1 ? "right" : "annoyed");
        userKeyShortReactionStarted = true;
        triggerButtonAction("short", variant);
      }
    }
  }

  if (userKeyStablePressed && !userKeyLongActive
      && now - userKeyDownMs >= USER_KEY_LONG_PRESS_MS) {
    userKeyLongActive = true;
    userKeyClickPending = false;
    userKeyShortReactionStarted = false;
    sendButtonEvent("long-start", "drag");
    if (!frameMirrorActive) {
      localButtonReactionFile = "";
      localButtonReactionUntilMs = 0;
      resetAnimationForVisual();
    }
  }

  if (userKeyClickPending && !userKeyStablePressed
      && now - userKeyClickReleasedMs > USER_KEY_DOUBLE_CLICK_MS) {
    userKeyClickPending = false;
    if (!userKeyShortReactionStarted) {
      const uint32_t choice = esp_random() % 3U;
      triggerButtonAction("short", choice == 0 ? "left" : (choice == 1 ? "right" : "annoyed"));
    }
    userKeyShortReactionStarted = false;
  }
}

static void setLocalTouchDrag(bool active) {
  if (touchDragActive == active) return;
  touchDragActive = active;
  resetAnimationForVisual();
}

static void serviceTouch() {
  const unsigned long now = millis();
  if (!touchOnline) return;
  noInterrupts();
  const bool interruptPending = touchInterruptPending;
  touchInterruptPending = false;
  interrupts();
  if (touchContact) {
    if (now - touchLastPollMs < TOUCH_POLL_INTERVAL_MS) return;
  } else if (!interruptPending && now - touchLastPollMs < TOUCH_POLL_INTERVAL_MS) {
    return;
  }
  touchLastPollMs = now;

  int16_t x = 0, y = 0;
  const TouchReadResult sample = readCst9220Point(&x, &y);
  if (sample == TOUCH_READ_RETRY) {
    // Keep a contact alive through short controller/I2C gaps. A hard timeout
    // still releases it so a disconnected panel cannot leave drag stuck on.
    if (touchContact && now - touchLastValidMs > 180UL) {
      const bool wasDragging = touchDragActive;
      touchContact = false;
      if (wasDragging) {
        sendTouchEvent("drag-end", touchDirectionName(touchDragDirectionX), touchLastX, touchLastY);
        setLocalTouchDrag(false);
      }
      touchDragDirectionX = 0;
    }
    return;
  }
  touchLastValidMs = now;
  const bool pressed = sample == TOUCH_READ_ACTIVE;
  if (pressed) {
    if (!touchContact) {
      touchContact = true;
      touchDownX = touchLastX = x;
      touchDownY = touchLastY = y;
      touchDragDirectionX = 0;
      touchDownMs = now;
      return;
    }

    const int16_t stepX = x - touchLastX;
    touchLastX = x;
    touchLastY = y;
    if (stepX <= -TOUCH_MOVE_THRESHOLD || stepX >= TOUCH_MOVE_THRESHOLD) {
      touchDragDirectionX = stepX < 0 ? -1 : 1;
    }

    if (!touchDragActive && now - touchDownMs >= TOUCH_LONG_PRESS_MS) {
      if (touchInsidePet(touchDownX, touchDownY)) {
        setLocalTouchDrag(true);
        sendTouchEvent("drag-start", touchDirectionName(touchDragDirectionX), x, y);
      }
    } else if (touchDragActive
               && (stepX <= -TOUCH_MOVE_THRESHOLD || stepX >= TOUCH_MOVE_THRESHOLD)) {
      sendTouchEvent("drag-move", touchDirectionName(touchDragDirectionX), x, y);
    }
    return;
  }

  if (!touchContact) return;
  const bool wasDragging = touchDragActive;
  touchContact = false;
  if (wasDragging) {
    sendTouchEvent("drag-end", touchDirectionName(touchDragDirectionX), touchLastX, touchLastY);
    setLocalTouchDrag(false);
  }
  touchDragDirectionX = 0;
}

static uint16_t readU16LE(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t readU32LE(const uint8_t *p) {
  return (uint32_t)readU16LE(p) | ((uint32_t)readU16LE(p + 2) << 16);
}

static void resetFrameParser() {
  framePacketSource = FRAME_INPUT_NONE;
  frameHeaderPos = 0;
  framePayloadRead = framePayloadLength = 0;
}

static void acknowledgeFrame(const char *status) {
  // Announce compression on a full frame only. Legacy readers ignore this
  // separate line and continue receiving normal ACKs on the original link.
  char line[96];
  const bool advertise = framePacketType == FRAME_FULL && frameInflated && !strcmp(status, "ok");
  snprintf(line, sizeof(line), "%s@FRAME_ACK|%lu|%s\n", advertise ? "@FRAME_CAPS|deflate\n" : "",
           (unsigned long)framePacketSeq, status);
  if (framePacketSource == FRAME_INPUT_WLAN) {
    if (clawdControlClient && clawdControlClient.connected()) clawdControlClient.print(line);
  } else {
    mirrorUsb.print(line);
  }
}

static void rejectFrame(const char *status) {
  frameBaseSource = FRAME_INPUT_NONE;
  acknowledgeFrame(status);
  resetFrameParser();
}

// Reuse a row for long runs. Its zero initialization also represents black,
// so the first white run cannot be mistaken for a populated cache.
static void fillFrameSpan(uint16_t *dest, uint16_t count, uint16_t color) {
  static uint16_t line[LCD_WIDTH];
  static uint16_t cachedColor = 0;
  static uint16_t filled = 0;
  if (count < 16) {
    for (uint16_t i = 0; i < count; i++) dest[i] = color;
    return;
  }
  if (cachedColor != color) {
    cachedColor = color;
    filled = 0;
  }
  while (filled < count) line[filled++] = color;
  memcpy(dest, line, count * sizeof(uint16_t));
}

static bool applyFrameRuns(const uint8_t *data, size_t length) {
  uint16_t *fb = canvas ? canvas->getFramebuffer() : nullptr;
  const bool delta = framePacketType != FRAME_FULL;
  const uint32_t pixels = (uint32_t)frameRectW * frameRectH;
  if (!fb || !length || (length & 1U) || length > pixels * 4U) return false;
  if (delta) {
    for (uint16_t row = 0; row < frameRectH; row++) {
      frameDirtyMinX[row] = frameRectW;
      frameDirtyMaxX[row] = 0;
    }
  } else if (frameRectW != LCD_WIDTH || frameRectH != LCD_HEIGHT) {
    memset(fb, 0, (size_t)LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t));
  }
  uint32_t cursor = 0;
  for (size_t pos = 0; pos < length;) {
    const uint16_t marker = readU16LE(data + pos);
    pos += 2;
    const bool skip = delta && (marker & 0x8000U);
    uint16_t count = skip ? marker & 0x7fffU : marker;
    if (!count || cursor + count > pixels) return false;
    if (skip) {
      cursor += count;
      continue;
    }
    if (pos + 2 > length) return false;
    const uint16_t color = readU16LE(data + pos);
    pos += 2;
    while (count) {
      const uint16_t row = cursor / frameRectW;
      const uint16_t col = cursor % frameRectW;
      const uint16_t take = min<uint16_t>(count, frameRectW - col);
      fillFrameSpan(fb + (frameRectY + row) * LCD_WIDTH + frameRectX + col, take, color);
      if (delta) {
        frameDirtyMinX[row] = min(frameDirtyMinX[row], col);
        frameDirtyMaxX[row] = max<uint16_t>(frameDirtyMaxX[row], col + take - 1);
      }
      count -= take;
      cursor += take;
    }
  }
  return cursor == pixels;
}

static void finishFramePacket() {
  const uint32_t receivedUs = micros();
  if (framePacketType != FRAME_FULL && frameBaseSource != framePacketSource) {
    return rejectFrame("no-base");
  }
  if (!framePayload || esp_rom_crc32_le(0, framePayload, framePayloadLength) != readU32LE(frameHeader + 20)) {
    return rejectFrame("reject");
  }
  const uint8_t *runs = framePayload;
  size_t length = framePayloadLength;
  if (framePacketType == FRAME_DEFLATE) {
    if (!frameInflated || length <= 4) return rejectFrame("bad-deflate");
    const uint32_t expected = readU32LE(framePayload);
    if (!expected || expected > FRAME_MAX_DEFLATE || expected > 4U * frameRectW * frameRectH) {
      return rejectFrame("bad-deflate");
    }
    // The ROM inflater state exceeds the Arduino loop task's 8 KiB stack.
    static tinfl_decompressor inflater;
    tinfl_init(&inflater);
    size_t input = length - 4, output = expected;
    const tinfl_status result = tinfl_decompress(&inflater, framePayload + 4, &input,
      frameInflated, frameInflated, &output, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (result != TINFL_STATUS_DONE || input != length - 4 || output != expected) {
      return rejectFrame("bad-deflate");
    }
    runs = frameInflated;
    length = output;
  }
  if (!applyFrameRuns(runs, length)) return rejectFrame("reject");
  // The first complete capture after the desktop window becomes ready can be
  // a transitional frame while Electron finishes painting its transparent
  // window. Keep the visible fallback GIF for this warm-up packet and ask the
  // desktop to resend a complete frame. Once mirroring is active, every full
  // frame is accepted normally, including a valid black background.
  if (framePacketType == FRAME_FULL && frameWarmupFramesToSkip > 0) {
    frameWarmupFramesToSkip--;
    return rejectFrame("warmup");
  }
  const uint32_t flushStartUs = micros();
  frameDirtyGroupCount = 0;
  if (framePacketType == FRAME_FULL) flushCanvasFast();
  else flushFrameDirtySpans();
  const uint32_t doneUs = micros();
  frameMirrorActive = true;
  frameBaseSource = framePacketSource;
  lastMirrorFrameMs = millis();
  acknowledgeFrame("ok");
  static uint32_t sampleStartMs = 0;
  if (!frameReceivedCount) sampleStartMs = lastMirrorFrameMs;
  if (++frameReceivedCount % 120U == 0) {
    mirrorUsb.printf("[frame] count=%lu span=%lums seq=%lu type=%u bytes=%lu/%u rx=%luus decode=%luus flush=%luus\n",
      (unsigned long)frameReceivedCount, lastMirrorFrameMs - sampleStartMs, (unsigned long)framePacketSeq,
      (unsigned)framePacketType, (unsigned long)framePayloadLength, (unsigned)length,
      (unsigned long)(receivedUs - framePacketStartUs), (unsigned long)(flushStartUs - receivedUs),
      (unsigned long)(doneUs - flushStartUs));
    sampleStartMs = lastMirrorFrameMs;
  }
  resetFrameParser();
}

static void handleInputChunk(FrameInputSource source, const uint8_t *data, size_t size) {
  if (framePacketSource != FRAME_INPUT_NONE && framePacketSource != source) return;
  frameParserLastByteMs = millis();
  String &line = source == FRAME_INPUT_USB ? serialLine : wifiControlLine;
  while (size) {
    if (!frameHeaderPos) {
      const uint8_t c = *data++;
      --size;
      if (c == FRAME_MAGIC0) {
        framePacketStartUs = micros();
        framePacketSource = source;
        frameHeader[frameHeaderPos++] = c;
      } else if (c == '\n' || c == '\r') {
        if (line.length()) handleProtocolLine(line);
        line = "";
      } else if (line.length() < 220 && c >= 0x20 && c <= 0x7e) {
        line += (char)c;
      }
      continue;
    }
    if (frameHeaderPos == 1 && *data != FRAME_MAGIC1) {
      resetFrameParser();
      continue;
    }
    if (frameHeaderPos < FRAME_HEADER_BYTES) {
      const size_t take = min<size_t>(size, FRAME_HEADER_BYTES - frameHeaderPos);
      memcpy(frameHeader + frameHeaderPos, data, take);
      frameHeaderPos += take;
      data += take;
      size -= take;
      if (frameHeaderPos < FRAME_HEADER_BYTES) continue;
      framePacketSeq = readU32LE(frameHeader + 4);
      framePacketType = frameHeader[3];
      frameRectX = readU16LE(frameHeader + 8);
      frameRectY = readU16LE(frameHeader + 10);
      frameRectW = readU16LE(frameHeader + 12);
      frameRectH = readU16LE(frameHeader + 14);
      framePayloadLength = readU32LE(frameHeader + 16);
      if (frameHeader[2] != 1 || framePacketType < FRAME_FULL || framePacketType > FRAME_DEFLATE
          || !framePayloadLength || framePayloadLength > FRAME_MAX_PAYLOAD
          || !frameRectW || !frameRectH || frameRectX + frameRectW > LCD_WIDTH
          || frameRectY + frameRectH > LCD_HEIGHT) {
        rejectFrame("bad-header");
      }
      continue;
    }
    const size_t take = min<size_t>(size, framePayloadLength - framePayloadRead);
    if (framePayload) memcpy(framePayload + framePayloadRead, data, take);
    data += take;
    size -= take;
    framePayloadRead += take;
    if (framePayloadRead == framePayloadLength) finishFramePacket();
  }
}

// ============================================================
// 螃蟹本体 —— 100% 复刻 clawd-static-base.svg
// ============================================================
struct CrabRect {
  int8_t x, y, w, h;
};

// ------------------------------------------------------------
// 原版 Clawd GIF 播放器
// GIF 资源来自 clawd-on-desk/assets/gif，存放在 ESP32 SPIFFS。
// 播放器保留原版 302x300 画布和 GIF 帧时序，再用最近邻缩放到 480x480。
// ------------------------------------------------------------
static void closeGifPlayer() {
  if (gifPlayer.gif) {
    gd_close_gif(gifPlayer.gif);
    gifPlayer.gif = nullptr;
  }
  if (gifPlayer.data) {
    free(gifPlayer.data);
    gifPlayer.data = nullptr;
  }
  gifPlayer.path[0] = '\0';
  gifPlayer.dataSize = 0;
  gifPlayer.width = 0;
  gifPlayer.height = 0;
  gifPlayer.ready = false;
  gifPlayer.fullRedraw = true;
  gifPlayer.backgroundKeyValid = false;
  gifPlayer.backgroundKey = C_BLACK;
}

static bool loadGifPlayer(const char *path) {
  if (!path) return false;
  if (gifPlayer.ready && gifPlayer.path[0] && strcmp(gifPlayer.path, path) == 0) return true;

  closeGifPlayer();
  File file = SPIFFS.open(path, FILE_READ);
  if (!file) {
    mirrorUsb.printf("[gif] missing %s\n", path);
    return false;
  }
  size_t size = file.size();
  uint8_t *data = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!data) data = (uint8_t *)malloc(size);
  if (!data || file.read(data, size) != size) {
    if (data) free(data);
    file.close();
    mirrorUsb.printf("[gif] read failed %s (%u bytes)\n", path, (unsigned)size);
    return false;
  }
  file.close();

  gd_GIF *gif = gd_open_gif_data(data);
  if (!gif) {
    free(data);
    mirrorUsb.printf("[gif] decode open failed %s\n", path);
    return false;
  }
  strncpy(gifPlayer.path, path, sizeof(gifPlayer.path) - 1);
  gifPlayer.path[sizeof(gifPlayer.path) - 1] = '\0';
  gifPlayer.data = data;
  gifPlayer.dataSize = size;
  gifPlayer.gif = gif;
  gifPlayer.width = gif->width;
  gifPlayer.height = gif->height;
  gifPlayer.ready = true;
  gifPlayer.fullRedraw = true;
  if (gd_get_frame(gif) <= 0) {
    closeGifPlayer();
    return false;
  }
  gd_render_frame(gif, gif->canvas);
  const uint8_t *corner = gif->canvas;
  if (corner[2]) {
    gifPlayer.backgroundKeyValid = true;
    gifPlayer.backgroundKey = (uint16_t)(corner[0] | ((uint16_t)corner[1] << 8));
  }
  mirrorUsb.printf("[gif] loaded %s %ux%u, %u bytes\n", path, gif->width, gif->height, (unsigned)size);
  return true;
}

static const char *resourcePathFor(PetState st) {
  switch (st) {
    case ST_IDLE:        return "/clawd-idle.gif";
    case ST_THINKING:    return "/clawd-thinking.gif";
    case ST_WORKING:
      if (workTier >= 3) return "/clawd-building.gif";
      if (workTier == 2) return "/clawd-headphones-groove.gif";
      return "/clawd-typing.gif";
    case ST_JUGGLING:
      return juggleTier >= 2 ? "/clawd-juggling.gif" : "/clawd-headphones-groove.gif";
    case ST_ERROR:       return "/clawd-error.gif";
    case ST_ATTENTION:   return "/clawd-happy.gif";
    case ST_NOTIFICATION:return "/clawd-notification.gif";
    case ST_SLEEPING:    return "/clawd-sleeping.gif";
    case ST_YAWNING:     return "/clawd-yawn.gif";
    case ST_DOZING:      return "/clawd-dozing.gif";
    case ST_COLLAPSING:  return "/clawd-collapsing.gif";
    case ST_WAKING:      return "/clawd-waking.gif";
    case ST_DIZZY:       return "/clawd-dizzy.gif";
    case ST_ROAM:        return "/clawd-mini-crabwalk.gif";
    case ST_CARRYING:    return "/clawd-carrying.gif";
    case ST_SWEEPING:    return "/clawd-sweeping.gif";
    default:             return nullptr;
  }
}

static const char *gifPathForFile(const String &file) {
  static char path[96];
  String name = file;
  int slash = name.lastIndexOf('/');
  if (slash >= 0) name = name.substring(slash + 1);
  // The official Clawd theme uses semantic SVG names while the shipped
  // presence GIFs use shorter names for several core states.
  if (name == "clawd-working-typing.svg") name = "clawd-typing.gif";
  else if (name == "clawd-working-thinking.svg") name = "clawd-thinking.gif";
  else if (name == "clawd-working-building.svg") name = "clawd-building.gif";
  else if (name == "clawd-working-juggling.svg") name = "clawd-juggling.gif";
  else if (name == "clawd-working-debugger.svg") name = "clawd-debugger.gif";
  else if (name == "clawd-working-carrying.svg") name = "clawd-carrying.gif";
  else if (name == "clawd-working-sweeping.svg") name = "clawd-sweeping.gif";
  else if (name == "clawd-headphones-groove.svg") name = "clawd-headphones-groove.gif";
  else if (name.endsWith(".svg")) name = name.substring(0, name.length() - 4) + ".gif";
  else if (name.endsWith(".apng")) name = name.substring(0, name.length() - 5) + ".gif";
  if (!name.endsWith(".gif")) name += ".gif";
  snprintf(path, sizeof(path), "/%s", name.c_str());
  return path;
}

static const char *wantedGifPath() {
  if (touchDragActive || userKeyLongActive) return "/clawd-react-drag.gif";
  if (localButtonReactionFile.length() > 0) return localButtonReactionFile.c_str();
  if (selectedVisualFile.length() > 0) return gifPathForFile(selectedVisualFile);
  return resourcePathFor(currentState);
}

static void drawEyeOverlayIfNeeded() {
  if (selectedVisualFile.length() == 0) return;
  if (!selectedVisualFile.endsWith("clawd-idle-follow.svg")) return;
  // Reactions can temporarily replace the selected idle file. Never paint
  // the idle eye mask over a reaction frame, since that leaves a coral block
  // or ring at the old eye location.
  if (!gifPlayer.ready || strcmp(gifPlayer.path, "/clawd-idle-follow.gif") != 0) return;
  if (localButtonReactionFile.length() > 0 || touchDragActive || userKeyLongActive) return;

  // Idle-follow is sampled with the eyes centered. Cover the two source eye
  // cells, then redraw them with the desktop-provided pointer offset.
  // The body moves by less than one source pixel during breathing, so the
  // fixed mask stays inside the face and avoids a visible duplicate eye.
  const int srcScaleX = LCD_WIDTH / 45;
  const int srcScaleY = LCD_HEIGHT / 45;
  const int baseX = (int)((4.0f + 15.0f) * LCD_WIDTH / 45.0f);
  const int baseY = (int)((8.0f + 25.0f) * LCD_HEIGHT / 45.0f);
  const int eyeW = max(3, (int)(1.5f * LCD_WIDTH / 45.0f));
  const int eyeH = max(6, (int)(2.5f * LCD_HEIGHT / 45.0f));
  const int maskY = baseY - 2;
  const int dx = (int)(eyeOffsetX * LCD_WIDTH / 45.0f);
  const int dy = (int)(eyeOffsetY * LCD_HEIGHT / 45.0f);
  canvas->fillRect(baseX - 2, maskY, eyeW + 5, eyeH + 5, C_CRAB);
  canvas->fillRect(baseX + (int)(6.0f * LCD_WIDTH / 45.0f) - 2, maskY, eyeW + 5, eyeH + 5, C_CRAB);

  const unsigned long blinkPhase = millis() % 4000UL;
  const bool blink = blinkPhase >= 180UL && blinkPhase < 260UL;
  const int eyeHDraw = blink ? 2 : max(6, (int)(2.0f * LCD_HEIGHT / 45.0f));
  const int y = baseY + dy;
  canvas->fillRect(baseX + dx, y, eyeW, eyeHDraw, C_BLACK);
  canvas->fillRect(baseX + (int)(6.0f * LCD_WIDTH / 45.0f) + dx, y, eyeW, eyeHDraw, C_BLACK);
}

static FallbackDrawRect fallbackDrawRectFor(const char *path) {
  if (!path) return {0, 0, LCD_WIDTH, LCD_HEIGHT};
  // The full redraw is used when entering a new GIF or after a loop wrap.
  // It deliberately covers the complete visible fallback envelope so no
  // pixels from the previous action can survive a transition.
  return {0, 0, LCD_WIDTH, 410};
}

static FallbackDrawRect fallbackRectFromSource(const FallbackSourceRect &source,
                                               uint16_t srcW, uint16_t srcH,
                                               int64_t xStepFixed, int64_t yStepFixed,
                                               int64_t firstSourceYFixed) {
  const int32_t sourceAnchorX = (int32_t)srcW / 2;
  const int32_t targetAnchorX = LCD_WIDTH / 2;
  const int32_t sourceRight = min<int32_t>(srcW, (int32_t)source.x + source.width);
  const int32_t sourceBottom = min<int32_t>(srcH, (int32_t)source.y + source.height);
  const int64_t anchorFixed = (int64_t)sourceAnchorX << 16;

  int32_t x0 = targetAnchorX + (int32_t)(((int64_t)source.x << 16) - anchorFixed) / xStepFixed;
  int32_t x1 = targetAnchorX + (int32_t)(((int64_t)sourceRight << 16) - anchorFixed) / xStepFixed;
  int32_t y0 = (int32_t)(((int64_t)source.y << 16) - firstSourceYFixed) / yStepFixed;
  int32_t y1 = (int32_t)(((int64_t)sourceBottom << 16) - firstSourceYFixed) / yStepFixed;

  // Nearest-neighbour edges can affect one extra output pixel. The margin
  // also absorbs the even-coordinate address-window rounding used by CO5300.
  x0 -= 2;
  y0 -= 2;
  x1 += 2;
  y1 += 2;
  x0 = max<int32_t>(0, min<int32_t>(LCD_WIDTH, x0));
  y0 = max<int32_t>(0, min<int32_t>(LCD_HEIGHT, y0));
  x1 = max<int32_t>(x0 + 1, min<int32_t>(LCD_WIDTH, x1));
  y1 = max<int32_t>(y0 + 1, min<int32_t>(LCD_HEIGHT, y1));
  return {(uint16_t)x0, (uint16_t)y0, (uint16_t)(x1 - x0), (uint16_t)(y1 - y0)};
}

static FallbackSourceRect fullFallbackSourceRect(uint16_t srcW, uint16_t srcH) {
  return {0, 0, srcW, srcH};
}

static FallbackSourceRect unionFallbackSourceRect(const FallbackSourceRect &a,
                                                  const FallbackSourceRect &b,
                                                  uint16_t srcW, uint16_t srcH) {
  const uint16_t left = min(a.x, b.x);
  const uint16_t top = min(a.y, b.y);
  const uint16_t right = min<uint16_t>(srcW, max<uint16_t>(a.x + a.width, b.x + b.width));
  const uint16_t bottom = min<uint16_t>(srcH, max<uint16_t>(a.y + a.height, b.y + b.height));
  return {left, top, (uint16_t)(right - left), (uint16_t)(bottom - top)};
}

static uint8_t expandRgb565Red(uint16_t color) {
  return (uint8_t)(((color >> 11) & 0x1f) * 255U / 31U);
}

static uint8_t expandRgb565Green(uint16_t color) {
  return (uint8_t)(((color >> 5) & 0x3f) * 255U / 63U);
}

static uint8_t expandRgb565Blue(uint16_t color) {
  return (uint8_t)((color & 0x1f) * 255U / 31U);
}

static uint16_t packRgb565(uint8_t red, uint8_t green, uint8_t blue) {
  return (uint16_t)(((uint16_t)(red & 0xf8) << 8)
    | ((uint16_t)(green & 0xfc) << 3) | (blue >> 3));
}

static bool nearFallbackColor(uint16_t a, uint16_t b) {
  const int redDiff = abs((int)expandRgb565Red(a) - (int)expandRgb565Red(b));
  const int greenDiff = abs((int)expandRgb565Green(a) - (int)expandRgb565Green(b));
  const int blueDiff = abs((int)expandRgb565Blue(a) - (int)expandRgb565Blue(b));
  return redDiff <= 12 && greenDiff <= 12 && blueDiff <= 12;
}

static uint16_t normalizeFallbackPixel(const uint8_t *pixel) {
  if (!pixel || !pixel[2]) return C_BLACK;
  const uint16_t color = (uint16_t)(pixel[0] | ((uint16_t)pixel[1] << 8));
  if (gifPlayer.backgroundKeyValid && nearFallbackColor(color, gifPlayer.backgroundKey)) {
    return C_BLACK;
  }

  // Older presence GIFs still contain the original orange body palette. Move
  // only that narrow coral range toward the requested gray-pink tone, while
  // leaving already-correct reaction GIF colors and colored accessories alone.
  const uint8_t red = expandRgb565Red(color);
  const uint8_t green = expandRgb565Green(color);
  const uint8_t blue = expandRgb565Blue(color);
  // Keep the already-correct gray-pink palette unchanged. Only the older
  // orange palette has a red-green gap this large. This avoids recoloring
  // later idle frames darker than the first frame at the loop boundary.
  if (red >= 195 && red <= 245 && green >= 95 && green <= 180
      && blue >= 75 && blue <= 155 && red - green >= 78
      && green - blue <= 65) {
    const int mappedRed = max(0, (int)red - 15);
    const int mappedGreen = min(255, (int)green + 1);
    const int mappedBlue = min(255, (int)blue + 5);
    return packRgb565((uint8_t)mappedRed, (uint8_t)mappedGreen, (uint8_t)mappedBlue);
  }
  return color;
}

static void drawGifFrameToCanvas(const FallbackSourceRect *dirtySource) {
  if (!gifPlayer.ready || !gifPlayer.gif || !gifPlayer.gif->canvas) return;
  uint16_t *fb = canvas->getFramebuffer();
  if (!fb) return;
  const uint32_t outW = LCD_WIDTH;
  const uint32_t srcW = gifPlayer.width;
  const uint32_t srcH = gifPlayer.height;
  const uint8_t *src = gifPlayer.gif->canvas;

  const int32_t gifScaleNumerator = 131;
  const int32_t gifScaleDenominator = 100;
  const int32_t sourceAnchorX = (int32_t)srcW / 2;
  const int32_t targetAnchorX = (int32_t)outW / 2;
  const int32_t sourceVisibleBottomY = 273;
  const int32_t targetVisibleBottomY = 346;
  const int64_t xDenominator = (int64_t)outW * gifScaleNumerator;
  const int64_t yDenominator = (int64_t)LCD_HEIGHT * gifScaleNumerator;
  const int64_t xStepFixed = (((int64_t)srcW * gifScaleDenominator) << 16) / xDenominator;
  const int64_t yStepFixed = (((int64_t)srcH * gifScaleDenominator) << 16) / yDenominator;
  const int64_t firstSourceYFixed = ((int64_t)sourceVisibleBottomY << 16)
    + ((int64_t)0 - targetVisibleBottomY) * yStepFixed;

  const bool fullRedraw = !dirtySource;
  FallbackDrawRect drawRect = fullRedraw
    ? fallbackDrawRectFor(gifPlayer.path)
    : fallbackRectFromSource(*dirtySource, gifPlayer.width, gifPlayer.height,
                             xStepFixed, yStepFixed, firstSourceYFixed);
  if (drawRect.x + drawRect.width > LCD_WIDTH) drawRect.width = LCD_WIDTH - drawRect.x;
  if (drawRect.y + drawRect.height > LCD_HEIGHT) drawRect.height = LCD_HEIGHT - drawRect.y;
  activeFallbackDrawRect = drawRect;

  for (uint32_t y = drawRect.y; y < drawRect.y + drawRect.height; y++) {
    const int32_t sy = (int32_t)((firstSourceYFixed + (int64_t)y * yStepFixed) >> 16);
    uint16_t *dst = fb + y * outW + drawRect.x;
    if (sy < 0 || sy >= (int32_t)srcH) {
      for (uint32_t x = 0; x < drawRect.width; x++) dst[x] = C_BLACK;
      continue;
    }
    const uint8_t *row = src + (uint32_t)sy * srcW * 3;
    int64_t sourceXFixed = ((int64_t)sourceAnchorX << 16)
      + ((int64_t)drawRect.x - targetAnchorX) * xStepFixed;
    for (uint32_t x = 0; x < drawRect.width; x++) {
      const int32_t sx = (int32_t)(sourceXFixed >> 16);
      if (sx < 0 || sx >= (int32_t)srcW) {
        dst[x] = C_BLACK;
      } else {
        const uint8_t *px = row + (uint32_t)sx * 3;
        dst[x] = normalizeFallbackPixel(px);
      }
      sourceXFixed += xStepFixed;
    }
  }
  if (fullRedraw || selectedVisualFile.endsWith("clawd-idle-follow.svg")) {
    drawEyeOverlayIfNeeded();
  }
  gifPlayer.fullRedraw = false;
}

static bool renderResourceState(PetState st) {
  const char *path = wantedGifPath();
  if (!path || !loadGifPlayer(path)) return false;
  drawGifFrameToCanvas(nullptr);
  return true;
}


// 站姿（腿 y=11~15）
static const CrabRect CRAB_BODY_STAND[] = {
  {2, 6, 11, 7},   // torso
  {0, 9, 2, 2},    // left arm
  {13, 9, 2, 2},   // right arm
  {3, 11, 1, 4},   // legs
  {5, 11, 1, 4},
  {9, 11, 1, 4},
  {11, 11, 1, 4},
};
#define N_BODY_STAND (sizeof(CRAB_BODY_STAND) / sizeof(CrabRect))

// 站姿短腿（roam/walk 等，腿 y=13~15）
static const CrabRect CRAB_BODY_SHORTLEG[] = {
  {2, 6, 11, 7},
  {0, 9, 2, 2},
  {13, 9, 2, 2},
  {3, 13, 1, 2},
  {5, 13, 1, 2},
  {9, 13, 1, 2},
  {11, 13, 1, 2},
};
#define N_BODY_SHORTLEG (sizeof(CRAB_BODY_SHORTLEG) / sizeof(CrabRect))

// 趴姿（sleeping/error）
static const CrabRect CRAB_BODY_SPLOOT[] = {
  {1, 10, 13, 5},
  {-1, 13, 2, 2},
  {14, 13, 2, 2},
  {3, 9, 1, 1},
  {5, 9, 1, 1},
  {9, 9, 1, 1},
  {11, 9, 1, 1},
};
#define N_BODY_SPLOOT (sizeof(CRAB_BODY_SPLOOT) / sizeof(CrabRect))

// 眼睛（站姿竖长眼）
static const CrabRect CRAB_EYES[] = {
  {4, 8, 1, 2},
  {10, 8, 1, 2},
};
#define N_EYES (sizeof(CRAB_EYES) / sizeof(CrabRect))

// 闭眼细线（doze/sleep）
static const CrabRect CRAB_EYES_SHUT[] = {
  {3, 12, 2, 1},
  {10, 12, 2, 1},
};
#define N_EYES_SHUT (sizeof(CRAB_EYES_SHUT) / sizeof(CrabRect))

// X 眼（error：斜 X，rotate ±45°，中心约 (3.3,13.1) 和 (10.3,13.1)）
// 用粗斜线绘制（SVG 是 0.6x2.2 的矩形旋转 45°）
static const CrabRect CRAB_EYES_X[] = {
  {4, 12, 1, 1}, {5, 13, 1, 1},
  {5, 12, 1, 1}, {4, 13, 1, 1},
  {10, 12, 1, 1}, {11, 13, 1, 1},
  {11, 12, 1, 1}, {10, 13, 1, 1},
};
#define N_EYES_X (sizeof(CRAB_EYES_X) / sizeof(CrabRect))

// 地面阴影
static const CrabRect CRAB_SHADOW[] = {
  {3, 15, 9, 1},
};
#define N_SHADOW (sizeof(CRAB_SHADOW) / sizeof(CrabRect))

// ============================================================
// 绘制函数
// ============================================================

void drawRects(const CrabRect *rects, int n, int ox, int oy, int scale, uint16_t color) {
  for (int i = 0; i < n; i++) {
    canvas->fillRect(ox + rects[i].x * scale,
                     oy + rects[i].y * scale,
                     rects[i].w * scale,
                     rects[i].h * scale,
                     color);
  }
}

// 站姿 + 眼睛（眼睛可替换）
void drawCrabStand(int ox, int oy, int scale) {
  drawRects(CRAB_SHADOW, N_SHADOW, ox, oy, scale, C_SHADOW);
  drawRects(CRAB_BODY_STAND, N_BODY_STAND, ox, oy, scale, C_CRAB);
  drawRects(CRAB_EYES, N_EYES, ox, oy, scale, C_BLACK);
}

// 短腿站姿（roam/走动用）
void drawCrabShortLeg(int ox, int oy, int scale) {
  drawRects(CRAB_SHADOW, N_SHADOW, ox, oy, scale, C_SHADOW);
  drawRects(CRAB_BODY_SHORTLEG, N_BODY_SHORTLEG, ox, oy, scale, C_CRAB);
  drawRects(CRAB_EYES, N_EYES, ox, oy, scale, C_BLACK);
}

void drawCrabSploot(int ox, int oy, int scale) {
  drawRects(CRAB_SHADOW, N_SHADOW, ox, oy, scale, C_SHADOW);
  drawRects(CRAB_BODY_SPLOOT, N_BODY_SPLOOT, ox, oy, scale, C_CRAB);
}

// 站姿 + 呼吸缩放（Clawd breathe：scale(sx,sy) 围绕 (7.5,13)）
// 用于 idle 等状态的呼吸动画，还原真实 scale 缩放而非平移
void drawCrabStandBreathe(int ox, int oy, int scale, float sx, float sy) {
  // 阴影（不缩放，跟随整体轻微平移）
  drawRects(CRAB_SHADOW, N_SHADOW, ox, oy, scale, C_SHADOW);
  // 身体 + 腿（围绕 (7.5,13) 缩放）
  const float cx = 7.5f, cy = 13.0f;
  for (int i = 0; i < (int)N_BODY_STAND; i++) {
    const CrabRect &r = CRAB_BODY_STAND[i];
    int nx = (int)((cx + (r.x - cx) * sx) * scale + 0.5f);
    int ny = (int)((cy + (r.y - cy) * sy) * scale + 0.5f);
    int nw = (int)(r.w * scale * sx + 0.5f);
    int nh = (int)(r.h * scale * sy + 0.5f);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    canvas->fillRect(ox + nx, oy + ny, nw, nh, C_CRAB);
  }
  // 眼睛（围绕 (7.5,9) 缩放）
  const float ex = 7.5f, ey = 9.0f;
  for (int i = 0; i < (int)N_EYES; i++) {
    const CrabRect &r = CRAB_EYES[i];
    int nx = (int)((ex + (r.x - ex) * sx) * scale + 0.5f);
    int ny = (int)((ey + (r.y - ey) * sy) * scale + 0.5f);
    int nw = (int)(r.w * scale * sx + 0.5f);
    int nh = (int)(r.h * scale * sy + 0.5f);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    canvas->fillRect(ox + nx, oy + ny, nw, nh, C_BLACK);
  }
}

// ============================================================
// 附加元素绘制函数（复刻各动作 SVG 的像素）
// ============================================================

// 思考气泡（clawd-working-thinking.svg 精确复刻）
// 白色圆角气泡 + 3 蓝点(#256891) + 尾链(1x1+0.5x0.5) + 边缘流光 + 灵感+号
// 气泡在左右两侧交替出现（12s 循环：0-52% 左，54-99% 右）
// 气泡 path：左 M-1 -4 H6 V-3 H7 V2 H6 V3 H-1 V2 H-2 V-3 H-1 Z（8x7 圆角矩形）
void drawThoughtBubble(int ox, int oy, uint8_t frame) {
  int s = g_scale;
  int cycle = frame % 120;  // 12s 循环 @100ms = 120 帧
  bool leftSide = (cycle < 52);  // 左气泡期

  // 气泡基准位置（相对螃蟹，scale 网格）
  // 左气泡：-1~7 x，-4~3 y；右气泡：9~17 x，-4~3 y
  int bx, by;
  if (leftSide) {
    bx = ox - s;         // -1
    by = oy - 4 * s;     // -4
  } else {
    bx = ox + 9 * s;     // 9
    by = oy - 4 * s;     // -4
  }

  // 气泡生命期：判断是否可见（左 7-52%，右 58-99%）
  bool visible;
  if (leftSide) visible = (cycle >= 7 && cycle < 52);
  else visible = (cycle >= 58 && cycle < 99);
  if (!visible) return;

  // 气泡主体（白色，8 宽 7 高圆角矩形，用 fillRoundRect 近似）
  canvas->fillRoundRect(bx, by, 8 * s, 7 * s, 2 * s, C_WHITE);
  // 左下/右下的小凸角（H-1 V2 H-2 V-3 形成尾巴）
  // 实际 path 有个 1px 尾巴，这里简化为圆角已够

  // 尾链（两个小白点拖向头顶）
  if (leftSide) {
    canvas->fillRect(bx + 2 * s, by + 8 * s, s, s, C_WHITE);       // (1,4)
    canvas->fillRect(bx + 3 * s, by + 9 * s + s/2, s/2, s/2, C_WHITE); // (2,5.5)
  } else {
    canvas->fillRect(bx + 4 * s, by + 8 * s, s, s, C_WHITE);       // (13,4)
    canvas->fillRect(bx + 3 * s + s/2, by + 9 * s + s/2, s/2, s/2, C_WHITE); // (12.5,5.5)
  }

  // 3 个蓝点（dot，依次显现：dot1→dot2→dot3，每个 12% 相位）
  // 左：x=0/2/4 y=-1；右：x=10/12/14 y=-1
  int dotBaseX = leftSide ? bx + s : bx + s;  // 左 dot1 在 x0，右 dot1 在 x10
  int dotY = by + 3 * s;  // y=-1
  // 蓝点显现逻辑（简化：按 cycle 相位让 0~3 个点亮起）
  int reveal;
  if (leftSide) {
    if (cycle < 8) reveal = 0;
    else if (cycle < 12) reveal = 1;
    else if (cycle < 16) reveal = 2;
    else reveal = 3;
  } else {
    if (cycle < 59) reveal = 0;
    else if (cycle < 63) reveal = 1;
    else if (cycle < 67) reveal = 2;
    else reveal = 3;
  }
  for (int i = 0; i < 3 && i < reveal; i++) {
    int dx = (leftSide ? i : i) * 2 * s;  // 左 0/2/4，右 10/12/14（相对）
    int dotX = (leftSide ? bx : bx) + (leftSide ? i * 2 * s : i * 2 * s);
    canvas->fillRect(dotX, dotY, s, s, C_DOT_BLUE);
  }

  // 边缘流光（4 个 #BFEAFF 像素，顺时针 top→right→bottom→left）
  // 仅在思考中期闪烁
  int flowIdx = (cycle % 24) / 6;  // 0~3，每 6% 一个
  if (flowIdx < 4 && ((leftSide && cycle >= 10 && cycle < 43) || (!leftSide && cycle >= 60 && cycle < 92))) {
    int fx, fy;
    switch (flowIdx) {
      case 0: fx = bx + 4 * s; fy = by - s; break;      // top
      case 1: fx = bx + 9 * s; fy = by + s; break;      // right
      case 2: fx = bx + 4 * s; fy = by + 4 * s; break;  // bottom
      case 3: fx = bx - s;    fy = by + s; break;       // left
    }
    canvas->fillRect(fx, fy, s, s, C_FLOW);
  }

  // 灵感 + 号（"got it" 时刻 44-48% 左 / 93-96% 右，金色 #FFE066）
  bool spark = leftSide ? (cycle >= 44 && cycle < 48) : (cycle >= 93 && cycle < 96);
  if (spark) {
    int px = leftSide ? ox + 6 * s : ox + 8 * s;  // 中心 x
    int py = oy - 7 * s;                          // y=-7 上方
    int h = s / 2;  // 0.6 高
    canvas->fillRect(px, py, s, h, C_NOTE);                    // 竖上
    canvas->fillRect(px, py + h, s, s, C_NOTE);                // 竖中
    canvas->fillRect(px, py + h + s, s, h, C_NOTE);            // 竖下
    canvas->fillRect(px - s, py + h, s, s, C_NOTE);            // 横左
    canvas->fillRect(px + s, py + h, s, s, C_NOTE);            // 横右
  }
}

// 通知 = 灯泡举手（clawd-notification.svg 精确复刻）
// 6 秒循环：右手举到 -3 → 灯泡 pop → 右手多举到 -4.5 → 放射线闪 8 次 → 放下
// 灯泡玻璃罩由多层 rect 组成（描边橙/主体黄/暗橙/高光/灯丝/灯口）
void drawNotificationBubble(int ox, int oy, uint8_t frame) {
  int s = g_scale;
  int cycle = frame % 60;  // 6s 循环 @100ms = 60 帧

  // 右手举高程度（0-3% idle → 10-16% 举到 -3 → 24-66% 用力 -4.5 → 76% 回 -3 → 80% 放下）
  int armLift = 0;
  bool bulbVisible = false;
  bool raysVisible = false;
  bool smileEyes = false;

  if (cycle >= 10 && cycle < 24) {
    armLift = 3 * s;   // -3px
    bulbVisible = (cycle >= 13);  // 13% 灯泡 pop
  } else if (cycle >= 24 && cycle < 66) {
    armLift = 4 * s + s / 2;  // -4.5px
    bulbVisible = true;
    raysVisible = true;
    smileEyes = (cycle >= 31 && cycle < 72);  // 微笑眼期
  } else if (cycle >= 76 && cycle < 80) {
    armLift = 3 * s;   // 回 -3
    bulbVisible = false;
  }

  // 身体右倾 + 左腿挤压（24-66% 用力期）
  bool straining = (cycle >= 24 && cycle < 66);

  // 画螃蟹（注意：灯泡在右手，右手在身体右侧）
  // 先画身体（带轻微右倾），再画举起的右手
  int tiltOffset = straining ? 2 : 0;  // 身体右倾约 3-4.5°
  drawCrabStand(g_crabX + tiltOffset, g_crabY, s);

  // 微笑眼（^^ polyline，灯泡 hold 期 31-72%）
  if (smileEyes) {
    // ^^ 眼睛用两条折线，每眼 = 3 点 polyline（3.5,9→4.5,8→5.5,9）
    for (int eye = 0; eye < 2; eye++) {
      int ex = g_crabX + (eye == 0 ? 4 : 10) * s;
      int ey = g_crabY + 8 * s;
      canvas->drawLine(ex - s, ey + s, ex, ey, C_BLACK);
      canvas->drawLine(ex, ey, ex + s, ey + s, C_BLACK);
      canvas->drawLine(ex - s, ey + s, ex, ey, C_BLACK);
      canvas->drawLine(ex, ey, ex + s, ey + s, C_BLACK);
    }
  }

  // 右手举起（右臂 rect x13 y9，translateY 上移）
  if (armLift > 0) {
    canvas->fillRect(g_crabX + 13 * s, g_crabY + 9 * s - armLift, 2 * s, 2 * s, C_CRAB);
  }

  // 灯泡（跟随右手，位置在右手上方）
  if (bulbVisible) {
    drawLightbulb(g_crabX + 13 * s, g_crabY + 9 * s - armLift - 5 * s, s, cycle);
  }

  // 放射线（灯泡 hold 期 8 次闪烁）
  if (raysVisible) {
    drawLightbulbRays(g_crabX + 13 * s, g_crabY + 9 * s - armLift - 5 * s, s, cycle);
  }
}

// 灯泡玻璃罩（clawd-notification.svg 的 .bulb 组，多色 rect 精确复刻）
// 灯泡 scale 约 0.24，坐标 x=4~28 y=2~32，锚点在右手上方
void drawLightbulb(int ox, int oy, int s, uint8_t cycle) {
  // 灯泡用原始网格坐标（4~28 x，2~32 y），scale 缩放到屏幕
  // 为简化，直接按原始网格 × s 绘制（灯泡本身尺寸约 24x30 格 × 0.24 scale ≈ 实际小灯泡）
  // 但这里 s=16，直接 ×16 会太大。灯泡在 SVG 里 scale(0.24)，所以实际 ≈ 每格 16*0.24≈4px
  int bs = 4;  // 灯泡专属缩放（0.24*16≈4）

  // 玻璃罩描边橙 #FFB000（16 个 rect）
  uint16_t edge = C_BULB_EDGE;
  canvas->fillRect(ox + 12*bs, oy + 2*bs, 8*bs, bs, edge);
  canvas->fillRect(ox + 10*bs, oy + 3*bs, 12*bs, bs, edge);
  canvas->fillRect(ox + 9*bs, oy + 4*bs, 14*bs, bs, edge);
  canvas->fillRect(ox + 8*bs, oy + 5*bs, 16*bs, bs, edge);
  canvas->fillRect(ox + 7*bs, oy + 6*bs, 18*bs, bs, edge);
  canvas->fillRect(ox + 6*bs, oy + 7*bs, 20*bs, bs, edge);
  canvas->fillRect(ox + 5*bs, oy + 8*bs, 22*bs, 2*bs, edge);
  canvas->fillRect(ox + 4*bs, oy + 10*bs, 24*bs, 7*bs, edge);
  canvas->fillRect(ox + 5*bs, oy + 17*bs, 22*bs, 2*bs, edge);
  canvas->fillRect(ox + 6*bs, oy + 19*bs, 20*bs, bs, edge);
  canvas->fillRect(ox + 7*bs, oy + 20*bs, 18*bs, bs, edge);
  canvas->fillRect(ox + 8*bs, oy + 21*bs, 16*bs, bs, edge);
  canvas->fillRect(ox + 9*bs, oy + 22*bs, 14*bs, bs, edge);
  canvas->fillRect(ox + 10*bs, oy + 23*bs, 12*bs, bs, edge);
  canvas->fillRect(ox + 12*bs, oy + 24*bs, 8*bs, 2*bs, edge);

  // 玻璃罩主体黄 #FFD400
  uint16_t main = C_BULB_MAIN;
  canvas->fillRect(ox + 13*bs, oy + 3*bs, 6*bs, bs, main);
  canvas->fillRect(ox + 11*bs, oy + 4*bs, 10*bs, bs, main);
  canvas->fillRect(ox + 10*bs, oy + 5*bs, 12*bs, bs, main);
  canvas->fillRect(ox + 9*bs, oy + 6*bs, 14*bs, bs, main);
  canvas->fillRect(ox + 8*bs, oy + 7*bs, 16*bs, bs, main);
  canvas->fillRect(ox + 7*bs, oy + 8*bs, 18*bs, 2*bs, main);
  canvas->fillRect(ox + 6*bs, oy + 10*bs, 20*bs, 7*bs, main);
  canvas->fillRect(ox + 7*bs, oy + 17*bs, 18*bs, 2*bs, main);
  canvas->fillRect(ox + 8*bs, oy + 19*bs, 16*bs, bs, main);
  canvas->fillRect(ox + 9*bs, oy + 20*bs, 14*bs, bs, main);
  canvas->fillRect(ox + 10*bs, oy + 21*bs, 12*bs, bs, main);
  canvas->fillRect(ox + 11*bs, oy + 22*bs, 10*bs, bs, main);
  canvas->fillRect(ox + 12*bs, oy + 23*bs, 8*bs, bs, main);
  canvas->fillRect(ox + 13*bs, oy + 24*bs, 6*bs, 2*bs, main);

  // 玻璃罩边缘暗橙 #E88900
  uint16_t dark = C_BULB_DARK;
  canvas->fillRect(ox + 21*bs, oy + 4*bs, 2*bs, bs, dark);
  canvas->fillRect(ox + 22*bs, oy + 5*bs, bs, 2*bs, dark);
  canvas->fillRect(ox + 24*bs, oy + 8*bs, bs, 4*bs, dark);
  canvas->fillRect(ox + 25*bs, oy + 10*bs, bs, 4*bs, dark);
  canvas->fillRect(ox + 23*bs, oy + 17*bs, 2*bs, bs, dark);
  canvas->fillRect(ox + 22*bs, oy + 19*bs, 2*bs, bs, dark);
  canvas->fillRect(ox + 20*bs, oy + 22*bs, 2*bs, bs, dark);
  canvas->fillRect(ox + 18*bs, oy + 24*bs, 2*bs, 2*bs, dark);
  canvas->fillRect(ox + 7*bs, oy + 8*bs, bs, 2*bs, dark);
  canvas->fillRect(ox + 6*bs, oy + 17*bs, bs, bs, dark);
  canvas->fillRect(ox + 8*bs, oy + 20*bs, bs, bs, dark);
  canvas->fillRect(ox + 10*bs, oy + 23*bs, bs, bs, dark);

  // 高光
  canvas->fillRect(ox + 13*bs, oy + 4*bs, 2*bs, bs, C_BULB_HI);
  canvas->fillRect(ox + 12*bs, oy + 5*bs, bs, 2*bs, C_BULB_HI2);
  canvas->fillRect(ox + 11*bs, oy + 7*bs, 2*bs, bs, C_BULB_HI);
  canvas->fillRect(ox + 10*bs, oy + 8*bs, bs, bs, C_BULB_HI2);
  canvas->fillRect(ox + 9*bs, oy + 10*bs, bs, 2*bs, C_BULB_HI2);

  // 灯丝（f-anim #C96E00 + fg-anim #E89500，亮起期 20-70%）
  bool lit = (cycle >= 12 && cycle < 42);  // 对应 20-70% 灯丝亮
  uint16_t f1 = lit ? C_FILAMENT : 0x6B4D;   // #555 熄灭
  uint16_t f2 = lit ? C_FILAMENT2 : 0x8410;  // #777 熄灭
  canvas->fillRect(ox + 13*bs, oy + 12*bs, 2*bs, bs, f1);
  canvas->fillRect(ox + 18*bs, oy + 12*bs, 2*bs, bs, f1);
  canvas->fillRect(ox + 13*bs, oy + 13*bs, bs, 3*bs, f1);
  canvas->fillRect(ox + 19*bs, oy + 13*bs, bs, 3*bs, f1);
  canvas->fillRect(ox + 14*bs, oy + 14*bs, bs, 2*bs, f2);
  canvas->fillRect(ox + 18*bs, oy + 14*bs, bs, 2*bs, f2);
  canvas->fillRect(ox + 15*bs, oy + 15*bs, 3*bs, bs, f1);
  canvas->fillRect(ox + 15*bs, oy + 16*bs, bs, 2*bs, f2);
  canvas->fillRect(ox + 17*bs, oy + 16*bs, bs, 2*bs, f2);
  canvas->fillRect(ox + 16*bs, oy + 18*bs, bs, 7*bs, f1);

  // 灯口（多层灰）
  canvas->fillRect(ox + 11*bs, oy + 25*bs, 10*bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 12*bs, oy + 26*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 13*bs, oy + 26*bs, 2*bs, bs, C_BASE_GREY);
  canvas->fillRect(ox + 15*bs, oy + 26*bs, 4*bs, bs, C_BASE_LITE);
  canvas->fillRect(ox + 19*bs, oy + 26*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 11*bs, oy + 27*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 12*bs, oy + 27*bs, 3*bs, bs, C_BASE_GREY);
  canvas->fillRect(ox + 15*bs, oy + 27*bs, 4*bs, bs, C_BASE_LITE);
  canvas->fillRect(ox + 19*bs, oy + 27*bs, bs, bs, C_BASE_GREY2);
  canvas->fillRect(ox + 20*bs, oy + 27*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 12*bs, oy + 28*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 13*bs, oy + 28*bs, 2*bs, bs, C_BASE_GREY);
  canvas->fillRect(ox + 15*bs, oy + 28*bs, 4*bs, bs, C_BASE_LITE);
  canvas->fillRect(ox + 19*bs, oy + 28*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 11*bs, oy + 29*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 12*bs, oy + 29*bs, 3*bs, bs, C_BASE_GREY);
  canvas->fillRect(ox + 15*bs, oy + 29*bs, 4*bs, bs, C_BASE_LITE);
  canvas->fillRect(ox + 19*bs, oy + 29*bs, bs, bs, C_BASE_GREY2);
  canvas->fillRect(ox + 20*bs, oy + 29*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 12*bs, oy + 30*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 13*bs, oy + 30*bs, 2*bs, bs, C_BASE_GREY);
  canvas->fillRect(ox + 15*bs, oy + 30*bs, 4*bs, bs, C_BASE_LITE);
  canvas->fillRect(ox + 19*bs, oy + 30*bs, bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 13*bs, oy + 31*bs, 6*bs, bs, C_BASE_DARK);
  canvas->fillRect(ox + 14*bs, oy + 32*bs, 4*bs, bs, C_BASE_DARK);
}

// 灯泡放射线（12 条 #FFFFFF，中心 (13.5, 0.5)，上下严格对称）
void drawLightbulbRays(int ox, int oy, int s, uint8_t cycle) {
  // rays 在 25-61% 期间 8 次闪烁，每次约 2%
  int phase = cycle % 6;  // 每 6 帧一个闪烁周期
  if (phase >= 2) return;  // 大部分时间不显示

  int bs = 4;
  uint16_t w = C_BULB_HI;
  // 主方向上（2 像素）
  canvas->fillRect(ox + 13*bs, oy - 5*bs, bs, bs, w);
  canvas->fillRect(ox + 13*bs, oy - 4*bs, bs, bs, w);
  // 主方向下（2 像素）
  canvas->fillRect(ox + 13*bs, oy + 4*bs, bs, bs, w);
  canvas->fillRect(ox + 13*bs, oy + 5*bs, bs, bs, w);
  // 主方向左（2 像素）
  canvas->fillRect(ox + 6*bs, oy, bs, bs, w);
  canvas->fillRect(ox + 7*bs, oy, bs, bs, w);
  // 主方向右（2 像素）
  canvas->fillRect(ox + 19*bs, oy, bs, bs, w);
  canvas->fillRect(ox + 20*bs, oy, bs, bs, w);
  // 对角 4 个单像素
  canvas->fillRect(ox + 9*bs, oy - 3*bs, bs, bs, w);
  canvas->fillRect(ox + 17*bs, oy - 3*bs, bs, bs, w);
  canvas->fillRect(ox + 9*bs, oy + 3*bs, bs, bs, w);
  canvas->fillRect(ox + 17*bs, oy + 3*bs, bs, bs, w);
}

// 睡觉 Zzz（像素 Z，三档大小）
void drawPixelZ(int ox, int oy, int scale, uint16_t color) {
  // 4x4 像素 Z
  drawRects((const CrabRect[]){
    {0,0,4,1},{2,1,1,1},{1,2,1,1},{0,3,4,1}
  }, 4, ox, oy, scale, color);
}

void drawSleepZ(int ox, int oy, uint8_t frame) {
  int zs = 2 + (frame % 3);
  canvas->setTextColor(C_GREY);
  canvas->setTextSize(zs);
  canvas->setCursor(ox, oy);
  canvas->print("Z");
  canvas->setTextSize(1);
}

// 杂耍球（clawd-working-juggling.svg 精确复刻）
// 三个球，每个球 = 大圆 r1.2 + 高光小圆 + 阴影小圆
// 球在抛物线轨道上（左手 2,10 → 弧顶 8,-1 → 右手 14,10），1.2s 循环
// Clawd juggle keyframes：0% (2,10) → 8% (4,4) → 18% (6,0) → 30% (8,-1)
//   → 42% (10,0) → 50% (14,10) → 58% (12,4) → 68% (10,0) → 80% (8,-1)
//   → 92% (4,4) → 100% (2,10)
void drawJuggleBalls(int ox, int oy, uint8_t frame) {
  const int R = 19, RHI = 7, RLO = 10;
  // 三个球相位差 40%（p1 0s / p2 -0.4s / p3 -0.8s）
  // 12 帧循环（1.2s @100ms）
  for (int i = 0; i < 3; i++) {
    int phase = (frame + i * 5) % 12;  // 5 帧 ≈ 40% 相位差
    // 抛物线关键帧插值（11 个关键点）
    // 用查表法：x/y 轨迹（0→11 关键帧）
    static const int trajX[12] = {2, 3, 4, 6, 8, 10, 14, 13, 12, 10, 8, 4};
    static const int trajY[12] = {10, 7, 4, 0, -1, 0, 10, 7, 4, 0, -1, 4};
    int gx = trajX[phase] * g_scale;
    int gy = trajY[phase] * g_scale;
    // 球颜色：红 FF5252 / 黄 FFC107 / 绿 4CAF50
    uint16_t base, hi, lo;
    if (i == 0)      { base = 0xF800; hi = 0xFC50; lo = 0xD165; }
    else if (i == 1) { base = 0xFFE0; hi = 0xFF10; lo = 0xFD00; }
    else             { base = 0x07E0; hi = 0x3C67; lo = 0x8630; }
    drawJuggleBall(ox + gx, oy + gy, R, RHI, RLO, base, hi, lo);
  }
}

// 单个杂耍球（主体 + 左上高光 + 右下阴影）
void drawJuggleBall(int cx, int cy, int r, int rhi, int rlo,
                    uint16_t base, uint16_t hi, uint16_t lo) {
  canvas->fillCircle(cx, cy, r, base);
  canvas->fillCircle(cx - 6, cy - 6, rhi, hi);
  canvas->fillCircle(cx + 5, cy + 6, rlo, lo);
}

// 四角星（attention / dizzy 用）
void drawStar(int cx, int cy, int r, uint16_t color) {
  canvas->fillTriangle(cx, cy - r, cx - r / 2, cy, cx + r / 2, cy, color);
  canvas->fillTriangle(cx, cy + r, cx - r / 2, cy, cx + r / 2, cy, color);
  canvas->fillTriangle(cx - r, cy, cx, cy - r / 2, cx, cy + r / 2, color);
  canvas->fillTriangle(cx + r, cy, cx, cy - r / 2, cx, cy + r / 2, color);
}

// ERROR 文本（#FF3B30 红色，闪烁 error-flash 0.8s）
void drawErrorText(int ox, int oy, uint8_t frame) {
  if (frame % 8 < 7) {  // 约 87% 时间显示，短暂消失模拟闪烁
    canvas->setTextColor(C_ERR_RED);
    canvas->setTextSize(2);
    canvas->setCursor(ox, oy);
    canvas->print("ERROR");
    canvas->setTextSize(1);
  }
}

// 冒烟（clawd-error.svg：3 团 smoke-puff 从头顶飘起）
// smoke-puff = 2x2 方块 #B0BEC5 + 上方 2x2 #CFD8DC，translate(7.5,6)→(7.5,-15) 上飘 + scale
void drawErrorSmoke(int ox, int oy, uint8_t frame) {
  int s = g_scale;
  // 三团烟，相位错开（sm1/sm2/sm3 延迟 0/1/2s），位置 translate(-2/0/2, 0)
  int offsets[3] = {-2 * s, 0, 2 * s};
  for (int i = 0; i < 3; i++) {
    int phase = (frame + i * 10) % 30;  // 3s 周期，30 帧
    if (phase >= 20) continue;          // 前 2/3 周期可见
    // 上飘：从 y=6 到 y=-15，scale 0.5→2
    int rise = (phase * 21) / 20;       // 0→21 格上飘
    int cx = ox + 7 * s + offsets[i];
    int cy = oy + 6 * s - rise;
    int sz = s + (phase * s) / 20;      // scale 1→2
    canvas->fillRect(cx - sz, cy - sz, 2 * sz, 2 * sz, C_SMOKE_B);
    canvas->fillRect(cx - sz, cy - 2 * sz, 2 * sz, 2 * sz, C_SMOKE_A);
  }
}

// 斜 X 眼（error：rotate ±45° 的斜杠，中心 (3.3,13.1) 和 (10.3,13.1)）
void drawErrorXEyes(int ox, int oy, int scale) {
  // 每个 X = 两条相交斜线，粗 0.6*scale ≈ 10px，长 2.2*scale ≈ 35px
  // 左眼中心 (3.3, 13.1)，右眼中心 (10.3, 13.1)
  int lx = ox + 53;  // 3.3*16
  int rx = ox + 165; // 10.3*16
  int cy = oy + 210; // 13.1*16
  int half = 18;     // 2.2*16/2 ≈ 17.6
  int thick = 10;    // 0.6*16 ≈ 9.6
  for (int side = 0; side < 2; side++) {
    int cx = (side == 0) ? lx : rx;
    // 斜杠 1（\ 方向，45°）
    canvas->fillTriangle(cx - half, cy - half, cx - half + thick, cy - half, cx + half, cy + half, C_BLACK);
    canvas->fillTriangle(cx + half, cy + half, cx + half - thick, cy + half, cx - half, cy - half, C_BLACK);
    // 斜杠 2（/ 方向，-45°）
    canvas->fillTriangle(cx - half, cy + half, cx - half + thick, cy + half, cx + half, cy - half, C_BLACK);
    canvas->fillTriangle(cx + half, cy - half, cx + half - thick, cy - half, cx - half, cy + half, C_BLACK);
  }
}

// 打哈欠的嘴（clawd-idle-yawn.svg：x6 y10 w3 h2 黑）
void drawYawnMouth(int ox, int oy, int scale) {
  canvas->fillRect(ox + 6 * scale, oy + 10 * scale, 3 * scale, 2 * scale, C_BLACK);
}

// 打哈欠眼泪（clawd-idle-yawn.svg：x3.5 y10 w1 h1 #40C4FF）
void drawYawnTear(int ox, int oy, int scale) {
  canvas->fillRect(ox + 4 * scale, oy + 10 * scale, scale, scale, C_BLUE_BIT);
}

// 耳机（clawd-headphones-groove.svg 精确复刻）
// 头带 16 段阶梯 + 左右耳罩三层，坐标来自 SVG（scale 网格）
void drawHeadphones(int ox, int oy, int scale) {
  int s = scale;
  // 头带（#1D5C83，中间横条 + 两侧阶梯下降）
  canvas->fillRect(ox + 78, oy + 46, 81, 12, C_HP_DARK);   // x4.9 y2.85 w5.05 h0.75
  // 头带阶梯（左右对称，逐段下降）
  canvas->fillRect(ox + 71, oy + 47, 12, 12, C_HP_DARK);   // x4.46 y2.93
  canvas->fillRect(ox + 155, oy + 47, 12, 12, C_HP_DARK);  // x9.66 y2.93
  canvas->fillRect(ox + 64, oy + 50, 12, 12, C_HP_DARK);   // x4.03 y3.1
  canvas->fillRect(ox + 162, oy + 49, 12, 12, C_HP_DARK);  // x10.11 y3.09
  canvas->fillRect(ox + 57, oy + 53, 12, 12, C_HP_DARK);   // x3.59 y3.34
  canvas->fillRect(ox + 169, oy + 53, 12, 12, C_HP_DARK);  // x10.57 y3.33
  canvas->fillRect(ox + 50, oy + 58, 12, 12, C_HP_DARK);   // x3.15 y3.63
  canvas->fillRect(ox + 176, oy + 58, 12, 12, C_HP_DARK);  // x11.02 y3.61
  canvas->fillRect(ox + 43, oy + 64, 12, 12, C_HP_DARK);   // x2.71 y3.98
  canvas->fillRect(ox + 184, oy + 63, 12, 12, C_HP_DARK);  // x11.48 y3.96
  canvas->fillRect(ox + 36, oy + 70, 12, 12, C_HP_DARK);   // x2.28 y4.37
  canvas->fillRect(ox + 191, oy + 69, 12, 12, C_HP_DARK);  // x11.94 y4.34
  canvas->fillRect(ox + 29, oy + 77, 12, 12, C_HP_DARK);   // x1.84 y4.82
  canvas->fillRect(ox + 198, oy + 76, 12, 12, C_HP_DARK);  // x12.39 y4.78
  canvas->fillRect(ox + 22, oy + 85, 12, 12, C_HP_DARK);   // x1.4 y5.3
  canvas->fillRect(ox + 206, oy + 84, 12, 12, C_HP_DARK);  // x12.85 y5.25
  // 左耳罩（三层：#1D5C83 / #256891 / #2E7AA8）
  canvas->fillRect(ox + 3,  oy + 112, 10, 38, C_HP_DARK);   // x0.2 y7 w0.6 h2.4
  canvas->fillRect(ox + 13, oy + 104, 10, 52, C_HP_MID);    // x0.8 y6.5 w0.6 h3.25
  canvas->fillRect(ox + 22, oy + 96, 10, 65, C_HP_LIGHT);   // x1.4 y6 w0.6 h4.05
  // 右耳罩（三层）
  canvas->fillRect(ox + 227, oy + 112, 10, 38, C_HP_DARK);  // x14.2 y7
  canvas->fillRect(ox + 218, oy + 104, 10, 52, C_HP_MID);   // x13.6 y6.5
  canvas->fillRect(ox + 208, oy + 96, 10, 65, C_HP_LIGHT);  // x13 y6
}

// 音符（#FFE066，music-note def：3x4 像素，锚点 translate(-5,4) 或 (15,4)）
void drawMusicNote(int ox, int oy, int scale) {
  int s = scale;
  canvas->fillRect(ox,        oy + 2 * s, s, s, C_NOTE);
  canvas->fillRect(ox + s,    oy,        s, 3 * s, C_NOTE);
  canvas->fillRect(ox + 2 * s, oy,       s, s, C_NOTE);
}

// 扫把（clawd-working-sweeping.svg 精确复刻）
// 注意：整个角色 scale(-1,1) 镜像（面向左），扫把在右手侧
void drawBroom(int ox, int oy, int scale) {
  int s = scale;
  // 扫把杆（#795548，x13.5 y11 w1 h3.5）
  canvas->fillRect(ox + 216, oy + 176, 16, 56, C_BROWN);
  // 扫把头（#FFC107，x12 y14.5 w4 h1.5）
  canvas->fillRect(ox + 192, oy + 232, 64, 24, C_AMBER);
  // 鬃毛纹理（#C99700，四条竖线）
  canvas->fillRect(ox + 200, oy + 238, 6, 13, C_BRISTLE);
  canvas->fillRect(ox + 211, oy + 237, 5, 14, C_BRISTLE);
  canvas->fillRect(ox + 221, oy + 238, 6, 13, C_BRISTLE);
  canvas->fillRect(ox + 232, oy + 237, 5, 14, C_BRISTLE);
}

// 箱子/背包（clawd-working-carrying.svg 精确复刻）
void drawBox(int ox, int oy, int scale) {
  int s = scale;
  // 背包主体（#5C9CE6）
  canvas->fillRect(ox + 208, oy + 112, 64, 96, C_BOX_BLUE);   // x13 y7 w4 h6
  canvas->fillRect(ox + 192, oy + 128, 80, 64, C_BOX_BLUE);   // x12 y8 w5 h4
  // 深色分块（#3D7AC7）
  canvas->fillRect(ox + 208, oy + 112, 64, 32, C_BOX_DARK);   // 顶部
  canvas->fillRect(ox + 208, oy + 160, 64, 16, C_BOX_DARK);   // 中部横条
  canvas->fillRect(ox + 208, oy + 192, 64, 16, C_BOX_DEEP);   // 底部（#2D5FA5）
  // 标签（#FFD54F）
  canvas->fillRect(ox + 240, oy + 144, 16, 16, C_TAG_YEL);    // x15 y9
  // 右背带（#3D7AC7，x13 y7 w1 h4）
  canvas->fillRect(ox + 208, oy + 112, 16, 64, C_BOX_DARK);
  // 左臂（伸出去抱箱，x0 y9 w3 h2 —— carrying 专用，比标准臂宽）
  canvas->fillRect(ox + 0, oy + 144, 48, 32, C_CRAB);
  // 安全帽（cap-sway，rotate(-15,6,6.5) 后）
  // 帽檐（#5C9CE6 x1 y4.5 w7 h2）
  canvas->fillRect(ox + 16, oy + 72, 112, 32, C_BOX_BLUE);
  // 帽檐深边（#3D7AC7 x-1 y5.5 w4 h1）
  canvas->fillRect(ox - 16, oy + 88, 64, 16, C_BOX_DARK);
  // 帽徽（#FFD54F x4 y4.5 w1 h1）
  canvas->fillRect(ox + 64, oy + 72, 16, 16, C_TAG_YEL);
}

// 电脑屏幕 + 键盘（clawd-working-typing.svg 精确复刻）
// 屏幕 transform=translate(1.25,0)，键盘 transform=translate(-0.5,11.8)
void drawComputerScreen(int ox, int oy, int scale) {
  int s = scale;
  // === 迷你屏幕（translate 1.25,0）===
  // 屏幕主体 #1E1E2E，x-0.5 y-6 w13.5 h10.5 → 换算后 x0.75 y-6
  canvas->fillRect(ox + 12, oy - 96, 216, 168, C_SCR_BG);
  // 标题栏 #2D2D3D，x0.75 y-6 w13.5 h1.2
  canvas->fillRect(ox + 12, oy - 96, 216, 19, C_SCR_BAR);
  // 三个圆点（红黄绿）
  canvas->fillRect(ox + 25, oy - 90, 8, 6, C_SCR_RED);    // x1.55 y-5.6
  canvas->fillRect(ox + 39, oy - 90, 8, 6, C_SCR_YEL);    // x2.45
  canvas->fillRect(ox + 54, oy - 90, 8, 6, C_SCR_GRN);    // x3.35
  // 代码行（#4CAF50 / #40C4FF / #FFC107）
  canvas->fillRect(ox + 28, oy - 56, 80, 11, C_SCR_CODE);  // cl1 x1.75 y-3.5 w5 h0.7
  canvas->fillRect(ox + 52, oy - 29, 128, 11, C_SCR_CODE); // cl2 x3.25 y-1.8 w8
  canvas->fillRect(ox + 52, oy - 2, 72, 11, C_BLUE_BIT);   // cl3 x3.25 y-0.1 w4.5
  canvas->fillRect(ox + 28, oy + 26, 32, 11, C_AMBER);     // cl4 x1.75 y1.6 w2
  // === 键盘（translate -0.5,11.8）===
  // 键盘底 #455A64，x-0.5 y11.8 w16 h3.2
  canvas->fillRect(ox - 8, oy + 189, 256, 51, C_KEY_BG);
  // 第一行键帽（y0.4）
  canvas->fillRect(ox + 0,  oy + 195, 16, 11, C_KEY_CAP);   // x0 y12.2
  canvas->fillRect(ox + 21, oy + 195, 16, 11, C_KEY_CAP);   // x1.3
  canvas->fillRect(ox + 48, oy + 195, 96, 11, C_KEY_CAP);   // x3 空格
  canvas->fillRect(ox + 155,oy + 195, 16, 11, C_KEY_CAP);   // x9.7
  canvas->fillRect(ox + 176,oy + 195, 16, 11, C_KEY_CAP);   // x11
  canvas->fillRect(ox + 197,oy + 195, 16, 11, C_KEY_CAP);   // x12.3
  canvas->fillRect(ox + 218,oy + 195, 21, 11, C_KEY_CAP);   // x13.6 w1.3
  // 第二行（y13.1）
  canvas->fillRect(ox + 5,  oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 24, oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 43, oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 62, oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 82, oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 101,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 120,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 139,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 158,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 178,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 197,oy + 210, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 216,oy + 210, 14, 11, C_KEY_CAP);
  // 第三行（y14.0）
  canvas->fillRect(ox + 0,  oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 19, oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 38, oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 58, oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 77, oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 96, oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 115,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 134,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 154,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 173,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 192,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 211,oy + 224, 14, 11, C_KEY_CAP);
  canvas->fillRect(ox + 230,oy + 224, 10, 11, C_KEY_CAP);
  // 按键高亮（#B0BEC5）
  canvas->fillRect(ox + 62, oy + 210, 14, 11, C_KEY_HL);   // kf1
  canvas->fillRect(ox + 139,oy + 210, 14, 11, C_KEY_HL);   // kf2
  canvas->fillRect(ox + 38, oy + 224, 14, 11, C_KEY_HL);   // kf3
  canvas->fillRect(ox + 115,oy + 224, 14, 11, C_KEY_HL);   // kf4
  canvas->fillRect(ox + 178,oy + 210, 14, 11, C_KEY_HL);   // kf5
  canvas->fillRect(ox + 48, oy + 195, 96, 11, C_KEY_HL);   // kf6 空格
}

// 建筑/铁砧 + 锤子 + 安全帽（clawd-working-building.svg 精确复刻）
void drawBuilding(int ox, int oy, int scale) {
  int s = scale;
  // === 铁砧（translate 17,13）===
  canvas->fillRect(ox + 272, oy + 240, 80, 16, C_ANVIL_A);   // x17 y15 w5 h1
  canvas->fillRect(ox + 288, oy + 208, 48, 32, C_ANVIL_B);   // x18 y13 w3 h2
  canvas->fillRect(ox + 296, oy + 200, 32, 16, 0xF800);      // x18.5 y12.5 w2 h1 热红
  // 铁砧阴影（x16 y15 w7 h1）
  canvas->fillRect(ox + 256, oy + 240, 112, 16, 0x0000);
  // === 安全帽（helmet translate(0.5,1) scale(0.7)，已按 0.7 缩放换算）===
  // 换算公式：px = (0.5 + x*0.7)*16, py = (1 + y*0.7)*16, pw = w*0.7*16
  // 主色 #EFA74A
  canvas->fillRect(ox + 86, oy + 27, 67, 11, C_HELM_A);      // x7 y0 w6 h1
  canvas->fillRect(ox + 86, oy + 38, 67, 11, C_HELM_A);      // x7 y1 w6 h1
  canvas->fillRect(ox + 165,oy + 38, 22, 11, C_HELM_A);      // x14 y1 w2 h1
  canvas->fillRect(ox + 30, oy + 50, 34, 11, C_HELM_A);      // x2 y2 w3 h1
  canvas->fillRect(ox + 86, oy + 50, 22, 11, C_HELM_A);      // x7 y2 w2
  canvas->fillRect(ox + 131,oy + 50, 22, 11, C_HELM_A);      // x11 y2 w2
  canvas->fillRect(ox + 165,oy + 50, 45, 11, C_HELM_A);      // x14 y2 w4
  canvas->fillRect(ox + 30, oy + 61, 34, 11, C_HELM_A);      // x2 y3 w3
  canvas->fillRect(ox + 86, oy + 61, 11, 11, C_HELM_A);      // x7 y3
  canvas->fillRect(ox + 165,oy + 61, 45, 11, C_HELM_A);      // x14 y3 w4
  canvas->fillRect(ox + 19, oy + 72, 45, 11, C_HELM_A);      // x1 y4 w4
  canvas->fillRect(ox + 86, oy + 72, 11, 11, C_HELM_A);      // x7 y4
  canvas->fillRect(ox + 165,oy + 72, 56, 11, C_HELM_A);      // x14 y4 w5
  canvas->fillRect(ox + 19, oy + 83, 45, 11, C_HELM_A);      // x1 y5 w4
  canvas->fillRect(ox + 86, oy + 83, 11, 11, C_HELM_A);      // x7 y5
  canvas->fillRect(ox + 142,oy + 83, 11, 11, C_HELM_A);      // x12 y5
  canvas->fillRect(ox + 165,oy + 83, 56, 11, C_HELM_A);      // x14 y5 w5
  canvas->fillRect(ox + 19, oy + 94, 45, 11, C_HELM_A);      // x1 y6 w4
  canvas->fillRect(ox + 97, oy + 94, 11, 11, C_HELM_A);      // x8 y6
  canvas->fillRect(ox + 131,oy + 94, 11, 11, C_HELM_A);      // x11 y6
  canvas->fillRect(ox + 165,oy + 94, 56, 11, C_HELM_A);      // x14 y6 w5
  canvas->fillRect(ox + 19, oy + 105,11, 11, C_HELM_A);      // x1 y7
  canvas->fillRect(ox + 8,  oy + 128,224, 11, C_HELM_A);     // x0 y9 w20 h1 帽底
  // 深色 #B7782E
  canvas->fillRect(ox + 75, oy + 38, 11, 11, C_HELM_B);      // x6 y1
  canvas->fillRect(ox + 153,oy + 38, 11, 11, C_HELM_B);      // x13 y1
  canvas->fillRect(ox + 75, oy + 50, 11, 11, C_HELM_B);      // x6 y2
  canvas->fillRect(ox + 109,oy + 50, 22, 11, C_HELM_B);      // x9 y2 w2
  canvas->fillRect(ox + 153,oy + 50, 11, 11, C_HELM_B);      // x13 y2
  canvas->fillRect(ox + 75, oy + 61, 11, 11, C_HELM_B);      // x6 y3
  canvas->fillRect(ox + 97, oy + 61, 45, 11, C_HELM_B);      // x8 y3 w4
  canvas->fillRect(ox + 153,oy + 61, 11, 11, C_HELM_B);      // x13 y3
  canvas->fillRect(ox + 75, oy + 72, 11, 11, C_HELM_B);      // x6 y4
  canvas->fillRect(ox + 97, oy + 72, 45, 11, C_HELM_B);      // x8 y4 w4
  canvas->fillRect(ox + 153,oy + 72, 11, 11, C_HELM_B);      // x13 y4
  canvas->fillRect(ox + 75, oy + 83, 11, 11, C_HELM_B);      // x6 y5
  canvas->fillRect(ox + 109,oy + 83, 22, 11, C_HELM_B);      // x9 y5 w2
  canvas->fillRect(ox + 153,oy + 83, 11, 11, C_HELM_B);      // x13 y5
  canvas->fillRect(ox + 75, oy + 94, 11, 11, C_HELM_B);      // x6 y6
  canvas->fillRect(ox + 109,oy + 94, 22, 11, C_HELM_B);      // x9 y6 w2
  canvas->fillRect(ox + 153,oy + 94, 11, 11, C_HELM_B);      // x13 y6
  canvas->fillRect(ox + 86, oy + 105,11, 11, C_HELM_B);      // x7 y7
  canvas->fillRect(ox + 142,oy + 105,11, 11, C_HELM_B);      // x12 y7
  canvas->fillRect(ox + 19, oy + 116,202, 11, C_HELM_B);     // x1 y8 w18 h1
  // 浅色 #FAB253
  canvas->fillRect(ox + 64, oy + 38, 11, 11, C_HELM_C);      // x5 y1
  canvas->fillRect(ox + 64, oy + 50, 11, 11, C_HELM_C);      // x5 y2
  canvas->fillRect(ox + 64, oy + 61, 11, 11, C_HELM_C);      // x5 y3
  canvas->fillRect(ox + 142,oy + 61, 11, 11, C_HELM_C);      // x12 y3
  canvas->fillRect(ox + 64, oy + 72, 11, 11, C_HELM_C);      // x5 y4
  canvas->fillRect(ox + 142,oy + 72, 11, 11, C_HELM_C);      // x12 y4
  canvas->fillRect(ox + 64, oy + 83, 11, 11, C_HELM_C);      // x5 y5
  canvas->fillRect(ox + 97, oy + 83, 11, 11, C_HELM_C);      // x8 y5
  canvas->fillRect(ox + 131,oy + 83, 11, 11, C_HELM_C);      // x11 y5
  canvas->fillRect(ox + 64, oy + 94, 11, 11, C_HELM_C);      // x5 y6
  canvas->fillRect(ox + 86, oy + 94, 11, 11, C_HELM_C);      // x7 y6
  canvas->fillRect(ox + 142,oy + 94, 11, 11, C_HELM_C);      // x12 y6
  canvas->fillRect(ox + 30, oy + 105,56, 11, C_HELM_C);      // x2 y7 w5
  canvas->fillRect(ox + 97, oy + 105,45, 11, C_HELM_C);      // x8 y7 w4
  canvas->fillRect(ox + 153,oy + 105,67, 11, C_HELM_C);      // x13 y7 w6
  // === 锤子（arm-hammer：右手）===
  // 锤柄 #795548 x13.5 y4 w1 h6
  canvas->fillRect(ox + 216, oy + 64, 16, 96, C_BROWN);
  // 锤头 #9E9E9E x12.5 y3 w3 h2
  canvas->fillRect(ox + 200, oy + 48, 48, 32, C_HAMMER);
}

// 晕眩（clawd-dizzy.svg 精确复刻）
// 星星（三颗 #FFE066 四角星）沿椭圆轨道 cx=7.5 cy=2 rx=4 ry=1.5 顺时针转（6s）
// 蓝点（三颗 #88B8E0）贴脸闪烁（各自小椭圆轨道 + opacity 闪烁，周期 1.4/1.7/1.9s）
void drawDizzyStars(int ox, int oy, uint8_t frame) {
  int s = 16;
  // 三颗星，相位错开 0/-2/-4s（6s 周期 = 60 帧，错 20 帧）
  for (int i = 0; i < 3; i++) {
    int ph = (frame + i * 20) % 60;  // 相位错开 2s
    // 椭圆轨道顺时针（12→3→6→9→12），用正弦参数化
    // 角度 θ = ph/60 * 2π，从 12 点方向顺时针
    float ang = ph * 2.0f * PI / 60.0f;
    // 椭圆：cx=7.5, cy=2, rx=4, ry=1.5
    float sx = 7.5f + 4.0f * sinf(ang);   // 顺时针：sin 驱动 x
    float sy = 2.0f - 1.5f * cosf(ang);   // cos 驱动 y（顶部为负）
    // 后方缩（6 点方向 scale 0.75，透明度 0.6）
    int starScale = s;
    if (fabsf(sinf(ang)) < 0.3f && cosf(ang) > 0.5f) starScale = s * 3 / 4;  // 6点方向缩小
    drawStar5(ox + (int)(sx * s), oy + (int)(sy * s), starScale, C_STAR);
  }
  // 蓝点（三颗，各自小椭圆轨道 + 闪烁）
  // blue-1 center(4,5) rx0.4 ry0.25 周期 1.4s；blue-2 center(11,5)；blue-3 center(7.5,4)
  struct BlueDot { float cx, cy, rx, ry; int period; };
  BlueDot blues[3] = {
    {4.0f, 5.0f, 0.4f, 0.25f, 14},   // 1.4s
    {11.0f, 5.0f, 0.4f, 0.25f, 17},  // 1.7s
    {7.5f, 4.0f, 0.4f, 0.25f, 19},   // 1.9s
  };
  for (int i = 0; i < 3; i++) {
    int ph = (frame + i * 6) % blues[i].period;
    // opacity 0→1→0 闪烁（30%~60% 最亮）
    if (ph < blues[i].period * 3 / 10 || ph > blues[i].period * 9 / 10) continue;
    float ang = (float)(ph - blues[i].period * 3 / 10) / (blues[i].period * 6 / 10) * 2.0f * PI;
    float bx = blues[i].cx + blues[i].rx * cosf(ang);
    float by = blues[i].cy + blues[i].ry * sinf(ang);
    canvas->fillRect(ox + (int)(bx * s) - 4, oy + (int)(by * s) - 4, 8, 8, C_SKY);
  }
}

// 5 像素四角星（用于 dizzy，精确复刻 SVG 十字星形）
void drawStar5(int cx, int cy, int s, uint16_t color) {
  // 十字：上、左、中、右、下 各一个 s/2 方块（0.5 单位 → s/2 像素）
  int h = s / 2;
  canvas->fillRect(cx - h/2, cy - h - h/2, h, h, color);   // 上
  canvas->fillRect(cx - h - h/2, cy - h/2, h, h, color);   // 左
  canvas->fillRect(cx - h/2, cy - h/2, h, h, color);       // 中心
  canvas->fillRect(cx + h/2, cy - h/2, h, h, color);       // 右
  canvas->fillRect(cx - h/2, cy + h/2, h, h, color);       // 下
}

// 像素 sparkle（clawd-happy.svg 的 px-sparkle def：中心 1x1 + 外十字 4 臂）
void drawPixelSparkle(int cx, int cy, int r, uint16_t color) {
  // 中心像素
  canvas->fillRect(cx - r, cy - r, r * 2, r * 2, color);
  // 外十字 4 臂（上/下/左/右）
  canvas->fillRect(cx - r, cy - r * 3, r * 2, r * 2, color);
  canvas->fillRect(cx - r, cy + r, r * 2, r * 2, color);
  canvas->fillRect(cx - r * 3, cy - r, r * 2, r * 2, color);
  canvas->fillRect(cx + r, cy - r, r * 2, r * 2, color);
}

// ============================================================
// 状态渲染
// ============================================================

void flushCanvasFast() {
  uint16_t *fb = canvas->getFramebuffer();
  if (!fb) return;
  if ((displayRotation & 3U) == 0) {
    gfx->writeAddrWindow(0, 0, LCD_WIDTH, LCD_HEIGHT);
    bus->writePixels(fb, (uint32_t)LCD_WIDTH * LCD_HEIGHT);
    return;
  }
  // Reuse the rectangle path for a full-frame software rotation. The canvas
  // stays in logical coordinates, which keeps host deltas and local rendering
  // identical across all orientations.
  flushCanvasRect(0, 0, LCD_WIDTH, LCD_HEIGHT);
}

// Host-rendered delta frames only change a subset of pixels in the packet
// rectangle. The dirty span table lets the display update only those rows.
static void flushFrameDirtySpans() {
  if (frameRectW == 0 || frameRectH == 0) return;
  uint16_t row = 0;
  while (row < frameRectH) {
    if (frameDirtyMinX[row] >= frameRectW) {
      row++;
      continue;
    }
    const uint16_t groupStart = row;
    uint16_t groupMin = frameDirtyMinX[row];
    uint16_t groupMax = frameDirtyMaxX[row];
    uint32_t sumArea = (uint32_t)groupMax - groupMin + 1U;
    row++;
    while (row < frameRectH && frameDirtyMinX[row] < frameRectW) {
      const uint16_t nextMin = frameDirtyMinX[row];
      const uint16_t nextMax = frameDirtyMaxX[row];
      const uint16_t nextGroupMin = min(groupMin, nextMin);
      const uint16_t nextGroupMax = max(groupMax, nextMax);
      const uint32_t nextSumArea = sumArea + ((uint32_t)nextMax - nextMin + 1U);
      const uint32_t mergedArea = (uint32_t)(nextGroupMax - nextGroupMin + 1U)
        * (uint32_t)(row - groupStart + 1U);
      // Merge rows when the bounding rectangle does not add much blank area.
      if (mergedArea > nextSumArea + 128U && mergedArea > nextSumArea * 5U / 4U) break;
      groupMin = nextGroupMin;
      groupMax = nextGroupMax;
      sumArea = nextSumArea;
      row++;
    }
    frameDirtyGroupCount++;
    flushCanvasRect(frameRectX + groupMin, frameRectY + groupStart,
      groupMax - groupMin + 1, row - groupStart);
  }
}

static void flushCanvasRect(uint16_t logicalX, uint16_t logicalY,
                            uint16_t logicalWidth, uint16_t logicalHeight) {
  uint16_t *fb = canvas->getFramebuffer();
  if (!fb || logicalWidth == 0 || logicalHeight == 0) return;
  if (logicalX >= LCD_WIDTH || logicalY >= LCD_HEIGHT) return;
  if (logicalWidth > LCD_WIDTH - logicalX) logicalWidth = LCD_WIDTH - logicalX;
  if (logicalHeight > LCD_HEIGHT - logicalY) logicalHeight = LCD_HEIGHT - logicalY;

  // Map a logical source rectangle to the physical panel. For 90-degree
  // rotations, the rectangle dimensions swap.
  uint16_t x = logicalX;
  uint16_t y = logicalY;
  uint16_t width = logicalWidth;
  uint16_t height = logicalHeight;
  switch (displayRotation & 3U) {
    case 1:
      x = LCD_WIDTH - logicalY - logicalHeight;
      y = logicalX;
      width = logicalHeight;
      height = logicalWidth;
      break;
    case 2:
      x = LCD_WIDTH - logicalX - logicalWidth;
      y = LCD_HEIGHT - logicalY - logicalHeight;
      width = logicalWidth;
      height = logicalHeight;
      break;
    case 3:
      x = logicalY;
      y = LCD_HEIGHT - logicalX - logicalWidth;
      width = logicalHeight;
      height = logicalWidth;
      break;
    default:
      break;
  }

  // CO5300 requires the address window to start on an even coordinate and end
  // on an odd coordinate. The Waveshare LVGL driver applies the same rounding
  // callback. Without it, a narrow dirty rectangle can make the panel's GRAM
  // cursor wrap into the next line, producing a one-frame diagonal shear.
  uint16_t x2 = x + width - 1;
  uint16_t y2 = y + height - 1;
  x &= 0xfffeU;
  y &= 0xfffeU;
  x2 |= 1U;
  y2 |= 1U;
  if (x2 >= LCD_WIDTH) x2 = LCD_WIDTH - 1;
  if (y2 >= LCD_HEIGHT) y2 = LCD_HEIGHT - 1;
  width = x2 - x + 1;
  height = y2 - y + 1;
  const size_t pixels = (size_t)width * height;

  if (!frameRectFlushBuffer) {
    frameRectFlushBuffer = (uint16_t *)heap_caps_malloc(
      (size_t)LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (frameRectFlushBuffer) {
    if ((displayRotation & 3U) == 0) {
      for (uint16_t row = 0; row < height; row++) {
        memcpy(frameRectFlushBuffer + (size_t)row * width,
          fb + (uint32_t)(y + row) * LCD_WIDTH + x,
          (size_t)width * sizeof(uint16_t));
      }
    } else {
      // The aligned physical window may include one extra row or column.
      // Reproject every output pixel from the logical canvas so those pixels
      // are always correct and never inherit stale data.
      for (uint16_t row = 0; row < height; row++) {
        for (uint16_t col = 0; col < width; col++) {
          const int16_t px = x + col;
          const int16_t py = y + row;
          int16_t lx = px;
          int16_t ly = py;
          switch (displayRotation & 3U) {
            case 1: lx = py; ly = LCD_HEIGHT - 1 - px; break;
            case 2: lx = LCD_WIDTH - 1 - px; ly = LCD_HEIGHT - 1 - py; break;
            case 3: lx = LCD_WIDTH - 1 - py; ly = px; break;
            default: break;
          }
          frameRectFlushBuffer[(size_t)row * width + col] =
            (lx >= 0 && lx < LCD_WIDTH && ly >= 0 && ly < LCD_HEIGHT)
              ? fb[(size_t)ly * LCD_WIDTH + lx] : C_BLACK;
        }
      }
    }
    gfx->writeAddrWindow(x, y, width, height);
    bus->writePixels(frameRectFlushBuffer, pixels);
    return;
  }

  // Fallback for boards without enough PSRAM. Rotation still works by
  // allocating a small temporary row-sized buffer.
  static uint16_t fallbackRow[LCD_WIDTH];
  for (uint16_t row = 0; row < height; row++) {
    for (uint16_t col = 0; col < width; col++) {
      const int16_t px = x + col;
      const int16_t py = y + row;
      int16_t lx = px;
      int16_t ly = py;
      switch (displayRotation & 3U) {
        case 1: lx = py; ly = LCD_HEIGHT - 1 - px; break;
        case 2: lx = LCD_WIDTH - 1 - px; ly = LCD_HEIGHT - 1 - py; break;
        case 3: lx = LCD_WIDTH - 1 - py; ly = px; break;
        default: break;
      }
      fallbackRow[col] = (lx >= 0 && lx < LCD_WIDTH && ly >= 0 && ly < LCD_HEIGHT)
        ? fb[(size_t)ly * LCD_WIDTH + lx] : C_BLACK;
    }
    gfx->writeAddrWindow(x, y + row, width, 1);
    bus->writePixels(fallbackRow, width);
  }
}

void renderState(PetState st, uint8_t frame) {
  g_crabX = (LCD_WIDTH - g_crabW) / 2;
  g_crabY = (LCD_HEIGHT - g_crabH) / 2;

  canvas->fillScreen(C_BLACK);

  // 状态素材存在时完全采用原版 GIF，保留原版所有附加物、形变和动画时序。
  // 没有 GIF 的过渡态继续走旧绘制器，后续可用 SVG 离线帧补齐。
  if (renderResourceState(st)) return;

  switch (st) {
    case ST_IDLE: {
      // Clawd breathe：3.2s 周期，scale(1,1)→scale(1.02,0.98) 平滑呼吸
      int cyc = frame % 32;  // 3.2s @100ms = 32 帧
      // 用正弦近似：0→峰值(1.02,0.98)→0
      float phase = sinf(cyc * PI / 16.0f);  // 半周期
      float sx = 1.0f + 0.02f * phase;
      float sy = 1.0f - 0.02f * phase;
      drawCrabStandBreathe(g_crabX, g_crabY, g_scale, sx, sy);
      // 眨眼：4s 周期，5% 时刻 scaleY(0.1)
      if (frame % 40 == 2) {
        // 闭眼：用 C_CRAB 覆盖眼睛
        drawRects(CRAB_EYES, N_EYES, g_crabX, g_crabY, g_scale, C_CRAB);
        // 画一条细线眼
        canvas->fillRect(g_crabX + 4 * g_scale, g_crabY + 9 * g_scale, g_scale, g_scale / 4, C_BLACK);
        canvas->fillRect(g_crabX + 10 * g_scale, g_crabY + 9 * g_scale, g_scale, g_scale / 4, C_BLACK);
      }
      break;
    }
    case ST_THINKING: {
      drawCrabStand(g_crabX, g_crabY, g_scale);
      drawThoughtBubble(g_crabX, g_crabY, frame);
      break;
    }
    case ST_WORKING: {
      int dy = (frame % 2 == 0) ? 0 : 3;
      drawCrabStand(g_crabX, g_crabY + dy, g_scale);
      if (workTier >= 3) {
        // 3+ session：搬砖
        drawBuilding(g_crabX, g_crabY, g_scale);
        // 汗水
        canvas->fillRect(g_crabX + 14 * g_scale, g_crabY - 1 * g_scale, g_scale, g_scale, C_BLUE_BIT);
      } else if (workTier == 2) {
        // 2 session：戴耳机
        drawHeadphones(g_crabX, g_crabY, g_scale);
        drawMusicNote(g_crabX + g_crabW / 2 - 20, g_crabY - 40, g_scale);
      } else {
        // 1 session：打字（电脑屏幕）
        drawComputerScreen(g_crabX, g_crabY + g_crabH, g_scale);
      }
      break;
    }
    case ST_JUGGLING: {
      if (juggleTier >= 2) {
        // 2+ 子代理：杂耍球（球已用绝对像素坐标，直接传 g_crabX）
        drawCrabStand(g_crabX, g_crabY, g_scale);
        drawJuggleBalls(g_crabX, g_crabY, frame);
      } else {
        // 1 子代理：戴耳机摇摆（先短腿站姿，再画耳机避免被覆盖）
        int sway = (frame % 2 == 0) ? 2 : -2;
        drawCrabShortLeg(g_crabX + sway, g_crabY, g_scale);
        drawHeadphones(g_crabX + sway, g_crabY, g_scale);
      }
      break;
    }
    case ST_ERROR: {
      // clawd-error.svg：趴姿 + 斜 X 眼 + 冒烟 + 扇风手臂 + ERROR 闪烁文本
      drawCrabSploot(g_crabX, g_crabY, g_scale);
      drawErrorXEyes(g_crabX, g_crabY, g_scale);
      // 扇风手臂（arm-fan：右手 rotate 0→-60°，快速扇动）
      int fan = (frame % 4);  // 0~3 表示扇动角度
      int fanDy = (fan < 2) ? 0 : -g_scale / 2;
      canvas->fillRect(g_crabX + 13 * g_scale, g_crabY + 11 * g_scale + fanDy,
                       2 * g_scale, 2 * g_scale, C_CRAB);
      // 冒烟
      drawErrorSmoke(g_crabX, g_crabY, frame);
      // ERROR 文本
      drawErrorText(g_crabX + g_crabW / 2 - 24, g_crabY - 40, frame);
      break;
    }
    case ST_ATTENTION: {
      // happy.svg：bounce 弹跳 + 6 颗像素星（sparkle）
      int dy = (frame % 2 == 0) ? -10 : 0;
      drawCrabStand(g_crabX, g_crabY + dy, g_scale);
      // 6 颗 sparkle（#FFD700/#FFA000/#FFF59D/#FFC107），位置来自 <use x y>
      // 每个 sparkle = 中心 1x1 + 外十字 4 臂
      int spark[6][2] = {
        {-4, -2}, {18, -4}, {20, 10}, {-6, 12}, {7, -8}, {-2, 6}
      };
      uint16_t sparkCol[6] = {0xFEA0, 0xFCE0, 0xFF35, 0xFE20, 0xFF35, 0xFEA0};
      for (int i = 0; i < 6; i++) {
        int sx = g_crabX + g_crabW / 2 + spark[i][0] * g_scale;
        int sy = g_crabY + spark[i][1] * g_scale;
        if ((frame + i) % 3 == 0) {  // 错峰闪烁
          drawPixelSparkle(sx, sy, g_scale / 2, sparkCol[i]);
        }
      }
      break;
    }
    case ST_NOTIFICATION: {
      // clawd-notification.svg：灯泡举手动画（含身体右倾+微笑眼+放射线）
      drawNotificationBubble(g_crabX, g_crabY, frame);
      break;
    }
    case ST_SLEEPING: {
      drawCrabSploot(g_crabX, g_crabY, g_scale);
      drawRects(CRAB_EYES_SHUT, N_EYES_SHUT, g_crabX, g_crabY, g_scale, C_BLACK);
      drawSleepZ(g_crabX + g_crabW / 2 + 30, g_crabY - 30, frame);
      break;
    }
    case ST_ROAM: {
      // 横向走：左右摆动 + 短腿
      int dx = (frame % 8) - 4;  // -4 ~ +3 横向移动
      drawCrabShortLeg(g_crabX + dx * g_scale / 2, g_crabY, g_scale);
      break;
    }
    case ST_YAWNING: {
      drawCrabStand(g_crabX, g_crabY, g_scale);
      drawYawnMouth(g_crabX, g_crabY, g_scale);
      drawYawnTear(g_crabX, g_crabY, g_scale);
      break;
    }
    case ST_DOZING: {
      // 闭眼 + 轻微点头
      int dy = (frame % 6 < 3) ? 0 : 1;
      drawCrabStand(g_crabX, g_crabY + dy, g_scale);
      drawRects(CRAB_EYES_SHUT, N_EYES_SHUT, g_crabX, g_crabY + dy, g_scale, C_BLACK);
      break;
    }
    case ST_COLLAPSING: {
      // 趴下过渡：身体逐渐下压（用 sploot 姿态 + Z 字）
      drawCrabSploot(g_crabX, g_crabY, g_scale);
      drawRects(CRAB_EYES_SHUT, N_EYES_SHUT, g_crabX, g_crabY, g_scale, C_BLACK);
      drawSleepZ(g_crabX + g_crabW / 2 + 20, g_crabY - 20, frame);
      break;
    }
    case ST_CARRYING: {
      int dy = (frame % 2 == 0) ? 0 : 2;
      drawCrabStand(g_crabX, g_crabY + dy, g_scale);
      drawBox(g_crabX, g_crabY, g_scale);
      // 汗水
      canvas->fillRect(g_crabX + 14 * g_scale, g_crabY - 1 * g_scale, g_scale, g_scale, C_BLUE_BIT);
      break;
    }
    case ST_SWEEPING: {
      // 扫把左右扫动
      int swing = (frame % 2 == 0) ? 0 : 1;
      drawCrabStand(g_crabX, g_crabY, g_scale);
      drawBroom(g_crabX, g_crabY + swing, g_scale);
      break;
    }
    case ST_WAKING: {
      // 醒来伸懒腰：身体上挺
      int dy = (frame % 4 < 2) ? -2 : 0;
      drawCrabStand(g_crabX, g_crabY + dy, g_scale);
      break;
    }
    case ST_DIZZY: {
      int dx = (frame % 4) - 2;
      drawCrabStand(g_crabX + dx, g_crabY, g_scale);
      drawDizzyStars(g_crabX + g_crabW / 2, g_crabY - 10, frame);
      break;
    }
  }
}

// ============================================================
// 串口解析（两字符协议：状态码 + 分层参数）
// ============================================================
// 状态码字符 → 状态枚举
static PetState charToState(char c) {
  switch (c) {
    case '0': return ST_IDLE;
    case '1': return ST_THINKING;
    case '2': return ST_WORKING;
    case '3': return ST_JUGGLING;
    case '4': return ST_ERROR;
    case '5': return ST_ATTENTION;
    case '6': return ST_NOTIFICATION;
    case '7': return ST_SLEEPING;
    case '8': return ST_ROAM;
    case '9': return ST_YAWNING;
    case 'a': case 'A': return ST_DOZING;
    case 'b': case 'B': return ST_COLLAPSING;
    case 'c': case 'C': return ST_CARRYING;
    case 'd': case 'D': return ST_SWEEPING;
    case 'e': case 'E': return ST_WAKING;
    case 'f': case 'F': return ST_DIZZY;
    default: return (PetState)-1;
  }
}

static PetState charToState(char c);

static void resetAnimationForVisual() {
  const unsigned long resetAtMs = millis();
  stateStartMs = resetAtMs;
  animFrame = 0;
  lastFrameMs = resetAtMs;
  // Host-rendered frames own the canvas while the mirror is active. Keep its
  // delta-frame base intact when a state packet arrives.
  if (frameMirrorActive) return;
  // A state transition may shrink the next dirty rectangle. Clear the whole
  // logical canvas once so pixels from the previous reaction cannot remain.
  canvas->fillScreen(C_BLACK);
  const char *path = wantedGifPath();
  if (!frameMirrorActive && path && loadGifPlayer(path)) {
    drawGifFrameToCanvas(nullptr);
    flushCanvasFast();
  }
}

static String fieldAt(const String &line, int index) {
  int start = 0;
  for (int i = 0; i < index; i++) {
    int sep = line.indexOf('|', start);
    if (sep < 0) return String();
    start = sep + 1;
  }
  int end = line.indexOf('|', start);
  if (end < 0) end = line.length();
  return line.substring(start, end);
}

static void applyVisualCommand(const String &line) {
  // V|state|file|workTier|juggleTier|mini|source
  if (!line.startsWith("V|")) return;
  String stateName = fieldAt(line, 1);
  String fileName = fieldAt(line, 2);
  String wt = fieldAt(line, 3);
  String jt = fieldAt(line, 4);
  String mini = fieldAt(line, 5);
  String source = fieldAt(line, 6);
  String eyeX = fieldAt(line, 7);
  String eyeY = fieldAt(line, 8);

  PetState ns = ST_IDLE;
  if (stateName == "thinking") ns = ST_THINKING;
  else if (stateName == "working" || stateName == "executing") ns = ST_WORKING;
  else if (stateName == "juggling") ns = ST_JUGGLING;
  else if (stateName == "error") ns = ST_ERROR;
  else if (stateName == "attention") ns = ST_ATTENTION;
  else if (stateName == "notification" || stateName == "mini-alert") ns = ST_NOTIFICATION;
  else if (stateName == "sleeping") ns = ST_SLEEPING;
  else if (stateName == "roam") ns = ST_ROAM;
  else if (stateName == "yawning") ns = ST_YAWNING;
  else if (stateName == "dozing") ns = ST_DOZING;
  else if (stateName == "collapsing") ns = ST_COLLAPSING;
  else if (stateName == "carrying") ns = ST_CARRYING;
  else if (stateName == "sweeping") ns = ST_SWEEPING;
  else if (stateName == "waking") ns = ST_WAKING;
  else if (stateName == "dizzy") ns = ST_DIZZY;

  bool changed = ns != currentState || selectedVisualFile != fileName
    || selectedMiniMode != (mini == "1" ? 1 : 0);
  currentState = ns;
  selectedVisualState = stateName;
  selectedVisualFile = fileName;
  selectedVisualSource = source;
  selectedMiniMode = mini == "1" ? 1 : 0;
  if (eyeX.length() > 0) eyeOffsetX = eyeX.toFloat();
  if (eyeY.length() > 0) eyeOffsetY = eyeY.toFloat();
  if (wt.length() > 0) workTier = constrain(wt.toInt(), 1, 9);
  if (jt.length() > 0) juggleTier = constrain(jt.toInt(), 1, 9);
  if (changed) resetAnimationForVisual();
}

static void applyEyeCommand(const String &line) {
  if (!line.startsWith("E|")) return;
  eyeOffsetX = fieldAt(line, 1).toFloat();
  eyeOffsetY = fieldAt(line, 2).toFloat();
}

static void handleProtocolLine(String line) {
  line.trim();
  if (line.length() == 0) return;
  if (line.startsWith("V|")) applyVisualCommand(line);
  else if (line.startsWith("E|")) applyEyeCommand(line);
  else {
    // Backward-compatible one-character state command.
    PetState ns = charToState(line[0]);
    if (ns == (PetState)-1) return;
    if (line.length() > 1 && line[1] >= '1' && line[1] <= '9') {
      uint8_t tier = line[1] - '0';
      if (ns == ST_WORKING) workTier = tier;
      else if (ns == ST_JUGGLING) juggleTier = tier;
    }
    selectedVisualFile = "";
    if (ns != currentState) {
      currentState = ns;
      resetAnimationForVisual();
    }
  }
}

void handleSerialInput() {
  if (frameHeaderPos && millis() - frameParserLastByteMs > FRAME_PARSER_TIMEOUT_MS) {
    if (frameHeaderPos == FRAME_HEADER_BYTES) rejectFrame("timeout");
    else resetFrameParser();
  }
  static uint8_t serialChunk[2048];
  int received;
  while ((received = mirrorUsb.read(serialChunk, sizeof(serialChunk))) > 0) {
    handleInputChunk(FRAME_INPUT_USB, serialChunk, (size_t)received);
  }
}

// ============================================================
// WLAN 配网、OTA 和局域网控制
// ============================================================

static String htmlEscape(const String &value) {
  String result = value;
  result.replace("&", "&amp;");
  result.replace("<", "&lt;");
  result.replace(">", "&gt;");
  result.replace("\"", "&quot;");
  result.replace("'", "&#39;");
  return result;
}

static String wifiDeviceName() {
  uint64_t mac = ESP.getEfuseMac();
  char name[24];
  snprintf(name, sizeof(name), "clawd-%04lx", (unsigned long)(mac & 0xffffUL));
  return String(name);
}

static void drawNetworkSetupScreen() {
  if (!canvas) return;
  canvas->fillScreen(C_BLACK);
  canvas->setTextColor(C_WHITE);
  canvas->setTextSize(2);
  canvas->setCursor(24, 48);
  canvas->print("Clawd WLAN Setup");
  canvas->setTextSize(1);
  canvas->setCursor(24, 100);
  canvas->print("Connect your phone to:");
  canvas->setCursor(24, 124);
  canvas->print(wifiApSsid.c_str());
  canvas->setCursor(24, 148);
  canvas->print("Password:");
  canvas->setCursor(24, 172);
  canvas->print(wifiApPassword.c_str());
  canvas->setCursor(24, 220);
  canvas->print("Open http://192.168.4.1");
  canvas->setCursor(24, 260);
  canvas->print("Choose your WLAN and save.");
  flushCanvasFast();
}

static String wifiPortalHtml() {
  String page;
  page.reserve(7000);
  page += F("<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'><title>Clawd WLAN</title>");
  page += F("<style>body{font-family:system-ui;background:#111;color:#eee;margin:24px;max-width:640px}input,button{font-size:16px;padding:12px;border-radius:8px;border:1px solid #555;background:#222;color:#fff;width:100%;box-sizing:border-box;margin:6px 0 14px}button{background:#de886d;color:#111;font-weight:700;border:0}.card{background:#1d1d1d;border-radius:14px;padding:18px;margin:14px 0}a{color:#de886d}small{color:#aaa}</style></head><body>");
  page += F("<h1>Clawd WLAN</h1><div class='card'><p>Connect the board to your home or office WLAN.</p>");
  page += F("<form method='post' action='/save'><label>WLAN</label><select name='ssid' style='font-size:16px;padding:12px;width:100%;background:#222;color:#fff;border-radius:8px'>");
  int count = WiFi.scanNetworks();
  if (count >= 0) {
    for (int i = 0; i < count; i++) {
      String ssid = WiFi.SSID(i);
      if (ssid.length() == 0) continue;
      page += F("<option value='");
      page += htmlEscape(ssid);
      page += F("'>");
      page += htmlEscape(ssid);
      page += F(" (signal ");
      page += String(WiFi.RSSI(i));
      page += F(" dBm)");
      page += F("</option>");
    }
  }
  page += F("</select><label>Or enter WLAN name</label><input name='manual_ssid' placeholder='SSID'><label>Password</label><input type='password' name='password' placeholder='WLAN password'><button type='submit'>Save and connect</button></form>");
  page += F("<p><a href='/'>Refresh network list</a></p></div>");
  page += F("<div class='card'><h2>Device</h2><p>AP: ");
  page += htmlEscape(wifiApSsid);
  page += F("<br>AP password: ");
  page += htmlEscape(wifiApPassword);
  page += F("<br>LAN control port: ");
  page += String(CLAWD_CONTROL_PORT);
  page += F("</p></div><div class='card'><h2>Firmware</h2><p><a href='/update'>Open OTA update</a></p></div></body></html>");
  return page;
}

static String wifiStatusJson() {
  String json = F("{\"device\":\"");
  json += htmlEscape(wifiDeviceName());
  json += F("\",\"connected\":");
  json += WiFi.isConnected() ? F("true") : F("false");
  json += F(",\"ssid\":\"");
  json += htmlEscape(WiFi.isConnected() ? WiFi.SSID() : wifiSavedSsid);
  json += F("\",\"ip\":\"");
  json += WiFi.isConnected() ? WiFi.localIP().toString() : String();
  json += F("\",\"controlPort\":");
  json += String(CLAWD_CONTROL_PORT);
  json += F("}");
  return json;
}

static void handleWifiRoot() {
  if (wifiWebServer.hasArg("status")) {
    wifiWebServer.send(200, "application/json", wifiStatusJson());
    return;
  }
  wifiWebServer.send(200, "text/html; charset=utf-8", wifiPortalHtml());
}

static void handleWifiSave() {
  String ssid = wifiWebServer.arg("manual_ssid");
  if (ssid.length() == 0) ssid = wifiWebServer.arg("ssid");
  String password = wifiWebServer.arg("password");
  ssid.trim();
  if (ssid.length() == 0) {
    wifiWebServer.send(400, "text/plain; charset=utf-8", "SSID is required");
    return;
  }
  wifiPreferences.begin(WIFI_PREF_NAMESPACE, false);
  wifiPreferences.putString(WIFI_PREF_SSID, ssid);
  wifiPreferences.putString(WIFI_PREF_PASSWORD, password);
  wifiPreferences.end();
  wifiSavedSsid = ssid;
  wifiSavedPassword = password;
  wifiPortalConfigured = true;
  wifiConnectStartedMs = millis();
  wifiLastRetryMs = 0;
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(wifiSavedSsid.c_str(), wifiSavedPassword.c_str());
  wifiWebServer.send(200, "text/html; charset=utf-8", F("<html><meta name='viewport' content='width=device-width'><body style='font-family:system-ui;background:#111;color:#eee;padding:24px'><h1>Connecting...</h1><p>Clawd is connecting to the WLAN. You can close this page. It will keep the credentials after reboot.</p><p>Check the device IP from your router or serial log.</p></body></html>"));
}

static void handleWifiReset() {
  wifiPreferences.begin(WIFI_PREF_NAMESPACE, false);
  wifiPreferences.clear();
  wifiPreferences.end();
  wifiSavedSsid = String();
  wifiSavedPassword = String();
  wifiPortalConfigured = false;
  wifiWebServer.send(200, "text/plain; charset=utf-8", "WLAN credentials cleared. Rebooting into setup mode.");
  wifiRestartPending = true;
  wifiRestartAtMs = millis() + 500;
}

static void handleWifiUpdatePage() {
  if (!wifiWebServer.authenticate(WIFI_OTA_USER, WIFI_OTA_PASSWORD)) {
    return wifiWebServer.requestAuthentication();
  }
  wifiWebServer.send(200, "text/html; charset=utf-8", F("<!doctype html><html><head><meta name='viewport' content='width=device-width'><title>Clawd OTA</title><style>body{font-family:system-ui;background:#111;color:#eee;padding:24px}input,button{font-size:16px;padding:12px;margin:8px 0;width:100%;box-sizing:border-box}button{background:#de886d;border:0;border-radius:8px;font-weight:700}</style></head><body><h1>Clawd OTA Update</h1><p>Upload the application binary produced by <code>tools/build.sh</code>.</p><form method='POST' action='/update' enctype='multipart/form-data'><input type='file' name='firmware' accept='.bin' required><button type='submit'>Install firmware</button></form><p><a href='/'>Back</a></p></body></html>"));
}

static void handleWifiUpdateUpload() {
  if (!wifiWebServer.authenticate(WIFI_OTA_USER, WIFI_OTA_PASSWORD)) return;
  HTTPUpload &upload = wifiWebServer.upload();
  if (upload.status == UPLOAD_FILE_START) {
    mirrorUsb.printf("[ota] start %s\n", upload.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(mirrorUsb);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) Update.printError(mirrorUsb);
  } else if (upload.status == UPLOAD_FILE_END) {
    if (Update.end(true)) {
      mirrorUsb.printf("[ota] complete %u bytes\n", (unsigned)upload.totalSize);
    } else {
      Update.printError(mirrorUsb);
    }
  }
}

static void handleWifiUpdateFinished() {
  if (!wifiWebServer.authenticate(WIFI_OTA_USER, WIFI_OTA_PASSWORD)) {
    return wifiWebServer.requestAuthentication();
  }
  if (Update.hasError()) {
    wifiWebServer.send(500, "text/plain; charset=utf-8", "OTA update failed");
    return;
  }
  wifiWebServer.send(200, "text/html; charset=utf-8", F("<html><meta name='viewport' content='width=device-width'><body style='font-family:system-ui;background:#111;color:#eee;padding:24px'><h1>Update installed</h1><p>Clawd will reboot now.</p></body></html>"));
  wifiRestartPending = true;
  wifiRestartAtMs = millis() + 1000;
}

static void startWifiPortal() {
  if (wifiApActive) return;
  WiFi.mode(WIFI_AP_STA);
  const String deviceName = wifiDeviceName();
  wifiApSsid = "Clawd-Setup-" + deviceName.substring(deviceName.length() - 4);
  wifiApPassword = String(WIFI_AP_PASSWORD_PREFIX) + deviceName.substring(deviceName.length() - 4);
  if (!WiFi.softAP(wifiApSsid.c_str(), wifiApPassword.c_str())) {
    mirrorUsb.println("[wifi] soft AP start failed");
    return;
  }
  wifiDnsServer.start(53, "*", WiFi.softAPIP());
  wifiApActive = true;
  wifiPortalConfigured = true;
  mirrorUsb.printf("[wifi] setup AP %s at http://%s\n", wifiApSsid.c_str(), WiFi.softAPIP().toString().c_str());
  if (!frameMirrorActive && !frameHeaderPos) drawNetworkSetupScreen();
}

static void beginWifiRoutes() {
  if (wifiRoutesReady) return;
  wifiWebServer.on("/", HTTP_GET, handleWifiRoot);
  wifiWebServer.on("/save", HTTP_POST, handleWifiSave);
  wifiWebServer.on("/reset", HTTP_POST, handleWifiReset);
  wifiWebServer.on("/update", HTTP_GET, handleWifiUpdatePage);
  wifiWebServer.on("/update", HTTP_POST, handleWifiUpdateFinished, handleWifiUpdateUpload);
  wifiWebServer.on("/status", HTTP_GET, []() { wifiWebServer.send(200, "application/json", wifiStatusJson()); });
  wifiWebServer.onNotFound([]() {
    if (wifiApActive) wifiWebServer.sendHeader("Location", "http://192.168.4.1/");
    else wifiWebServer.sendHeader("Location", "/");
    wifiWebServer.send(302, "text/plain", "redirect");
  });
  wifiWebServer.begin();
  wifiRoutesReady = true;
}

static void connectSavedWifi() {
  if (wifiSavedSsid.length() == 0) {
    startWifiPortal();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(wifiSavedSsid.c_str(), wifiSavedPassword.c_str());
  wifiConnectStartedMs = millis();
  mirrorUsb.printf("[wifi] connecting to %s\n", wifiSavedSsid.c_str());
}

static void onWifiConnected() {
  mirrorUsb.printf("[wifi] connected, IP %s, control tcp://%s:%u\n", WiFi.localIP().toString().c_str(), WiFi.localIP().toString().c_str(), CLAWD_CONTROL_PORT);
  const String deviceName = wifiDeviceName();
  if (MDNS.begin(deviceName.c_str())) {
    MDNS.addService("clawd", "tcp", CLAWD_CONTROL_PORT);
    MDNS.addService("http", "tcp", 80);
    mirrorUsb.printf("[wifi] mDNS http://%s.local/\n", deviceName.c_str());
  }
  if (wifiApActive) {
    wifiDnsServer.stop();
    WiFi.softAPdisconnect(true);
    wifiApActive = false;
  }
  // Keep the current fallback frame visible while WLAN finishes connecting.
  // Clearing and flushing here caused a black flash a few seconds after boot,
  // before the desktop mirror had sent its first accepted frame.
}

static void handleNetworkControl() {
  if (!WiFi.isConnected()) return;
  if (!clawdControlClient || !clawdControlClient.connected()) {
    WiFiClient incoming = clawdControlServer.available();
    if (incoming) {
      if (clawdControlClient) clawdControlClient.stop();
      clawdControlClient = incoming;
      clawdControlClient.setTimeout(50);
      wifiControlLine = String();
      mirrorUsb.printf("[net] control client %s\n", clawdControlClient.remoteIP().toString().c_str());
    }
  }
  static uint8_t networkChunk[1024];
  while (clawdControlClient && clawdControlClient.connected() && clawdControlClient.available()) {
    // TCP carries the exact same byte protocol as USB. Read in chunks so a
    // full RGB565 frame does not get throttled to one byte per main-loop pass.
    const int requested = min(clawdControlClient.available(), (int)sizeof(networkChunk));
    const int received = clawdControlClient.read(networkChunk, requested);
    if (received <= 0) break;
    handleInputChunk(FRAME_INPUT_WLAN, networkChunk, (size_t)received);
  }
}

static void serviceWifi() {
  beginWifiRoutes();
  if (wifiApActive) wifiDnsServer.processNextRequest();
  wifiWebServer.handleClient();
  if (wifiRestartPending && millis() >= wifiRestartAtMs) ESP.restart();

  static bool reportedConnected = false;
  if (WiFi.isConnected()) {
    if (!reportedConnected) {
      reportedConnected = true;
      onWifiConnected();
      clawdControlServer.begin();
      clawdControlServer.setNoDelay(true);
    }
    handleNetworkControl();
    return;
  }
  reportedConnected = false;
  if (wifiSavedSsid.length() == 0) {
    startWifiPortal();
    return;
  }
  if (wifiConnectStartedMs != 0 && millis() - wifiConnectStartedMs > WIFI_CONNECT_TIMEOUT_MS) {
    if (!wifiApActive) startWifiPortal();
    if (millis() - wifiLastRetryMs > WIFI_RETRY_INTERVAL_MS) {
      wifiLastRetryMs = millis();
      WiFi.disconnect();
      WiFi.begin(wifiSavedSsid.c_str(), wifiSavedPassword.c_str());
      wifiConnectStartedMs = millis();
      mirrorUsb.println("[wifi] retrying saved WLAN");
    }
  }
}

static void loadWifiPreferences() {
  wifiPreferences.begin(WIFI_PREF_NAMESPACE, true);
  wifiSavedSsid = wifiPreferences.getString(WIFI_PREF_SSID, "");
  wifiSavedPassword = wifiPreferences.getString(WIFI_PREF_PASSWORD, "");
  wifiPreferences.end();
}

// ============================================================
// 主流程
// ============================================================
void setup() {
  mirrorUsb.begin();
  framePayload = (uint8_t *)ps_malloc(FRAME_MAX_PAYLOAD);
  frameInflated = (uint8_t *)ps_malloc(FRAME_MAX_DEFLATE);
  Wire.begin(IIC_SDA, IIC_SCL);
  Wire.setClock(400000);
  pinMode(TP_RST, OUTPUT);
  digitalWrite(TP_RST, LOW);
  delay(10);
  digitalWrite(TP_RST, HIGH);
  delay(50);
  pinMode(TP_INT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchInterrupt, FALLING);
  touchOnline = touchControllerPresent();
  qmiOnline = beginQmi8658();
  pinMode(USER_KEY_PIN, INPUT_PULLUP);
  userKeyRawPressed = digitalRead(USER_KEY_PIN) == LOW;
  userKeyStablePressed = userKeyRawPressed;
  userKeyLastRawChangeMs = millis();

  mirrorUsb.println("Clawd-ESP32 pet starting...");

  mirrorUsb.printf("PSRAM size: %d bytes\n", ESP.getPsramSize());
  mirrorUsb.printf("Free PSRAM: %d bytes\n", ESP.getFreePsram());
  mirrorUsb.printf("Touch CST9220: %s\n", touchOnline ? "online" : "not detected");
  mirrorUsb.printf("Orientation QMI8658: %s\n", qmiOnline ? "online" : "not detected");
  mirrorUsb.printf("User button Key3 GPIO%d: ready\n", USER_KEY_PIN);

  if (!gfx->begin()) {
    mirrorUsb.println("gfx->begin() failed!");
  }
  bus->writeC8D8(0x36, 0xA0);
  gfx->setBrightness(128);

  if (!canvas->begin(GFX_SKIP_OUTPUT_BEGIN)) {
    mirrorUsb.println("canvas->begin() FAILED!");
  } else {
    mirrorUsb.println("canvas->begin() OK");
  }

  bool fsOk = SPIFFS.begin(false);
  mirrorUsb.printf("SPIFFS: %s, total=%u, used=%u\n", fsOk ? "OK" : "FAILED",
                fsOk ? (unsigned)SPIFFS.totalBytes() : 0U,
                fsOk ? (unsigned)SPIFFS.usedBytes() : 0U);

  // Draw the first fallback frame before the first physical flush. The old
  // startup sequence flushed a fully black canvas, then loaded the GIF on the
  // first loop iteration, which created a visible black flash after boot.
  canvas->fillScreen(C_BLACK);
  if (fsOk && loadGifPlayer("/clawd-idle.gif")) {
    drawGifFrameToCanvas(nullptr);
  }
  flushCanvasFast();
  lastFrameMs = millis();

  loadWifiPreferences();
  connectSavedWifi();

  mirrorUsb.println("Ready. Original Clawd GIF playback + fallback states.");
  mirrorUsb.println("  state: 0=idle 1=thinking 2=working 3=juggling 4=error");
  mirrorUsb.println("         5=attention 6=notification 7=sleeping 8=roam");
  mirrorUsb.println("         9=yawn a=doze b=collapse c=carry d=sweep e=wake f=dizzy");
  mirrorUsb.println("  tier:  working/juggling 后跟 1~9 表示分层");

  stateStartMs = millis();
}

void loop() {
  handleSerialInput();
  serviceOrientation();
  serviceTouch();
  serviceUserButton();
  if (localButtonReactionFile.length() > 0 && !userKeyLongActive
      && millis() >= localButtonReactionUntilMs) {
    localButtonReactionFile = "";
    localButtonReactionUntilMs = 0;
    resetAnimationForVisual();
  }

  // TCP packets often arrive in multiple segments. Continue draining the
  // active link while deferring slow web requests and local GIF playback.
  if (framePacketSource == FRAME_INPUT_WLAN) handleNetworkControl();
  else if (framePacketSource == FRAME_INPUT_NONE) serviceWifi();
  if (frameHeaderPos) {
    yield();
    return;
  }

  // While host-rendered frames are arriving, the framebuffer is authoritative.
  // If the USB process disappears, resume the local GIF/fallback renderer after
  // a bounded timeout so the board remains useful offline.
  unsigned long now = millis();
  if (frameMirrorActive && now - lastMirrorFrameMs < 1500UL) {
    // Keep draining USB CDC continuously while a host frame is active. A
    // millisecond delay here used to turn each USB packet into a visible gap.
    yield();
    return;
  }
  if (frameMirrorActive && now - lastMirrorFrameMs >= 1500UL) {
    frameMirrorActive = false;
    frameBaseSource = FRAME_INPUT_NONE;
    frameWarmupFramesToSkip = 1;
    resetAnimationForVisual();
  }
  uint32_t frameDelay = 100;
  if (gifPlayer.ready && gifPlayer.gif && wantedGifPath()) {
    frameDelay = (uint32_t)gifPlayer.gif->gce.delay * 10U;
    if (frameDelay < 10) frameDelay = 10;
  }
  if (now - lastFrameMs >= frameDelay) {
    // Never catch up with a burst of GIF frames. The display and input loop
    // share one task, so a slow flush must advance the animation clock from
    // the completed frame and leave time for touch and button polling.
    lastFrameMs = now;
    animFrame++;
    const char *wanted = wantedGifPath();
    bool loadedThisPass = false;
    if (wanted && (!gifPlayer.ready || strcmp(gifPlayer.path, wanted) != 0)) {
      loadedThisPass = loadGifPlayer(wanted);
    }

    if (gifPlayer.ready && gifPlayer.gif && wanted) {
      bool fullRedraw = loadedThisPass || gifPlayer.fullRedraw;
      FallbackSourceRect dirtySource = fullFallbackSourceRect(gifPlayer.width, gifPlayer.height);
      if (!fullRedraw) {
        const FallbackSourceRect previousSource = {
          gifPlayer.gif->fx, gifPlayer.gif->fy,
          gifPlayer.gif->fw, gifPlayer.gif->fh
        };
        const uint8_t previousDisposal = gifPlayer.gif->gce.disposal;
        int next = gd_get_frame(gifPlayer.gif);
        if (next == 0) {
          gd_rewind(gifPlayer.gif);
          next = gd_get_frame(gifPlayer.gif);
          fullRedraw = true;
        } else if (next > 0) {
          dirtySource = {gifPlayer.gif->fx, gifPlayer.gif->fy,
                         gifPlayer.gif->fw, gifPlayer.gif->fh};
          if (previousDisposal == 2 || previousDisposal == 3) {
            dirtySource = unionFallbackSourceRect(previousSource, dirtySource,
                                                  gifPlayer.width, gifPlayer.height);
          }
        }
        if (next > 0) gd_render_frame(gifPlayer.gif, gifPlayer.gif->canvas);
      }
      drawGifFrameToCanvas(fullRedraw ? nullptr : &dirtySource);
    } else {
      renderState(currentState, animFrame);
    }
    if (gifPlayer.ready && gifPlayer.gif && wanted) {
      flushCanvasRect(activeFallbackDrawRect.x, activeFallbackDrawRect.y,
                      activeFallbackDrawRect.width, activeFallbackDrawRect.height);
    } else {
      flushCanvasFast();
    }
  }

  yield();
}
