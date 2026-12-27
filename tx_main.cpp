#include "Arduino.h"
#include "stdint.h"
#include "stdio.h"
#include "esp_phy_init.h"
#include "esp_phy_cert_test.h"

// dont do anything stupid xd

extern "C" {
void ram_start_tx_tone(int tone1_en, int freq_1_mhz, int tone1_atten, int tone2_en, int freq_2_mhz, int tone2_atten);
void set_chan_freq_sw_start(uint8_t chan_freq, int16_t freq_offset, uint8_t crystal_select);
void set_chanfreq(unsigned mhz, unsigned mode);
void rom_set_rf_freq_offset(unsigned crystal, unsigned mhz, int offset);
uint8_t ram_chip_i2c_readReg(uint8_t block, uint8_t host_id, uint8_t reg_add);
void ram_chip_i2c_writeReg(uint8_t block, uint8_t host_id, uint8_t reg_add, uint8_t data);
extern uint8_t phy_wifi_pll_track_en, phy_bt_pll_track_en, phy_force_wifi_chan_en, force_hw_set_freq_flag, phy_set_most_tpw_disbg;
}

static const uint8_t SDM_BLOCK = 0x63, SDM_HOST = 0, PLL_BLOCK = 0x62, PLL_HOST = 1, DIV_BLOCK = 0x65, DIV_HOST = 4;
static const int ATTEN_MAX = 123, BOOT_CHAN = 37;
static const double F_MIN = 1804.0, F_MAX = 2909.0;
static const double F_SOLID_MIN = 1810.0, F_SOLID_MAX = 2900.0;
static const double CAL_WINDOW_MHZ = 10.0;

static int g_atten = ATTEN_MAX;
static uint32_t g_xtal = 40;
static uint32_t g_word = 0;
static double g_cal_mhz = 0;
static double g_mhz = 2400.0 + BOOT_CHAN;
static bool g_table = false, g_div56 = false;
static bool g_r0_saved = false, g_r2_saved = false;
static uint8_t g_reg62_0 = 0, g_reg62_2 = 0;

struct Tuned {
    uint32_t us, word;
    double actual;
    uint8_t r7;
};

static uint8_t pll_read(uint8_t reg) { return ram_chip_i2c_readReg(PLL_BLOCK, PLL_HOST, reg); }
static void pll_write(uint8_t reg, uint8_t val) { ram_chip_i2c_writeReg(PLL_BLOCK, PLL_HOST, reg, val); }
static uint8_t sdm_read(uint8_t reg) { return ram_chip_i2c_readReg(SDM_BLOCK, SDM_HOST, reg); }
static void sdm_write(uint8_t reg, uint8_t val) { ram_chip_i2c_writeReg(SDM_BLOCK, SDM_HOST, reg, val); }

static void lo_divider(bool alt) {
    uint8_t v = ram_chip_i2c_readReg(DIV_BLOCK, DIV_HOST, 0);
    ram_chip_i2c_writeReg(DIV_BLOCK, DIV_HOST, 0, alt ? (uint8_t)(v | 0x10u) : (uint8_t)(v & ~0x10u));
    g_div56 = alt;
}

static void lo_restore(void) {
    if (g_r2_saved) { pll_write(2, g_reg62_2); g_r2_saved = false; }
    if (g_div56) lo_divider(false);
    if (g_r0_saved) { pll_write(0, g_reg62_0); g_r0_saved = false; }
}

static void calibrate(double mhz, bool table, bool alt) {
    lo_restore();
    if (table) {
        int chan = constrain((int)lround(mhz - 2400.0), 0, 83);
        set_chan_freq_sw_start((uint8_t)chan, 0, 0);
        g_cal_mhz = 2400.0 + chan;
    } else {
        unsigned whole = (unsigned)lround(mhz);
        unsigned pll_khz = whole * (alt ? 1200u : 1000u);
        int offset = (int)(((pll_khz % 1000u) * 1024u + 500u) / 1000u);
        lo_divider(false);
        set_chanfreq(2412, 0);
        g_reg62_0 = pll_read(0);
        g_r0_saved = true;
        pll_write(0, (uint8_t)(g_reg62_0 & ~0x80u));
        rom_set_rf_freq_offset(g_xtal == 26 ? 1 : g_xtal == 24 ? 2 : 0, pll_khz / 1000u, offset);
        lo_divider(alt);
        delayMicroseconds(100);
        g_cal_mhz = whole;
    }
    g_table = table;
    g_word = ((uint32_t)sdm_read(3) << 16) | ((uint32_t)sdm_read(4) << 8) | sdm_read(5);
}

static bool in_range(double mhz) { return mhz >= F_MIN && mhz <= F_MAX; }
static bool use_table(double mhz) { return mhz >= 2400.0 && mhz <= 2483.5; }
static bool use_alt(double mhz) { return mhz < 2210.0; }
static double sdm_step(bool alt) { return g_xtal * (alt ? 0.625 : 0.75); }
static uint32_t sdm_word(double mhz, bool alt) { return (uint32_t)llround((mhz / sdm_step(alt) - 32.0) * 65536.0); }

static void write_word(uint32_t word) {
    uint32_t diff = word ^ g_word;
    if (diff & 0xff0000) sdm_write(3, (uint8_t)(word >> 16));
    if (diff & 0x00ff00) sdm_write(4, (uint8_t)(word >> 8));
    if (diff & 0x0000ff) sdm_write(5, (uint8_t)word);
    g_word = word;
}

static Tuned set_freq(double mhz) {
    Tuned t = {};
    uint32_t t0 = micros();
    bool table = use_table(mhz);
    bool alt = use_alt(mhz);
    if (g_cal_mhz == 0 || fabs(mhz - g_cal_mhz) > CAL_WINDOW_MHZ || table != g_table || alt != g_div56) {
        calibrate(mhz, table, alt);
    }
    double step_mhz = sdm_step(alt);
    uint32_t word = sdm_word(mhz, alt);
    write_word(word);
    uint8_t r7 = pll_read(7);
    if (mhz < F_SOLID_MIN && (r7 & 0x30)) {
        if (!g_r2_saved) { g_reg62_2 = pll_read(2); g_r2_saved = true; }
        pll_write(2, 0x8f);
        delayMicroseconds(300);
        r7 = pll_read(7);
    }
    g_mhz = mhz;
    t.us = micros() - t0;
    t.word = word;
    t.actual = (word / 65536.0 + 32.0) * step_mhz;
    t.r7 = r7;
    return t;
}

static void report(const Tuned &t, double mhz) {
    Serial.printf("%u us %.6f MHz word=0x%06x r7=%02x %s%s\n", (unsigned)t.us, t.actual, (unsigned)t.word, t.r7,
                  (t.r7 & 0x30) ? "OUT OF RANGE" : "ok", (mhz < F_SOLID_MIN || mhz > F_SOLID_MAX) ? " stretch" : "");
}

static void tune(double mhz) {
    if (!in_range(mhz)) { Serial.println("range is 1804..2910"); return; }
    report(set_freq(mhz), mhz);
}

static void help(void) {
    Serial.print("f <MHz>    1804..2910, decimals allowed\na <0-123>  tone attenuation\n?          help\n");
}

static void handle(const char *s) {
    double mhz = 0;
    int atten = 0;
    switch (s[0]) {
    case 'f':
        if (sscanf(s + 1, "%lf", &mhz) != 1) { Serial.println("usage: f <MHz>"); break; }
        tune(mhz);
        break;
    case 'a':
        if (sscanf(s + 1, "%d", &atten) != 1 || atten < 0 || atten > ATTEN_MAX) { Serial.println("usage: a <0-123>"); break; }
        g_atten = atten;
        ram_start_tx_tone(1, 0, g_atten, 0, 0, 0);
        Serial.printf("atten %d\n", g_atten);
        break;
    case '?':
        help();
        break;
    default:
        Serial.println("? for help");
        break;
    }
}

void setup() {
    Serial.begin(115200);
    delay(500);
    g_xtal = getXtalFrequencyMhz();
    esp_phy_rftest_config(1);
    esp_phy_enable(PHY_MODEM_WIFI);
    esp_phy_wifi_tx_tone(1, 6, 0);
    phy_wifi_pll_track_en = 0; phy_bt_pll_track_en = 0; phy_force_wifi_chan_en = 1; force_hw_set_freq_flag = 1; phy_set_most_tpw_disbg = 1;
    ram_start_tx_tone(1, 0, g_atten, 0, 0, 0);
    set_chan_freq_sw_start((uint8_t)BOOT_CHAN, 0, 0);
    Serial.printf("ready, xtal %u MHz, atten %d\n", (unsigned)g_xtal, g_atten);
    help();
}

void loop() {
    static char buf[64];
    static size_t len = 0;
    while (Serial.available()) {
        char ch = (char)Serial.read();
        if (ch != '\r' && ch != '\n') { if (len < sizeof(buf) - 1) buf[len++] = ch; continue; }
        buf[len] = 0;
        if (len) handle(buf);
        len = 0;
    }
}
