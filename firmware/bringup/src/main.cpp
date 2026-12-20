// LibrePLC32 prototype bring-up firmware.
//
// Runs a self-test at boot, then accepts commands on the native-USB serial
// console (USB1). Type "help". Pin map taken from the current schematic.
//
// Nothing here switches an output or relay unless you ask it to: the I/O
// expander's output latches are cleared before its pins are made outputs.

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <ETH.h>
#include "driver/twai.h"

// ---------------------------------------------------------------- pin map
static const int PIN_SDA = 33, PIN_SCL = 34;
static const int PIN_SCK = 5, PIN_MISO = 4, PIN_MOSI = 6;
static const int PIN_ETH_CS = 8, PIN_ETH_INT = 15, PIN_ETH_RST = 16;
static const int PIN_SD_CS = 7, PIN_SD_CD = 9;
static const int PIN_DI[4] = {35, 36, 37, 38};
static const int PIN_LED0 = 2, PIN_LED1 = 3;
static const int PIN_485_RX = 17, PIN_485_TX = 18, PIN_485_DIR = 21;
static const int PIN_CAN_TX = 47, PIN_CAN_RX = 48;
static const int PIN_RTC_INT = 1, PIN_MUX_INT = 10, PIN_ADC_RDY = 12;

// ---------------------------------------------------------------- I2C addresses
static const uint8_t ADDR_TCA = 0x20;   // TCA9535, A0..A2 = GND
static const uint8_t ADDR_AHT = 0x38;   // AHT20
static const uint8_t ADDR_ADS = 0x48;   // ADS1115, ADDR = GND
static const uint8_t ADDR_RTC = 0x52;   // RV-3028-C7

// ---------------------------------------------------------------- scale factors
// TPS272C45 SNS: K_SNS 1200 into 620 ohm -> 0.517 V/A (valid with DIA_EN high).
static const float SNS_V_PER_A = 620.0f / 1200.0f;
// TPS26630 IMON: 27.9 uA/A into 6.2k || 6.2k = 3.1k -> 86.5 mV/A.
static const float IMON_V_PER_A = 27.9e-6f * 3100.0f;

// TCA9535 port bits
// Port 0: P00 T1_EN1, P01 T1_EN2, P02 T2_EN1, P03 T2_EN2 (outputs)
//         P04 T1_FLT1, P05 T1_FLT2, P06 T2_FLT1, P07 T2_FLT2 (inputs, low = fault)
// Port 1: P10 T1_DIA, P11 T2_DIA, P12 T1_SEL, P13 T2_SEL,
//         P14 T1_LATCH, P15 T2_LATCH, P16 MOS_IN1 (relay 1), P17 MOS_IN2 (relay 2)
static uint8_t tcaOut0 = 0x00;
static uint8_t tcaOut1 = 0x33;  // DIA_EN on, SEL = ch1, LATCH = latch-off, relays off
static bool tcaOk = false;

static bool ethStarted = false, ethLinked = false;
static bool watchMode = false;

// ================================================================ I2C helpers
static bool i2cWrite(uint8_t addr, uint8_t reg, const uint8_t *data, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  for (size_t i = 0; i < n; i++) Wire.write(data[i]);
  return Wire.endTransmission() == 0;
}
static bool i2cWrite8(uint8_t addr, uint8_t reg, uint8_t v) { return i2cWrite(addr, reg, &v, 1); }
static bool i2cRead(uint8_t addr, uint8_t reg, uint8_t *data, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) data[i] = Wire.read();
  return true;
}
static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// ================================================================ TCA9535
static bool tcaInit() {
  // Clear the output latches first (they power up as 1 = all outputs on),
  // then turn the pins into outputs.
  bool ok = i2cWrite8(ADDR_TCA, 0x02, tcaOut0) && i2cWrite8(ADDR_TCA, 0x03, tcaOut1) &&
            i2cWrite8(ADDR_TCA, 0x06, 0xF0) &&  // P04..P07 inputs
            i2cWrite8(ADDR_TCA, 0x07, 0x00);    // port 1 all outputs
  tcaOk = ok;
  return ok;
}
static bool tcaApply() {
  return i2cWrite8(ADDR_TCA, 0x02, tcaOut0) && i2cWrite8(ADDR_TCA, 0x03, tcaOut1);
}
static int tcaFaults() {  // returns bits 0..3 = FLT active for T1_FLT1, T1_FLT2, T2_FLT1, T2_FLT2
  uint8_t in0;
  if (!i2cRead(ADDR_TCA, 0x00, &in0, 1)) return -1;
  return (~in0 >> 4) & 0x0F;
}

// ================================================================ ADS1115
// Single-ended, +/-4.096 V range (the +/-2.048 V range saturates at ~3.96 A on SNS).
static bool adsRead(int ch, float &volts) {
  uint16_t cfg = 0x8000 | ((4 + ch) << 12) | (1 << 9) | (1 << 8) | (4 << 5) | 0x03;
  uint8_t b[2] = {(uint8_t)(cfg >> 8), (uint8_t)cfg};
  if (!i2cWrite(ADDR_ADS, 0x01, b, 2)) return false;
  uint32_t t0 = millis();
  do {
    delay(2);
    if (!i2cRead(ADDR_ADS, 0x01, b, 2)) return false;
    if (millis() - t0 > 50) return false;
  } while (!(b[0] & 0x80));
  if (!i2cRead(ADDR_ADS, 0x00, b, 2)) return false;
  int16_t raw = (int16_t)((b[0] << 8) | b[1]);
  volts = raw * 4.096f / 32768.0f;
  return true;
}

// Output n = 1..4 -> (switch, channel): 1=T1 ch1 (CN13.1), 2=T1 ch2 (CN13.2),
// 3=T2 ch1 (CN14.1), 4=T2 ch2 (CN14.2).
static bool outputCurrent(int n, float &amps) {
  int sw = (n - 1) / 2, ch = (n - 1) % 2;
  uint8_t selBit = sw == 0 ? 0x04 : 0x08;
  if (ch) tcaOut1 |= selBit; else tcaOut1 &= ~selBit;
  if (!tcaApply()) return false;
  delay(2);
  float v;
  if (!adsRead(sw, v)) return false;
  amps = v / SNS_V_PER_A;
  return true;
}

// ================================================================ RV-3028
static uint8_t bcd2bin(uint8_t v) { return (v & 0x0F) + 10 * (v >> 4); }
static uint8_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

static void rtcPrint() {
  uint8_t t[7], st, bk;
  if (!i2cRead(ADDR_RTC, 0x00, t, 7) || !i2cRead(ADDR_RTC, 0x0E, &st, 1) ||
      !i2cRead(ADDR_RTC, 0x37, &bk, 1)) {
    Serial.println("  RTC: no answer");
    return;
  }
  Serial.printf("  RTC: 20%02u-%02u-%02u %02u:%02u:%02u\n", bcd2bin(t[6]), bcd2bin(t[5]),
                bcd2bin(t[4]), bcd2bin(t[2] & 0x3F), bcd2bin(t[1]), bcd2bin(t[0]));
  Serial.printf("  RTC status 0x%02X: PORF=%d BSF=%d (BSF=1 means it ran on the coin cell)\n",
                st, st & 1, (st >> 5) & 1);
  Serial.printf("  RTC backup reg 0x%02X: BSM=%d TCE=%d FEDE=%d -> %s\n", bk, (bk >> 2) & 3,
                (bk >> 5) & 1, (bk >> 4) & 1,
                ((bk >> 2) & 3) == 0 ? "switchover DISABLED, run 'rtc bsm'" : "switchover enabled");
}

// Enables Level Switching Mode with trickle charge OFF (coin cell is not rechargeable)
// and stores it in the RTC's EEPROM so it survives power loss.
static bool rtcEnableBackup() {
  uint8_t ctrl1, bk, st;
  if (!i2cRead(ADDR_RTC, 0x0F, &ctrl1, 1) || !i2cRead(ADDR_RTC, 0x37, &bk, 1)) return false;
  uint8_t nbk = (bk & 0xC3) | 0x10 | 0x0C;  // TCE=0, FEDE=1, BSM=11 (LSM)
  if (!i2cWrite8(ADDR_RTC, 0x0F, ctrl1 | 0x08)) return false;  // EERD=1: stop auto refresh
  bool ok = i2cWrite8(ADDR_RTC, 0x37, nbk) && i2cWrite8(ADDR_RTC, 0x27, 0x00) &&
            i2cWrite8(ADDR_RTC, 0x27, 0x11);  // update all config RAM -> EEPROM
  uint32_t t0 = millis();
  do {
    delay(5);
    if (!i2cRead(ADDR_RTC, 0x0E, &st, 1)) { ok = false; break; }
  } while ((st & 0x80) && millis() - t0 < 200);
  i2cWrite8(ADDR_RTC, 0x0F, ctrl1 & ~0x08);
  return ok;
}

static bool rtcSet(const String &s) {  // "YYYY-MM-DD HH:MM:SS"
  int Y, M, D, h, m, sec;
  if (sscanf(s.c_str(), "%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return false;
  uint8_t t[7] = {bin2bcd(sec), bin2bcd(m), bin2bcd(h), 0, bin2bcd(D), bin2bcd(M), bin2bcd(Y % 100)};
  bool ok = i2cWrite(ADDR_RTC, 0x00, t, 7);
  uint8_t st;
  if (ok && i2cRead(ADDR_RTC, 0x0E, &st, 1)) i2cWrite8(ADDR_RTC, 0x0E, st & ~0x21);  // clear PORF, BSF
  return ok;
}

// ================================================================ AHT20
static bool ahtRead(float &tC, float &rh) {
  uint8_t st = 0;
  if (Wire.requestFrom(ADDR_AHT, (uint8_t)1) == 1) st = Wire.read();
  if (!(st & 0x08)) {
    uint8_t init[2] = {0x08, 0x00};
    i2cWrite(ADDR_AHT, 0xBE, init, 2);
    delay(10);
  }
  uint8_t trig[2] = {0x33, 0x00};
  if (!i2cWrite(ADDR_AHT, 0xAC, trig, 2)) return false;
  delay(85);
  uint8_t d[7];
  if (Wire.requestFrom(ADDR_AHT, (uint8_t)7) != 7) return false;
  for (int i = 0; i < 7; i++) d[i] = Wire.read();
  if (d[0] & 0x80) return false;
  uint32_t h = ((uint32_t)d[1] << 12) | ((uint32_t)d[2] << 4) | (d[3] >> 4);
  uint32_t t = (((uint32_t)d[3] & 0x0F) << 16) | ((uint32_t)d[4] << 8) | d[5];
  rh = h * 100.0f / 1048576.0f;
  tC = t * 200.0f / 1048576.0f - 50.0f;
  return true;
}

// ================================================================ tests
static bool testI2C() {
  Serial.println("[I2C] scan (SDA=IO33, SCL=IO34)");
  int found = 0;
  for (uint8_t a = 1; a < 0x7F; a++) {
    if (i2cPresent(a)) {
      const char *n = a == ADDR_TCA ? "TCA9535" : a == ADDR_AHT ? "AHT20" : a == ADDR_ADS ? "ADS1115"
                    : a == ADDR_RTC ? "RV-3028" : "unexpected";
      Serial.printf("  0x%02X %s\n", a, n);
      found++;
    }
  }
  bool ok = i2cPresent(ADDR_TCA) && i2cPresent(ADDR_AHT) && i2cPresent(ADDR_ADS) && i2cPresent(ADDR_RTC);
  if (!found) Serial.println("  nothing answers: check +3V3, R65/R66 pull-ups, shorts on SDA/SCL");
  Serial.printf("  -> %s\n", ok ? "PASS" : "FAIL (expected 0x20 0x38 0x48 0x52)");
  return ok;
}

static bool testAnalog() {
  Serial.println("[ADC] ADS1115, +/-4.096 V range");
  float v;
  if (!adsRead(2, v)) { Serial.println("  -> FAIL (no conversion)"); return false; }
  Serial.printf("  AIN2 eFuse IMON  %.3f V  = %.2f A total from 24 V\n", v, v / IMON_V_PER_A);
  for (int n = 1; n <= 4; n++) {
    float a;
    if (outputCurrent(n, a)) Serial.printf("  output %d SNS     %.3f A\n", n, a);
  }
  float a3;
  adsRead(3, a3);
  Serial.printf("  AIN3 (unused)    %.3f V\n", a3);
  Serial.println("  -> PASS (read values: IMON should be > 0 with 24 V applied)");
  return true;
}

static bool testExpander() {
  Serial.println("[IO] TCA9535");
  if (!tcaInit()) { Serial.println("  -> FAIL"); return false; }
  int f = tcaFaults();
  Serial.printf("  FLT lines (1 = fault): T1_FLT1=%d T1_FLT2=%d T2_FLT1=%d T2_FLT2=%d\n",
                f & 1, (f >> 1) & 1, (f >> 2) & 1, (f >> 3) & 1);
  Serial.println("  outputs and relays OFF. Use 'out' and 'relay' to switch them.");
  Serial.println("  -> PASS");
  return true;
}

static bool testRTC() {
  Serial.println("[RTC] RV-3028");
  rtcPrint();
  return i2cPresent(ADDR_RTC);
}

static bool testAHT() {
  Serial.println("[ENV] AHT20");
  float t, h;
  bool ok = ahtRead(t, h);
  if (ok) Serial.printf("  %.1f C, %.1f %%RH\n", t, h);
  Serial.printf("  -> %s\n", ok ? "PASS" : "FAIL");
  return ok;
}

static void printDI() {
  Serial.printf("  DI1..4 = %d %d %d %d   (1 = input energised)\n", digitalRead(PIN_DI[0]),
                digitalRead(PIN_DI[1]), digitalRead(PIN_DI[2]), digitalRead(PIN_DI[3]));
}

static bool testSD() {
  Serial.println("[SD] microSD on shared SPI");
  Serial.printf("  card-detect IO9 = %d (internal pull-up on)\n", digitalRead(PIN_SD_CD));
  if (!SD.begin(PIN_SD_CS, SPI, 10000000)) {
    Serial.println("  -> no card / FAIL (insert a FAT32 card to test)");
    return false;
  }
  Serial.printf("  card %llu MB\n", SD.cardSize() / (1024ULL * 1024ULL));
  File f = SD.open("/bringup.txt", FILE_WRITE);
  bool ok = f && f.println("LibrePLC32 bring-up write test");
  if (f) f.close();
  SD.end();
  Serial.printf("  -> %s\n", ok ? "PASS (wrote /bringup.txt)" : "FAIL (write)");
  return ok;
}

static void onNetEvent(arduino_event_id_t ev, arduino_event_info_t) {
  switch (ev) {
    case ARDUINO_EVENT_ETH_CONNECTED:
      ethLinked = true;
      Serial.printf("[ETH] link up %u Mbit %s duplex\n", ETH.linkSpeed(), ETH.fullDuplex() ? "full" : "half");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      Serial.printf("[ETH] got IP %s  -> ping it from your PC\n", ETH.localIP().toString().c_str());
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      ethLinked = false;
      Serial.println("[ETH] link down");
      break;
    default:
      break;
  }
}

static bool testEthernet() {
  Serial.println("[ETH] W5500");
  if (!ethStarted) {
    Network.onEvent(onNetEvent);
    ethStarted = ETH.begin(ETH_PHY_W5500, 1, PIN_ETH_CS, PIN_ETH_INT, PIN_ETH_RST, SPI);
  }
  if (!ethStarted) {
    Serial.println("  -> FAIL: W5500 did not answer on SPI. Check 3V3A, X1 (25 MHz), ETH_RST, CS.");
    return false;
  }
  Serial.printf("  MAC %s, driver started. Plug a cable: link/IP messages follow.\n",
                ETH.macAddress().c_str());
  Serial.println("  -> PASS (SPI). Link quality depends on the EXRES1 12.4k fix.");
  return true;
}

static bool testCAN() {
  Serial.println("[CAN] TWAI self-reception through the ISO1042 (250 kbit/s)");
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_NO_ACK);
  twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK || twai_start() != ESP_OK) {
    Serial.println("  -> FAIL (driver)");
    twai_driver_uninstall();
    return false;
  }
  twai_message_t m = {};
  m.identifier = 0x123;
  m.self = 1;
  m.data_length_code = 2;
  m.data[0] = 0xA5;
  m.data[1] = 0x5A;
  bool ok = false;
  if (twai_transmit(&m, pdMS_TO_TICKS(100)) == ESP_OK) {
    twai_message_t r;
    ok = twai_receive(&r, pdMS_TO_TICKS(200)) == ESP_OK && r.identifier == 0x123 && r.data[0] == 0xA5;
  }
  twai_status_info_t s;
  twai_get_status_info(&s);
  twai_stop();
  twai_driver_uninstall();
  Serial.printf("  tx_err=%lu rx_err=%lu bus_err=%lu\n", (unsigned long)s.tx_error_counter,
                (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count);
  Serial.printf("  -> %s\n", ok ? "PASS (frame went out through the transceiver and came back)"
                                : "FAIL: check ISO_CAN+ (5 V on C61), SW4 termination ON, R91/R92");
  return ok;
}

static void rs485Send(const String &txt) {
  digitalWrite(PIN_485_DIR, HIGH);
  delayMicroseconds(50);
  Serial1.print(txt);
  Serial1.print("\r\n");
  Serial1.flush();
  delayMicroseconds(50);
  digitalWrite(PIN_485_DIR, LOW);
  Serial.println("[485] sent. Watch it on a USB-RS485 adapter at 115200 8N1.");
}

static void runAll() {
  Serial.println("\n================ LibrePLC32 bring-up self-test ================");
  int pass = 0, total = 0;
  auto r = [&](bool ok) { total++; if (ok) pass++; };
  r(testI2C());
  r(testExpander());
  r(testAnalog());
  r(testRTC());
  r(testAHT());
  Serial.println("[DI] opto inputs");
  printDI();
  r(testSD());
  r(testEthernet());
  r(testCAN());
  Serial.printf("================ %d / %d passed ================\n", pass, total);
  Serial.println("RS-485 needs an external adapter: 'rs485 hello'. Type 'help'.");
  digitalWrite(PIN_LED1, pass == total);
}

static void help() {
  Serial.println(
      "commands:\n"
      "  test                 run the full self-test again\n"
      "  scan                 I2C scan\n"
      "  power                eFuse total current + output currents\n"
      "  di                   read the 4 digital inputs\n"
      "  watch                toggle live DI / fault / current print every 0.5 s\n"
      "  out <1-4> <0|1>      switch high-side output (CN13.1, CN13.2, CN14.1, CN14.2)\n"
      "  relay <1|2> <0|1>    switch relay\n"
      "  rtc                  show time, backup status\n"
      "  rtc set YYYY-MM-DD HH:MM:SS\n"
      "  rtc bsm              enable coin-cell switchover (stored in RTC EEPROM)\n"
      "  aht                  temperature / humidity\n"
      "  sd                   microSD test\n"
      "  eth                  Ethernet status\n"
      "  can                  CAN self-reception test\n"
      "  rs485 <text>         send a line on RS-485 (115200 8N1)");
}

static void handle(String line) {
  line.trim();
  if (!line.length()) return;
  int a, b;
  if (line == "help") help();
  else if (line == "test") runAll();
  else if (line == "scan") testI2C();
  else if (line == "power") testAnalog();
  else if (line == "di") printDI();
  else if (line == "watch") { watchMode = !watchMode; Serial.printf("watch %s\n", watchMode ? "on" : "off"); }
  else if (sscanf(line.c_str(), "out %d %d", &a, &b) == 2 && a >= 1 && a <= 4) {
    uint8_t bit = 1 << (a - 1);
    if (b) tcaOut0 |= bit; else tcaOut0 &= ~bit;
    Serial.printf("output %d %s: %s\n", a, b ? "ON" : "OFF", tcaApply() ? "ok" : "I2C error");
  } else if (sscanf(line.c_str(), "relay %d %d", &a, &b) == 2 && (a == 1 || a == 2)) {
    uint8_t bit = a == 1 ? 0x40 : 0x80;
    if (b) tcaOut1 |= bit; else tcaOut1 &= ~bit;
    Serial.printf("relay %d %s: %s\n", a, b ? "ON" : "OFF", tcaApply() ? "ok" : "I2C error");
  } else if (line == "rtc") rtcPrint();
  else if (line == "rtc bsm") { Serial.println(rtcEnableBackup() ? "backup switchover enabled and saved" : "failed"); rtcPrint(); }
  else if (line.startsWith("rtc set ")) Serial.println(rtcSet(line.substring(8)) ? "time set" : "format: rtc set 2026-12-20 14:30:00");
  else if (line == "aht") testAHT();
  else if (line == "sd") testSD();
  else if (line == "eth") {
    Serial.printf("started=%d link=%d ip=%s\n", ethStarted, ethLinked, ETH.localIP().toString().c_str());
  } else if (line == "can") testCAN();
  else if (line.startsWith("rs485 ")) rs485Send(line.substring(6));
  else Serial.println("unknown command, type 'help'");
}

// ================================================================ setup / loop
void setup() {
  pinMode(PIN_LED0, OUTPUT);
  pinMode(PIN_LED1, OUTPUT);
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);  // keep the SD card off the bus while the W5500 starts
  pinMode(PIN_ETH_CS, OUTPUT);
  digitalWrite(PIN_ETH_CS, HIGH);
  for (int p : PIN_DI) pinMode(p, INPUT);
  // No external pull-ups on these on the prototype:
  pinMode(PIN_ADC_RDY, INPUT_PULLUP);
  pinMode(PIN_SD_CD, INPUT_PULLUP);
  pinMode(PIN_RTC_INT, INPUT);
  pinMode(PIN_MUX_INT, INPUT);
  pinMode(PIN_485_DIR, OUTPUT);
  digitalWrite(PIN_485_DIR, LOW);  // receive

  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);  // wait for the USB console

  Wire.begin(PIN_SDA, PIN_SCL, 100000);
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI);
  Serial1.begin(115200, SERIAL_8N1, PIN_485_RX, PIN_485_TX);

  static const char *reasons[] = {"unknown", "power-on", "external pin", "software", "panic/crash",
                                  "interrupt watchdog", "task watchdog", "other watchdog", "deep sleep",
                                  "BROWN-OUT", "SDIO", "USB", "JTAG", "eFuse", "power glitch", "CPU lockup"};
  int rr = (int)esp_reset_reason();
  Serial.printf("\nreset reason: %s\n", rr >= 0 && rr < 16 ? reasons[rr] : "?");
  runAll();
}

void loop() {
  static String line;
  static uint32_t tBlink = 0, tWatch = 0;
  static int lastDI = -1;

  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { handle(line); line = ""; }
    else line += c;
  }

  while (Serial1.available()) {  // anything arriving on RS-485
    Serial.printf("[485 rx] %c\n", Serial1.read());
  }

  if (millis() - tBlink > 500) {  // heartbeat on S_LED0
    tBlink = millis();
    digitalWrite(PIN_LED0, !digitalRead(PIN_LED0));
  }

  int di = 0;
  for (int i = 0; i < 4; i++) di |= digitalRead(PIN_DI[i]) << i;
  if (di != lastDI) {
    if (lastDI >= 0) { Serial.print("[DI] change:"); printDI(); }
    lastDI = di;
  }

  if (watchMode && millis() - tWatch > 500) {
    tWatch = millis();
    float v = 0;
    adsRead(2, v);
    int f = tcaOk ? tcaFaults() : -1;
    Serial.printf("DI=%d%d%d%d  FLT=0x%X  I_total=%.2f A\n", di & 1, (di >> 1) & 1, (di >> 2) & 1,
                  (di >> 3) & 1, f, v / IMON_V_PER_A);
  }
}
