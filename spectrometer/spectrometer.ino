#include <esp_camera.h>
#include <Arduino_GFX_Library.h>
#include "TCA9554.h"
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include "img_converters.h"

// ============================================================
// DISPLAY CONFIGURATION (Your Working Setup)
// ============================================================
#define LCD_QSPI_CS   12
#define LCD_QSPI_CLK  5
#define LCD_QSPI_D0   1
#define LCD_QSPI_D1   2
#define LCD_QSPI_D2   3
#define LCD_QSPI_D3   4
#define ROTATION      0
#define GFX_BL        6

TCA9554 TCA(0x20);

Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_QSPI_CS, LCD_QSPI_CLK, LCD_QSPI_D0, LCD_QSPI_D1, LCD_QSPI_D2, LCD_QSPI_D3);
Arduino_GFX *g = new Arduino_AXS15231B(bus, -1 /* RST */, 0 /* rotation */, false, 320, 480);
Arduino_Canvas *gfx = new Arduino_Canvas(320, 480, g, 0, 0, ROTATION);

// ============================================================
// RGB565 COLOR DEFINES (raw hex - named constants not reliable here)
// ============================================================
#define BLACK       0x0000
#define WHITE       0xFFFF
#define RED         0xF800
#define GREEN       0x07E0
#define BLUE        0x001F
#define YELLOW      0xFFE0
#define CYAN        0x07FF
#define MAGENTA     0xF81F
#define ORANGE      0xFD20
#define PURPLE      0x8010
#define PINK        0xFE19
#define BROWN       0xA145
#define DARKGREY    0x4A69
#define LIGHTGREY   0xC618
#define DARKGREEN   0x0320
#define DARKBLUE    0x0010
#define MAROON      0x7800
#define OLIVE       0x7BE0
#define NAVY        0x000F
#define TEAL        0x0410
#define SILVER      0xC618
#define GOLD        0xFEA0

#define RGB565(r, g, b) ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))

// ============================================================
// CAMERA PIN DEFINITIONS (ESP32-S3-Touch-LCD-3.5B)
// ============================================================
#define PWDN_GPIO_NUM     -1
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM     38
#define SIOD_GPIO_NUM      8
#define SIOC_GPIO_NUM      7
#define Y9_GPIO_NUM       21
#define Y8_GPIO_NUM       39
#define Y7_GPIO_NUM       40
#define Y6_GPIO_NUM       42
#define Y5_GPIO_NUM       46
#define Y4_GPIO_NUM       48
#define Y3_GPIO_NUM       47
#define Y2_GPIO_NUM       45
#define VSYNC_GPIO_NUM    17
#define HREF_GPIO_NUM     18
#define PCLK_GPIO_NUM     41

// I2C for the TCA9554 IO expander and the AXS15231B touch panel.
// On this board both sit on 8/7 - the same pads as the camera SCCB, NOT
// on 21/22 (21 is camera D7, so the touch IC never answered there).
#define I2C_SDA_GPIO       8
#define I2C_SCL_GPIO       7

// ============================================================
// SPECTROMETER SETTINGS
// ============================================================
#define FRAME_WIDTH       640
#define FRAME_HEIGHT      480
#define PIXEL_FORMAT      PIXFORMAT_RGB565

// Reading the CENTER COLUMN down every row (vertical spectrum).
// The grating in this build disperses the spectrum vertically, so the
// measured axis is the image row (0 = top .. FRAME_HEIGHT-1 = bottom).
#define CENTER_COL        (FRAME_WIDTH / 2)
#define COL_AVG_RANGE     10      // average this many columns left+right of CENTER_COL
#define SPECTRUM_LEN      FRAME_HEIGHT

// Set to 1 if the spectrum appears reversed on screen (red at the wrong
// end); this flips the row order without touching anything else.
// This is only the power-on default: the firmware can auto-detect the
// blue/red ends at runtime and the web page has a Flip button, so a
// camera mounted the other way round does not need a reflash.
#define SPECTRUM_INVERT   0

// Auto-detect the row order from the red/blue ends of the first usable
// frame (and during axis calibration). Set to 0 to keep the compile-time
// SPECTRUM_INVERT default until the web Flip button is used.
#define SPECTRUM_AUTO_ORIENT 1

#define TEMPORAL_FRAMES   4
#define SMOOTH_WINDOW     7

// How often the spectrum is re-measured and the LCD is refreshed.
#define FRAME_INTERVAL_MS 300

// Manual exposure & gain (tune these for your light source)
#define MANUAL_EXPOSURE   300
#define MANUAL_GAIN       0

// Onboard BOOT button: short press = predict, long press = dark frame
#define DARKFRAME_BUTTON_PIN  0
#define DARKFRAME_HOLD_MS     1500

// Optional third button for axis calibration (spectrum tilt/offset).
// Set to the GPIO number once the button is wired; -1 disables it.
// /calibrate on the web page works without any button.
#define CAL_BUTTON_PIN        -1

// How the R/G/B channels are combined into the single displayed /
// recorded intensity value (see combineForDisplay()).
// COMBINE_AVERAGE is the default for spectrometry: it weights every
// wavelength equally. Rec.709 luma gives blue only 7.2 %, which made a
// bright blue band look almost flat on the graph; keep the luma modes
// only if you deliberately want perceived-brightness values.
#define COMBINE_REC709        0
#define COMBINE_REC601        1
#define COMBINE_AVERAGE       2
#define COMBINE_MODE          COMBINE_AVERAGE

// Optional per-channel gains for COMBINE_AVERAGE (1.0 = no correction).
// Only change these after measuring a broadband white reference; the
// dataset and any trained model must be rebuilt afterwards.
// #define COMBINE_GAIN_R     1.0f
// #define COMBINE_GAIN_G     1.0f
// #define COMBINE_GAIN_B     1.0f

// Number of points sent to the web graph. The firmware averages each
// bin instead of picking one sample, so narrow lines are not skipped.
#define WEB_SPECTRUM_POINTS   160

// Two-point wavelength calibration.
// Default (uncalibrated) mapping spreads the whole sensor column over
// the visible range: row 0 = 380 nm, last row = 700 nm, so every graph,
// CSV column and model input is expressed in 380-700 nm.
// After measuring real reference lines (e.g. a fluorescent tube's
// 405 nm and 546 nm peaks) replace CAL_PIXEL_1/2 with those row indices;
// the axis then follows the real dispersion instead of this placeholder.
#define CAL_PIXEL_1           0
#define CAL_NM_1              380.0f
#define CAL_PIXEL_2           (SPECTRUM_LEN - 1)
#define CAL_NM_2              700.0f

// Hard limits used by the pipeline/UI: values outside this window are
// not part of the measurement.
#define SPEC_NM_MIN           380.0f
#define SPEC_NM_MAX           700.0f

// Touch panel (AXS15231B integrated touch controller on the shared
// Wire bus). Set TOUCH_ENABLE 0 if the controller is not detected.
#define TOUCH_ENABLE          1
#define TOUCH_I2C_ADDR        0x3B
#define TOUCH_POLL_MS         60

// Axis auto-tracking per frame. 0 = the yellow line only moves when a
// calibration is requested (button, serial 'c' or /calibrate); set to 1
// to let it follow the band continuously again.
#define AXIS_AUTO_DETECT      0

// Display layout (x=position, y=intensity)
#define DISP_WIDTH        320
#define DISP_HEIGHT       480
#define GRAPH_LEFT        35
#define GRAPH_RIGHT       (DISP_WIDTH - 10)
#define GRAPH_WIDTH       (GRAPH_RIGHT - GRAPH_LEFT)
#define GRAPH_TOP         50
#define GRAPH_HEIGHT      240
#define GRAPH_BOTTOM      (GRAPH_TOP + GRAPH_HEIGHT)
#define COLORBAR_Y        (GRAPH_BOTTOM + 25)
#define COLORBAR_HEIGHT   20
#define TEXT_Y            (COLORBAR_Y + 35)

// Display-only scale (NOT a data clamp - see spectrum_processing.h).
// Raw R/G/B channel values coming off an 8-bit sensor are 0-255 each,
// but after temporal+moving average they can still legitimately sit
// anywhere in that range; 300 gives a bit of headroom above 255 so a
// bright peak doesn't visually clip against the top of the graph.
// Tune this to your light source if peaks look cut off (see the
// on-screen warning that appears when a real value exceeds this).
#define DISPLAY_MAX_INTENSITY  300.0f

// Graph mode for the LCD: 0 = wavelength (nm) on x, 1 = pixel row on x.
// The GRAPH button in the top strip toggles it at runtime.
int graphMode = 0;

// Camera settings applied to the sensor and persisted in NVS. The web
// panel and the on-screen CAMERA menu both edit these values.
struct CameraSettings {
    int exposure;    // aec_value
    int gain;        // agc_gain
    int brightness;  // -2..2
    int contrast;    // -2..2
    int saturation;  // -2..2
    int sharpness;   // -2..2
    int denoise;     // 0..6
    int hmirror;     // 0/1
    int vflip;       // 0/1
};

CameraSettings camSettings = {
    MANUAL_EXPOSURE, MANUAL_GAIN, 0, 0, 0, -2, 0, 0, 0
};

// Deferred NVS write for camera changes (a burst of taps costs one write).
bool          camSavePending = false;
unsigned long camSaveAt      = 0;

// Deferred camera re-init. Writing sensor registers directly after
// initTouch() hangs ~1 s per setter (SCCB's bus lost pads 8/7 to Arduino
// Wire), so /cam/set only saves NVS + queues this flag; loop() restarts
// the camera (initCamera applies again, then initTouch re-owns the pads).
bool          camApplyPending = false;
unsigned long camApplyAt      = 0;

// The x-axis is wavelength in nm via the 2-point calibration above
// (placeholder until real reference lines are measured). Colors are
// cosmetic (see wavelengthToRGB()).

#include "model_weights.h"
#include "spectrum_processing.h"
#include "display.h"

// ============================================================
// WEB SERVER CONFIGURATION (AP mode)
// ============================================================
const char* ssid     = "ITIM-project";
const char* password = "itimsarapark";
WebServer server(80);
DNSServer dnsServer;
Preferences axisPrefs;
Preferences camPrefs;
// Diagnostic listener: tells us when a browser tries HTTPS (port 443)
// instead of plain HTTP, which is a common reason "the page never loads".
WiFiServer httpsProbe(443);

#include "inference.h"
#include "dataset.h"
#include "touch.h"

// Give the Arduino loop task extra headroom when the core supports it
// (the spectrum pipeline, JPEG conversion and web handlers all run here).
// The large scratch buffers have been moved off the stack, so this is
// only a safety margin.
#ifdef SET_LOOP_TASK_STACK_SIZE
SET_LOOP_TASK_STACK_SIZE(16 * 1024);
#endif

// ============================================================
// REFERENCE-LAMP PRESETS
// ============================================================
// Used by the on-screen calibration menu. Kept above every function
// because the Arduino IDE generates prototypes for the .ino functions
// at the top of the file - a type declared further down is not visible
// there ("'LampPreset' does not name a type").
struct LampPreset {
    const char *name;
    const float *lines;
    int count;
};

// ---- Reference lamps ---------------------------------------------------
// The table below is the single place to register reference lamps: the web
// panel's Lamp dropdown, Auto match and the on-screen "Lamp preset" row all
// read it. When the table has no usable entry the web shows
// "(no lamps yet)" and the menu shows "(none)", so calibrate by hand
// (Find peaks -> click a peak -> type its known wavelength).
//
// TO ADD A LAMP: write its known emission lines in nm, then add one row to
// LAMP_PRESETS right below with LAMP_ENTRY (it counts the lines for you).
// C arrays have no .size(), so LAMP_ENTRY uses sizeof internally:
//
//   static const float LAMP_NEON_NM[] = {585.2f, 588.2f, 594.5f,
//                                        614.3f, 640.2f, 650.7f, 667.8f};
//   LAMP_ENTRY("Neon", LAMP_NEON_NM),   // == {"Neon", LAMP_NEON_NM, 7}
//
// (std::array gives .size(), but the table would then need .data() and a
// dynamic initialiser - plain arrays + LAMP_ENTRY keep it a constant table.)
//
// A lamp needs at least 2 lines (3+ spread over the range is better);
// entries with fewer lines are ignored by /cal/lamps, /cal/match and the
// on-screen "Lamp preset" row.
static const float LAMP_NM[] = {436.0f, 546.0f, 611.0f};

#define LAMP_ENTRY(name, arr) { name, arr, (int)(sizeof(arr) / sizeof((arr)[0])) }

static const LampPreset LAMP_PRESETS[] = {
    LAMP_ENTRY("LAMP", LAMP_NM),
};
static const int LAMP_PRESET_COUNT = (int)(sizeof(LAMP_PRESETS) / sizeof(LAMP_PRESETS[0]));

static bool lampPresetAvailable(int i) {
    return i >= 0 && i < LAMP_PRESET_COUNT &&
           LAMP_PRESETS[i].lines != nullptr && LAMP_PRESETS[i].count >= 2;
}

// Next usable preset (wraps). Returns `from` when nothing is defined.
static int nextLampPreset(int from) {
    for (int k = 1; k <= LAMP_PRESET_COUNT; k++) {
        const int i = (from + k) % LAMP_PRESET_COUNT;
        if (lampPresetAvailable(i)) return i;
    }
    return from;
}

// Lamp matcher tuning (also used by the web preview to flag weak matches).
#define LAMP_TOL_ROWS    4.0f
#define LAMP_MERGE_NM    3.5f
#define LAMP_MAX_PEAKS   16
#define LAMP_MIN_SPAN_NM 50.0f

// Timestamp of the last completed spectrum measurement. /record rejects
// requests when this is stale so a sample can't be saved with old data.
unsigned long lastSpectrumMs = 0;

// Shared data for web endpoint (updated in loop, read by handler)
float webPeakPos  = 0;   // peak position (pixel index), not wavelength
float webMaxVal   = 0;   // real (unclamped) max intensity value
float webFPS      = 0;

// True once the row order came from NVS or was detected/flipped. Until
// then the loop tries detectSpectrumOrientation() on new frames.
bool spectrumInvertKnown = false;

// ============================================================
// HTML WEB PAGE (stored in PROGMEM)
// ============================================================
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>ESP32-S3 Spectrometer</title>
<style>
body { background: #0a0a0f; color: #e0e0e0; font-family: 'Segoe UI', Arial, sans-serif; margin: 0; padding: 20px; }
h1 { color: #00d4ff; margin-bottom: 8px; }
.sub { color: #666; font-size: 14px; margin-bottom: 20px; }
.container { max-width: 700px; margin: 0 auto; }
.info { display: flex; gap: 12px; margin-bottom: 20px; flex-wrap: wrap; }
.box { background: #151520; padding: 15px; border-radius: 8px; flex: 1; min-width: 120px; border-left: 3px solid #ffaa00; }
.box h3 { margin: 0 0 8px 0; color: #ffaa00; font-size: 13px; text-transform: uppercase; }
.box div { font-size: 22px; color: #fff; font-weight: bold; }
#spectrumCanvas { background: #000; border: 1px solid #333; width: 100%; height: 300px; display: block; margin-bottom: 20px; border-radius: 4px; }
#pixelCanvas { background: #000; border: 1px solid #333; width: 100%; height: 280px; display: block; margin-bottom: 20px; border-radius: 4px; }
#calSavedTable { margin-top: 8px; }
#calSavedTable .srow { display: flex; gap: 12px; padding: 3px 6px; border-bottom: 1px solid #1d2b36; font-size: 12px; color: #cfe6f5; }
#calSavedTable .srow span:first-child { color: #00ff88; font-weight: bold; min-width: 60px; }
.cam-box { background: #151520; padding: 15px; border-radius: 8px; position: relative; }
.cam-box h3 { margin: 0 0 10px 0; color: #00ff88; }
.cam-wrap { position: relative; max-width: 700px; display: flex; gap: 6px; align-items: stretch; }
.cam-img-wrap { position: relative; flex: 1; min-width: 0; }
#camImg { width: 100%; border: 1px solid #333; display: block; border-radius: 4px; background: #000; }
.cam-ruler { position: relative; flex: 0 0 46px; width: 46px; border-left: 1px solid #2f6b93; }
.cam-ruler .tick { position: absolute; right: 0; width: 10px; border-top: 1px solid #00c070; }
.cam-ruler .tick span { position: absolute; right: 12px; top: -7px; font-size: 10px; color: #00ff88; white-space: nowrap; }
.cam-rowline { position: absolute; left: 0; right: 0; height: 0; border-top: 1px dashed #ffdd00; pointer-events: none; display: none; }
.cam-rowline span { position: absolute; right: 4px; top: -16px; background: rgba(10,20,28,0.92); color: #ffdd00; font-size: 11px; padding: 1px 5px; border: 1px solid #2f6b93; white-space: nowrap; }
.status { color: #666; font-size: 12px; margin-top: 10px; }
.row { display: flex; gap: 10px; align-items: center; flex-wrap: wrap; }
.row input { background: #0a0a0f; color: #fff; border: 1px solid #444; border-radius: 4px; padding: 6px 8px; width: 110px; }
.row button { background: #1c3b52; color: #bde8ff; border: 1px solid #2f6b93; border-radius: 4px; padding: 7px 12px; cursor: pointer; font-size: 13px; }
.row button:hover { background: #265172; }
.row select { background: #0a0a0f; color: #fff; border: 1px solid #444; border-radius: 4px; padding: 6px 8px; font-size: 13px; }
#peakTable { margin-top: 10px; }
#peakTable .prow { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; padding: 4px 6px; border-bottom: 1px solid #1d2b36; font-size: 12px; cursor: pointer; }
#peakTable .prow:hover { background: #101d26; }
#peakTable .prow.sel { background: #143246; }
#peakTable .plabel { min-width: 250px; color: #cfe6f5; }
#peakTable .pnum { font-weight: bold; color: #ffdd00; min-width: 22px; }
#peakTable input { background: #0a0a0f; color: #fff; border: 1px solid #444; border-radius: 4px; padding: 4px 6px; font-size: 12px; width: 90px; }
#peakTable select { background: #0a0a0f; color: #fff; border: 1px solid #444; border-radius: 4px; padding: 4px 6px; font-size: 12px; }
#peakTable .stag { color: #00c070; font-size: 11px; }
</style>
</head>
<body>
<div class="container">
<h1>ESP32-S3 Spectrometer</h1>
<div class="sub">Live Spectrum + Web Camera | <span id="conn">Connecting...</span></div>
<div class="info">
  <div class="box"><h3>Peak Wavelength</h3><div id="peak">-- nm</div></div>
  <div class="box"><h3>Max Intensity</h3><div id="max">--</div></div>
  <div class="box"><h3>Concentration</h3><div id="conc">--</div></div>
  <div class="box"><h3>FPS</h3><div id="fps">--</div></div>
</div>
<div class="cam-box" style="margin-top:0">
  <h3>Wavelength calibration (manual)</h3>
  <div class="status" id="calStatus">Calibration: --</div>
  <div class="row">
    <label>Profile</label>
    <select id="calProfileSel"></select>
    <button id="calProfileLoadBtn">Load profile</button>
    <button id="calProfileDeleteBtn">Delete profile</button>
  </div>
  <div class="row" style="margin-top:8px">
    <input id="calProfileName" type="text" maxlength="31" placeholder="profile name" style="width:160px">
    <button id="calProfileSaveBtn">Save current as profile</button>
    <label><input id="calProfileOverwrite" type="checkbox"> Overwrite selected</label>
  </div>
  <div class="status" id="calProfileStatus">--</div>
  <div class="row">
    <label>Lamp</label>
    <select id="lampSel"></select>
    <button id="autoMatchBtn">Auto match</button>
  </div>
  <div class="row" style="margin-top:8px">
    <label>Sensitivity</label>
    <select id="sensSel">
      <option value="12,5,8">Weak lines</option>
      <option value="6,2,5" selected>Normal</option>
      <option value="3,1,3">Sensitive</option>
      <option value="1.5,0.5,2">Very sensitive</option>
    </select>
    <button id="findPeaksBtn">Find peaks</button>
    <button id="calResetBtn">Reset / uncalibrate</button>
    <button id="applyCalBtn">Apply calibration</button>
  </div>
  <div id="peakTable"></div>
  <div class="status" id="calSaved">Saved calibration points: --</div>
  <div id="calSavedTable"></div>
  <div class="row" style="margin-top:8px">
    <a href="/calibration.csv"><button>Download saved points (CSV)</button></a>
    <a href="/cal/peaks.csv"><button>Download detected peaks (CSV)</button></a>
  </div>
  <div class="row" style="margin-top:8px">
    <label>Manual</label>
    <input id="calPxInput" type="number" step="0.1" placeholder="row (px)" style="width:110px">
    <input id="calNmInput" type="number" step="0.1" placeholder="known nm" style="width:110px">
    <button id="calAddBtn">Add point</button>
  </div>
  <div class="status" id="selInfo">Click a peak on the graph or the camera image (or use ←/→) to select it.</div>
  <div class="status" id="calMsg">Press Find peaks, then click a peak in the graph or click the exact row on the camera image, and type its known wavelength (nm). The number on each marker is the same index as in the list. Assign at least 2 points (3+ lines spread across the graph is better), then press Apply. Points are stored in flash.</div>
</div>
<canvas id="spectrumCanvas" width="640" height="300"></canvas>
<div class="cam-box" style="margin-top:0">
  <h3>Pixel intensity (0-255)</h3>
  <div class="status" id="pxStatus">pixel: --</div>
  <div class="row" style="margin-bottom:10px">
    <a href="/pixels.csv"><button>Download pixel CSV (480 px)</button></a>
    <a href="/spectrum.csv"><button>Download spectrum CSV (no concentration)</button></a>
  </div>
  <canvas id="pixelCanvas" width="640" height="280"></canvas>
</div>
<div class="cam-box">
  <h3>ðŸ“· Camera Snapshot</h3>
  <div class="cam-wrap">
    <div class="cam-img-wrap">
      <img id="camImg" src="/capture" alt="Camera">
      <div id="camRowLine" class="cam-rowline" style="display:none">
        <span id="camRowLabel"></span>
      </div>
    </div>
    <div id="camRuler" class="cam-ruler"></div>
  </div>
  <div class="status" id="axisStatus">Auto-refreshes every 1 second. Yellow vertical line = measured center. Hover the image to show a row line, then click to pick that exact row (no auto-detect). The green ruler shows row 0-479.</div>
  <div class="row" style="margin-top:8px">
    <label><input id="camAxisToggle" type="checkbox" checked> Show detected axis</label>
    <button id="camDownloadBtn">Download image</button>
  </div>
</div>
<div class="cam-box" style="margin-top:20px">
  <h3>Camera controls</h3>
  <div class="row">
    <label>Exposure</label>
    <input id="camExp" type="number" step="10" style="width:90px">
    <label>Gain</label>
    <input id="camGain" type="number" step="1" style="width:70px">
  </div>
  <div class="row" style="margin-top:8px">
    <label>Brightness</label>
    <input id="camBri" type="number" step="1" style="width:70px">
    <label>Contrast</label>
    <input id="camCon" type="number" step="1" style="width:70px">
    <label>Saturation</label>
    <input id="camSat" type="number" step="1" style="width:70px">
  </div>
  <div class="row" style="margin-top:8px">
    <label>Sharpness</label>
    <input id="camSha" type="number" step="1" style="width:70px">
    <label>Denoise</label>
    <input id="camDen" type="number" step="1" style="width:70px">
    <label><input id="camHm" type="checkbox"> Mirror</label>
    <label><input id="camVf" type="checkbox"> V-flip</label>
  </div>
  <div class="row" style="margin-top:8px">
    <button id="camApplyBtn">Apply camera</button>
    <button id="camResetBtn">Reset camera</button>
    <button id="camRefreshBtn">Refresh</button>
    <a href="/cam?download=1"><button>Download settings</button></a>
  </div>
  <div class="status" id="camStatus">--</div>
</div>
<div class="cam-box" style="margin-top:20px">
  <h3>Axis trim (tilt / shift)</h3>
  <div class="status" id="trimStatus">a=-- b=--</div>
  <div class="row">
    <label>Tilt a</label>
    <button class="trim" data-da="-0.005" data-db="0">-0.005</button>
    <button class="trim" data-da="-0.001" data-db="0">-0.001</button>
    <button class="trim" data-da="0.001" data-db="0">+0.001</button>
    <button class="trim" data-da="0.005" data-db="0">+0.005</button>
  </div>
  <div class="row" style="margin-top:8px">
    <label>Shift b</label>
    <button class="trim" data-da="0" data-db="-10">-10 px</button>
    <button class="trim" data-da="0" data-db="-1">-1 px</button>
    <button class="trim" data-da="0" data-db="1">+1 px</button>
    <button class="trim" data-da="0" data-db="10">+10 px</button>
  </div>
  <div class="row" style="margin-top:8px">
    <label>Set a</label>
    <input id="axisAInput" type="number" step="0.001" value="0" style="width:90px">
    <label>b</label>
    <input id="axisBInput" type="number" step="1" value="0" style="width:90px">
    <button id="axisSetBtn">Apply</button>
  </div>
  <div class="row" style="margin-top:8px">
    <button id="trimResetBtn">Reset to center</button>
    <button id="trimSaveBtn">Save now</button>
  </div>
  <div class="status">Each click moves the line; check the yellow line in the snapshot. Edits are stored in flash 1.5 s after the last click.</div>
</div>
<div class="cam-box" style="margin-top:20px">
  <h3>Spectrum order (blue &lt;-&gt; red)</h3>
  <div class="status" id="orientStatus">Order: -- | combine: --</div>
  <div class="row">
    <button id="flipBtn">Flip spectrum</button>
    <button id="orientBtn">Auto detect order</button>
  </div>
  <div class="status">Graph x-axis must run blue (380 nm, left) to red (700 nm, right). Flip if the blue end is on the right. Auto detect looks at where the red/blue bands sit in the current frame.</div>
</div>
<div class="cam-box" style="margin-top:20px">
  <h3>ðŸ§ª Dataset</h3>
  <div class="row">
    <label for="concInput">Concentration</label>
    <input id="concInput" type="number" min="0" step="0.01" value="0">
    <button id="recordBtn">Record sample</button>
    <button id="calBtn">Calibrate axis</button>
    <button id="autoBtn">Auto align</button>
    <a id="dlLink" href="/dataset.csv"><button>Download CSV</button></a>
    <button id="clearBtn">Clear</button>
  </div>
  <div class="status" id="dsStatus">samples: --</div>
</div>
</div>
<script>
const canvas = document.getElementById('spectrumCanvas');
const ctx = canvas.getContext('2d');

// Calibration state from /data. The x-axis labels and line colour use
// the same piecewise map as the firmware, so a non-linear calibration
// is drawn correctly.
let calPoints = [];
let specLen = 480;
let curNmStart = 380, curNmEnd = 700;
let graphNmMin = 380, graphNmMax = 700;   // fixed graph x-axis (380-700)

// ---- Calibration peak picking state ----
let lampList = [];          // [{name, lines:[nm,...]}] from /cal/lamps
let detectedPeaks = [];     // [{px, nm, val, prom, use, line}]
let selPeak = -1;           // highlighted peak (-1 = none)
let hoverRow = -1;          // cursor row for the tooltip (-1 = off graph)
let lastSpec = null;        // last /data spectrum (for snapping / values)
let lastScale = 1;
let plotBox = { left: 45, right: 630, top: 10, bottom: 270 };

function pixelToNmJs(px) {
    let nm;
    if (calPoints.length >= 2) {
        const first = calPoints[0];
        const last = calPoints[calPoints.length - 1];
        if (px <= first[0]) {
            nm = first[1] + (calPoints[1][1] - first[1]) *
                 (px - first[0]) / (calPoints[1][0] - first[0]);
        } else if (px >= last[0]) {
            const a = calPoints[calPoints.length - 2];
            nm = last[1] + (last[1] - a[1]) *
                 (px - last[0]) / (last[0] - a[0]);
        } else {
            nm = last[1];
            for (let i = 0; i < calPoints.length - 1; i++) {
                const a = calPoints[i], b = calPoints[i + 1];
                if (px >= a[0] && px <= b[0]) {
                    nm = a[1] + (b[1] - a[1]) * (px - a[0]) / (b[0] - a[0]);
                    break;
                }
            }
        }
    } else {
        nm = curNmStart + (curNmEnd - curNmStart) * (px / (specLen - 1));
    }
    return nm;
}

// Fixed 380-700 graph axis: place a wavelength at its x position. Values
// outside the axis are clamped to the edges (the instrument is designed
// for 380-700 nm).
function nmToX(nm, left, gw) {
    const lo = graphNmMin, hi = graphNmMax;
    let t = (nm - lo) / (hi - lo);
    if (!isFinite(t)) t = 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return left + t * gw;
}

// Inverse of the wavelength mapping: graph x -> nearest spectrum row.
// Used by click/hover so picking a wavelength on the axis still selects
// the right pixel even when the calibration is reversed/non-linear.
function nmToRowJs(nm) {
    let bestRow = 0, bestD = 1e9;
    for (let r = 0; r < specLen; r++) {
        const d = Math.abs(pixelToNmJs(r) - nm);
        if (d < bestD) { bestD = d; bestRow = r; }
    }
    return bestRow;
}

// Cosmetic-only wavelength -> color mapping (380..780 nm), used for the
// graph line and the color gradient. Values outside the visible range are
// clamped by the firmware's calibration, so no extra handling here.
function nmToRGB(wl) {
    if (wl < 380) wl = 380;
    if (wl > 780) wl = 780;
    let r=0,g=0,b=0;
    if(wl<440){r=-(wl-440)/(440-380);b=1;}
    else if(wl<490){g=(wl-440)/(490-440);b=1;}
    else if(wl<510){g=1;b=-(wl-510)/(510-490);}
    else if(wl<580){r=(wl-510)/(580-510);g=1;}
    else if(wl<645){r=1;g=-(wl-645)/(645-580);}
    else {r=1;}
    let f=1;
    if(wl<420)f=0.3+0.7*(wl-380)/(420-380);
    else if(wl>700)f=0.3+0.7*(780-wl)/(780-700);
    return `rgb(${Math.floor(r*f*255)},${Math.floor(g*f*255)},${Math.floor(b*f*255)})`;
}

// data = real (unclamped) intensity values. scale = the display scale
// the firmware is currently using (same one shown on the LCD) so the
// web graph and LCD graph read consistently. A per-frame value above
// `scale` is clamped only for the on-screen pixel position - never in
// the underlying data. nmStart/nmEnd come from the on-device 2-point
// wavelength calibration.
function drawSpectrum(data, scale, nmStart, nmEnd) {
    const W = canvas.width, H = canvas.height;
    const left = 45, right = W - 10, top = 10, bottom = H - 30;
    const gw = right - left, gh = bottom - top;
    plotBox = { left: left, right: right, top: top, bottom: bottom };

    ctx.fillStyle = '#000';
    ctx.fillRect(0,0,W,H);

    ctx.strokeStyle = '#333';
    ctx.lineWidth = 1;
    for(let i=0;i<=5;i++){
        let y = bottom - (i*gh/5);
        ctx.beginPath();ctx.moveTo(left,y);ctx.lineTo(right,y);ctx.stroke();
    }
    for(let i=0;i<=8;i++){
        let x = left + (i*gw/8);
        ctx.beginPath();ctx.moveTo(x,top);ctx.lineTo(x,bottom);ctx.stroke();
    }

    ctx.strokeStyle = '#fff';
    ctx.lineWidth = 1.5;
    ctx.strokeRect(left,top,gw,gh);

    // Y axis labels (intensity, 0..scale)
    ctx.fillStyle = '#888';
    ctx.font = '11px Arial';
    ctx.textAlign = 'right';
    for(let i=0;i<=5;i++){
        let val = Math.round(i*scale/5);
        let y = bottom - (i*gh/5);
        ctx.fillText(val, left-5, y+4);
    }

    // X axis labels: fixed 380-700 nm scale. The curve is drawn by row
    // index; keeping the labels fixed means flipping the measurement does
    // not swap the axis. Calibration is still used for peak/nm readouts.
    ctx.textAlign = 'center';
    for(let i=0;i<=8;i++){
        let x = left + (i*gw/8);
        let nm = graphNmMin + (graphNmMax - graphNmMin) * i / 8;
        ctx.fillText(Math.round(nm), x, bottom+15);
    }
    ctx.fillText('Wavelength (nm) ' + Math.round(graphNmMin) + '-' +
                 Math.round(graphNmMax), left+gw/2, bottom+27);

    // Plot by wavelength, not raw row index: the calibration maps each
    // row to its nm, so peaks land on the correct 380-700 x position even
    // when the row order/calibration is reversed.
    let prevX=-1, prevY=-1;
    ctx.lineWidth = 2;
    for(let i=0;i<data.length;i++){
        let row = (data.length > 1) ? (i/(data.length-1))*(specLen-1) : 0;
        let nm = pixelToNmJs(row);
        let x = nmToX(nm, left, gw);
        let normalized = Math.min(1, Math.max(0, data[i]/scale));
        let y = bottom - normalized*gh;
        if(prevX>=0){
            ctx.strokeStyle = nmToRGB(nm);
            ctx.beginPath();ctx.moveTo(prevX,prevY);ctx.lineTo(x,y);ctx.stroke();
        }
        prevX=x; prevY=y;
    }

    // ---- Calibration overlay -------------------------------------------
    // Every detected peak gets a dashed marker plus a numbered badge at its
    // apex, so the graph and the peak table share the same index.
    // Green = wavelength assigned, grey = still unassigned,
    // yellow = selected (click / arrow keys).
    for (let i = 0; i < detectedPeaks.length; i++) {
        const p = detectedPeaks[i];
        if (p.px < 0 || p.px > specLen - 1) continue;
        const nm = pixelToNmJs(p.px);
        const x = nmToX(nm, left, gw);
        const isSel = (i === selPeak);
        const col = isSel ? '#ffdd00' : (p.line !== null ? '#00c070' : '#5f7d90');

        ctx.setLineDash([3, 3]);
        ctx.strokeStyle = col;
        ctx.lineWidth = isSel ? 2 : 1;
        ctx.beginPath(); ctx.moveTo(x, top); ctx.lineTo(x, bottom); ctx.stroke();
        ctx.setLineDash([]);

        const sc = (scale > 0) ? scale : 1;
        const vy = bottom - Math.min(1, Math.max(0, p.val / sc)) * gh;
        const by = Math.max(top + 11, Math.min(bottom - 11, vy - 13));
        ctx.beginPath();
        ctx.arc(x, by, 8, 0, Math.PI * 2);
        ctx.fillStyle = col;
        ctx.fill();
        ctx.strokeStyle = '#04121c';
        ctx.lineWidth = 1;
        ctx.stroke();
        ctx.fillStyle = '#04121c';
        ctx.font = 'bold 10px Arial';
        ctx.textAlign = 'center';
        ctx.fillText(String(i + 1), x, by + 3.5);
    }

    // Already stored calibration points: green triangles on the x-axis.
    ctx.fillStyle = '#00ff88';
    calPoints.forEach(function (cp) {
        const x = nmToX(pixelToNmJs(cp[0]), left, gw);
        ctx.beginPath();
        ctx.moveTo(x, bottom + 1);
        ctx.lineTo(x - 4, bottom + 8);
        ctx.lineTo(x + 4, bottom + 8);
        ctx.closePath();
        ctx.fill();
    });

    // Hover cursor + tooltip (row / nm / intensity of the nearest peak).
    if (hoverRow >= 0) {
        const hx = nmToX(pixelToNmJs(hoverRow), left, gw);
        let near = -1, bestD = 12;
        for (let i = 0; i < detectedPeaks.length; i++) {
            const d = Math.abs(detectedPeaks[i].px - hoverRow);
            if (d < bestD) { bestD = d; near = i; }
        }
        ctx.setLineDash([2, 4]);
        ctx.strokeStyle = '#667788';
        ctx.beginPath(); ctx.moveTo(hx, top); ctx.lineTo(hx, bottom); ctx.stroke();
        ctx.setLineDash([]);

        let txt = 'row ' + hoverRow.toFixed(1) + '  ' +
                  pixelToNmJs(hoverRow).toFixed(1) + ' nm';
        if (near >= 0) {
            const p = detectedPeaks[near];
            txt = '#' + (near + 1) + '  row ' + p.px.toFixed(1) + '  ' +
                  pixelToNmJs(p.px).toFixed(1) + ' nm  I ' + p.val.toFixed(0) +
                  (p.prom > 0 ? '  prom ' + p.prom.toFixed(1) : '');
        }
        ctx.font = '11px Arial';
        const tw = ctx.measureText(txt).width + 10;
        let bx = hx + 8;
        if (bx + tw > right) bx = hx - tw - 8;
        ctx.fillStyle = 'rgba(10,20,28,0.92)';
        ctx.fillRect(bx, top + 2, tw, 18);
        ctx.strokeStyle = '#2f6b93';
        ctx.strokeRect(bx, top + 2, tw, 18);
        ctx.fillStyle = '#cfe6f5';
        ctx.textAlign = 'left';
        ctx.fillText(txt, bx + 5, top + 15);
    }
}

// ---- Per-pixel graph (x = row 0..479, y = intensity 0..255) ----------
const pixelCanvas = document.getElementById('pixelCanvas');
const pctx = pixelCanvas.getContext('2d');
let pixelData = [];
let pixelScale = 255;
let pixelPeak = -1;
let pixelPeakNm = 0;

function drawPixelGraph() {
    const W = pixelCanvas.width, H = pixelCanvas.height;
    const left = 45, right = W - 10, top = 10, bottom = H - 30;
    const gw = right - left, gh = bottom - top;
    const scale = pixelScale > 0 ? pixelScale : 255;

    pctx.fillStyle = '#000';
    pctx.fillRect(0, 0, W, H);

    pctx.strokeStyle = '#333';
    pctx.lineWidth = 1;
    for (let i = 0; i <= 5; i++) {
        const y = bottom - (i * gh / 5);
        pctx.beginPath(); pctx.moveTo(left, y); pctx.lineTo(right, y); pctx.stroke();
    }
    for (let i = 0; i <= 8; i++) {
        const x = left + (i * gw / 8);
        pctx.beginPath(); pctx.moveTo(x, top); pctx.lineTo(x, bottom); pctx.stroke();
    }

    pctx.strokeStyle = '#fff';
    pctx.lineWidth = 1.5;
    pctx.strokeRect(left, top, gw, gh);

    pctx.fillStyle = '#888';
    pctx.font = '11px Arial';
    pctx.textAlign = 'right';
    for (let i = 0; i <= 5; i++) {
        const val = Math.round(i * scale / 5);
        const y = bottom - (i * gh / 5);
        pctx.fillText(val, left - 5, y + 4);
    }

    const n = pixelData.length;
    pctx.textAlign = 'center';
    for (let i = 0; i <= 8; i++) {
        const x = left + (i * gw / 8);
        const px = (n > 1) ? Math.round((i / 8) * (n - 1)) : 0;
        pctx.fillText(px, x, bottom + 15);
    }
    pctx.fillText('Pixel (row)', left + gw / 2, bottom + 27);

    if (n < 2) return;

    pctx.strokeStyle = '#00d4ff';
    pctx.lineWidth = 2;
    pctx.beginPath();
    for (let i = 0; i < n; i++) {
        const x = left + (i / (n - 1)) * gw;
        const norm = Math.min(1, Math.max(0, pixelData[i] / scale));
        const y = bottom - norm * gh;
        if (i === 0) pctx.moveTo(x, y); else pctx.lineTo(x, y);
    }
    pctx.stroke();

    if (pixelPeak >= 0 && pixelPeak < n) {
        const x = left + (pixelPeak / (n - 1)) * gw;
        const norm = Math.min(1, Math.max(0, pixelData[pixelPeak] / scale));
        const y = bottom - norm * gh;

        pctx.setLineDash([3, 3]);
        pctx.strokeStyle = '#ffdd00';
        pctx.lineWidth = 1;
        pctx.beginPath(); pctx.moveTo(x, top); pctx.lineTo(x, bottom); pctx.stroke();
        pctx.setLineDash([]);

        pctx.fillStyle = '#ffdd00';
        pctx.beginPath(); pctx.arc(x, y, 4, 0, Math.PI * 2); pctx.fill();
        pctx.font = '11px Arial';
        pctx.textAlign = 'left';
        pctx.fillText('peak px ' + pixelPeak + '  ' + pixelPeakNm.toFixed(0) + ' nm',
                      Math.min(x + 8, right - 150), top + 14);
    }
}

async function updatePixels() {
    try {
        const r = await fetch('/pixels?t=' + Date.now());
        const j = await r.json();
        if (!j.ok) return;
        pixelData = j.data || [];
        pixelScale = j.scale || 255;
        pixelPeak = (typeof j.peakPx === 'number') ? j.peakPx : -1;
        pixelPeakNm = j.peakNm || 0;
        document.getElementById('pxStatus').textContent =
            'pixels: ' + (j.len || pixelData.length) + ' | peak: px ' + pixelPeak +
            ' (' + pixelPeakNm.toFixed(0) + ' nm) | y 0-' + pixelScale;
        drawPixelGraph();
    } catch (e) {
        document.getElementById('pxStatus').textContent = 'pixel data unavailable';
    }
}

// ---- Saved calibration points (pixel peak -> wavelength) ------------
let savedCalSig = '';
function renderSavedCal(points) {
    const box = document.getElementById('calSavedTable');
    const el = document.getElementById('calSaved');
    box.innerHTML = '';
    if (!points || points.length === 0) {
        el.textContent = 'Saved calibration points: none (default 2-point mapping)';
        return;
    }
    el.textContent = 'Saved calibration points: ' + points.length;
    points.forEach(function (p, i) {
        const row = document.createElement('div');
        row.className = 'srow';
        const idx = document.createElement('span');
        idx.textContent = '#' + (i + 1);
        const txt = document.createElement('span');
        txt.textContent = 'pixel peak ' + p[0].toFixed(2) +
                          '  ->  ' + p[1].toFixed(1) + ' nm';
        row.appendChild(idx);
        row.appendChild(txt);
        box.appendChild(row);
    });
}

// ---- Named calibration profiles --------------------------------------
let calProfiles = [];
let calActiveProfileId = -1;

function renderCalProfiles(j) {
    calProfiles = j.profiles || [];
    calActiveProfileId = (typeof j.active === 'number') ? j.active : -1;
    const sel = document.getElementById('calProfileSel');
    const prev = sel.value;
    sel.innerHTML = '';
    if (calProfiles.length === 0) {
        const o = document.createElement('option');
        o.value = '';
        o.textContent = '(no saved profiles)';
        sel.appendChild(o);
    }
    calProfiles.forEach(function (p) {
        const o = document.createElement('option');
        o.value = String(p.id);
        o.textContent = p.name + ' (' + p.count + ' pts)' +
                        (p.id === calActiveProfileId ? ' [active]' : '');
        sel.appendChild(o);
    });
    // Keep the user's selection if still present, else show the active one.
    let wanted = prev;
    if (!wanted || !calProfiles.some(function (p) { return String(p.id) === wanted; })) {
        wanted = calActiveProfileId >= 0 ? String(calActiveProfileId) : '';
    }
    if (wanted) sel.value = wanted;
    const el = document.getElementById('calProfileStatus');
    el.textContent = calActiveProfileId >= 0
        ? 'Active profile: ' + (j.activeName || '')
        : 'No profile active (current table is unsaved or default)';
    el.style.color = '#00ff88';
}

async function loadCalProfiles() {
    try {
        const r = await fetch('/cal/profiles?t=' + Date.now());
        const j = await r.json();
        if (j.ok) renderCalProfiles(j);
    } catch (e) {
        document.getElementById('calProfileStatus').textContent = 'profile list unavailable';
    }
}

function selectedProfileId() {
    const v = document.getElementById('calProfileSel').value;
    return v === '' ? -1 : parseInt(v, 10);
}

async function saveCalProfile() {
    const el = document.getElementById('calProfileStatus');
    const name = document.getElementById('calProfileName').value.trim();
    const overwrite = document.getElementById('calProfileOverwrite').checked;
    const id = selectedProfileId();
    let url = '/cal/profile/save?name=' + encodeURIComponent(name);
    if (overwrite && id >= 0) url += '&id=' + id;
    try {
        const r = await fetch(url);
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'save failed');
        renderCalProfiles(j);
        document.getElementById('calProfileName').value = '';
        el.textContent = 'Saved profile: ' + (j.activeName || '');
        update();
    } catch (e) {
        el.textContent = 'profile save failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

async function loadSelectedCalProfile() {
    const el = document.getElementById('calProfileStatus');
    const id = selectedProfileId();
    if (id < 0) { el.textContent = 'no profile selected'; el.style.color = '#ff4444'; return; }
    try {
        const r = await fetch('/cal/profile/load?id=' + id);
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'load failed');
        renderCalProfiles(j);
        el.textContent = 'Loaded profile: ' + (j.activeName || '');
        el.style.color = '#00ff88';
        update();
    } catch (e) {
        el.textContent = 'profile load failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

async function deleteSelectedCalProfile() {
    const el = document.getElementById('calProfileStatus');
    const id = selectedProfileId();
    if (id < 0) { el.textContent = 'no profile selected'; el.style.color = '#ff4444'; return; }
    if (!confirm('Delete this saved calibration profile?')) return;
    try {
        const r = await fetch('/cal/profile/delete?id=' + id);
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'delete failed');
        renderCalProfiles(j);
        el.textContent = 'Profile deleted' +
            (j.active < 0 ? ' (current table kept, now unsaved)' : '');
        el.style.color = '#00ff88';
        update();
    } catch (e) {
        el.textContent = 'profile delete failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

document.getElementById('calProfileLoadBtn').addEventListener('click', loadSelectedCalProfile);
document.getElementById('calProfileDeleteBtn').addEventListener('click', deleteSelectedCalProfile);
document.getElementById('calProfileSaveBtn').addEventListener('click', saveCalProfile);

// ---- Camera controls -------------------------------------------------
function setCamFields(j) {
    document.getElementById('camExp').value = j.exposure;
    document.getElementById('camGain').value = j.gain;
    document.getElementById('camBri').value = j.brightness;
    document.getElementById('camCon').value = j.contrast;
    document.getElementById('camSat').value = j.saturation;
    document.getElementById('camSha').value = j.sharpness;
    document.getElementById('camDen').value = j.denoise;
    document.getElementById('camHm').checked = !!j.hmirror;
    document.getElementById('camVf').checked = !!j.vflip;
    const el = document.getElementById('camStatus');
    el.textContent = 'exposure ' + j.exposure + ', gain ' + j.gain +
                     (j.applying ? ' (restarting camera...)' : ' (stored in flash)');
    el.style.color = '#00ff88';
}

async function loadCamSettings() {
    try {
        const r = await fetch('/cam?t=' + Date.now());
        const j = await r.json();
        if (j.ok) setCamFields(j);
    } catch (e) {
        document.getElementById('camStatus').textContent = 'camera settings unavailable';
        document.getElementById('camStatus').style.color = '#ff4444';
    }
}

function camQuery() {
    const q = new URLSearchParams();
    q.set('exposure', document.getElementById('camExp').value);
    q.set('gain', document.getElementById('camGain').value);
    q.set('brightness', document.getElementById('camBri').value);
    q.set('contrast', document.getElementById('camCon').value);
    q.set('saturation', document.getElementById('camSat').value);
    q.set('sharpness', document.getElementById('camSha').value);
    q.set('denoise', document.getElementById('camDen').value);
    q.set('hmirror', document.getElementById('camHm').checked ? '1' : '0');
    q.set('vflip', document.getElementById('camVf').checked ? '1' : '0');
    return q.toString();
}

async function applyCamSettings() {
    const el = document.getElementById('camStatus');
    el.textContent = 'applying camera settings...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/cam/set?' + camQuery());
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'failed');
        setCamFields(j);
    } catch (e) {
        el.textContent = 'camera apply failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

async function resetCamSettings() {
    const el = document.getElementById('camStatus');
    el.textContent = 'resetting camera...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/cam/reset');
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'failed');
        setCamFields(j);
    } catch (e) {
        el.textContent = 'camera reset failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

document.getElementById('camApplyBtn').addEventListener('click', applyCamSettings);
document.getElementById('camResetBtn').addEventListener('click', resetCamSettings);
document.getElementById('camRefreshBtn').addEventListener('click', loadCamSettings);

async function update() {
    try {
        const r=await fetch('/data');
        const j=await r.json();
        document.getElementById('peak').textContent=j.peakNm.toFixed(0)+' nm';
        document.getElementById('max').textContent=j.max.toFixed(1)+' (scale 0-'+j.scale+')';
        document.getElementById('fps').textContent=j.fps.toFixed(1);
        document.getElementById('conc').textContent = j.modelReady
            ? (j.hasPred ? j.pred.toFixed(2)+' '+j.modelUnit : 'not run yet')
            : 'no model';
        document.getElementById('dsStatus').textContent = 'samples: '+j.samples;
        document.getElementById('conn').textContent='Connected';
        document.getElementById('conn').style.color='#00ff88';
        document.getElementById('axisStatus').textContent =
            'Axis a=' + j.axisA.toFixed(4) + '  b=' + j.axisB.toFixed(1) + ' px ' +
            (j.axisLocked ? '(locked)' : '(not calibrated)') +
            ' | yellow line = measured center';
        document.getElementById('trimStatus').textContent =
            'a=' + j.axisA.toFixed(4) + '  b=' + j.axisB.toFixed(1) + ' px (locked)';
        document.getElementById('orientStatus').textContent =
            'Graph order: ' + (j.invert ? 'flipped' : 'sensor') +
            (j.orientKnown ? ' (auto-checked)' : ' (auto-detect pending)') +
            ' | combine: ' + j.combine;
        document.getElementById('calStatus').textContent =
            (j.calActive ? ('Calibration: ' + j.calCount + ' measured points')
                         : 'Calibration: not calibrated (fallback)') +
            (j.profileName ? ' | profile: ' + j.profileName : '') +
            ' | axis ' + j.nmStart.toFixed(0) + '-' + j.nmEnd.toFixed(0) + ' nm';
        const aIn = document.getElementById('axisAInput');
        const bIn = document.getElementById('axisBInput');
        if (document.activeElement !== aIn) aIn.value = j.axisA.toFixed(4);
        if (document.activeElement !== bIn) bIn.value = j.axisB.toFixed(1);
        const prevSpecLen = specLen;
        specLen = j.specLen || 480;
        if (specLen !== prevSpecLen) buildCamRuler();
        calPoints = j.calPoints || [];
        curNmStart = j.nmStart;
        curNmEnd = j.nmEnd;
        graphNmMin = (j.nmMin !== undefined) ? j.nmMin : 380;
        graphNmMax = (j.nmMax !== undefined) ? j.nmMax : 700;
        const savedSig = JSON.stringify(calPoints);
        if (savedSig !== savedCalSig) {
            savedCalSig = savedSig;
            renderSavedCal(calPoints);
        }
        lastSpec = j.spectrum;
        lastScale = j.scale;
        drawSpectrum(j.spectrum, j.scale, j.nmStart, j.nmEnd);
    }catch(e){
        document.getElementById('conn').textContent='Disconnected';
        document.getElementById('conn').style.color='#ff4444';
    }
}

async function recordSample() {
    const c = document.getElementById('concInput').value;
    const el = document.getElementById('dsStatus');
    try {
        const r = await fetch('/record?conc='+encodeURIComponent(c));
        const j = await r.json();
        el.textContent = j.ok ? ('recorded, samples: '+j.count) : ('error: '+j.err);
        el.style.color = j.ok ? '#00ff88' : '#ff4444';
    } catch (e) {
        el.textContent = 'error: request failed';
        el.style.color = '#ff4444';
    }
}

async function clearDataset() {
    if (!confirm('Delete all recorded samples?')) return;
    const el = document.getElementById('dsStatus');
    try {
        const r = await fetch('/dataset/clear');
        const j = await r.json();
        el.textContent = j.ok ? 'dataset cleared' : 'error: '+j.err;
        el.style.color = j.ok ? '#00ff88' : '#ff4444';
    } catch (e) {
        el.textContent = 'error: request failed';
        el.style.color = '#ff4444';
    }
}

async function calibrateAxis() {
    const el = document.getElementById('dsStatus');
    el.textContent = 'calibrating axis...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/calibrate');
        const j = await r.json();
        el.textContent = j.ok
            ? ('axis a=' + j.a.toFixed(4) + '  b=' + j.b.toFixed(1) + ' px (locked)')
            : 'axis calibration failed (no spectrum)';
        el.style.color = j.ok ? '#00ff88' : '#ff4444';
    } catch (e) {
        el.textContent = 'axis calibration failed';
        el.style.color = '#ff4444';
    }
}

async function autoAlign() {
    const el = document.getElementById('dsStatus');
    el.textContent = 'auto-aligning axis...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/axis/auto');
        const j = await r.json();
        el.textContent = j.ok
            ? ('axis a=' + j.a.toFixed(4) + '  b=' + j.b.toFixed(1) + ' px (locked)')
            : 'no spectrum detected';
        el.style.color = j.ok ? '#00ff88' : '#ff4444';
    } catch (e) {
        el.textContent = 'auto align failed';
        el.style.color = '#ff4444';
    }
}

// Spectrum row order: the graph must read blue (380 nm) on the left and
// red (700 nm) on the right. "Flip" reverses the extracted rows; "Auto
// detect" uses the red/blue bands in the current frame.
async function spectrumCmd(url, label) {
    const el = document.getElementById('orientStatus');
    el.textContent = label + '...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch(url);
        const j = await r.json();
        el.textContent = j.ok
            ? ('Graph order: ' + (j.invert ? 'flipped' : 'sensor') +
               ' | combine: ' + j.combine)
            : ('Order detect failed: ' + (j.err || 'no colour info'));
        el.style.color = j.ok ? '#00ff88' : '#ff4444';
        if (j.ok) {
            // Row indices are mirrored; the picked peaks no longer line up.
            detectedPeaks = [];
            selPeak = -1;
            renderPeakTable();
        }
        update();
    } catch (e) {
        el.textContent = 'spectrum order command failed';
        el.style.color = '#ff4444';
    }
}

document.getElementById('flipBtn').addEventListener('click', function () {
    spectrumCmd('/spectrum/flip', 'flipping spectrum');
});
document.getElementById('orientBtn').addEventListener('click', function () {
    spectrumCmd('/spectrum/orient', 'detecting spectrum order');
});

// Wavelength calibration: the firmware finds the peaks, the user assigns
// each peak to a known lamp line, and the points are saved as a
// piecewise-linear pixel -> nm map.
//
// Two ways in:
//   Auto match  - reuse the on-device lamp matcher (affine RANSAC) and get
//                 a ready-to-apply suggestion plus its residual.
//   Find peaks  - manual list; click a peak on the graph (or use the arrow
//                 keys) and choose its line from the dropdown.
function redraw() {
    if (lastSpec) drawSpectrum(lastSpec, lastScale);
}

let redrawPending = false;
function scheduleRedraw() {
    if (redrawPending) return;
    redrawPending = true;
    requestAnimationFrame(function () { redrawPending = false; redraw(); });
}

// Screen position -> row index (only when inside the plot area).
function canvasRowFromEvent(ev) {
    const rect = canvas.getBoundingClientRect();
    const x = (ev.clientX - rect.left) * (canvas.width / rect.width);
    const y = (ev.clientY - rect.top) * (canvas.height / rect.height);
    const b = plotBox;
    if (x < b.left || x > b.right || y < b.top || y > b.bottom) return null;
    const nm = graphNmMin + (x - b.left) / (b.right - b.left) *
               (graphNmMax - graphNmMin);
    return { x: x, y: y, row: nmToRowJs(nm) };
}

// Binned value at a row (the web graph has WEB_SPECTRUM_POINTS bins).
function specValueAt(row) {
    if (!lastSpec || lastSpec.length < 2) return 0;
    const n = lastSpec.length;
    const f = row / (specLen - 1) * (n - 1);
    const i = Math.min(n - 2, Math.max(0, Math.floor(f)));
    const t = f - i;
    return lastSpec[i] * (1 - t) + lastSpec[i + 1] * t;
}

// Snap a click to the local maximum of the displayed curve (the peak
// finder may have missed a weak line; this still picks it).
function snapToLocalMax(row) {
    if (!lastSpec || lastSpec.length < 2) return row;
    const n = lastSpec.length;
    const bin = Math.min(n - 1, Math.max(0, Math.round(row / (specLen - 1) * (n - 1))));
    let best = bin;
    const lo = Math.max(0, bin - 6), hi = Math.min(n - 1, bin + 6);
    for (let i = lo; i <= hi; i++) if (lastSpec[i] > lastSpec[best]) best = i;
    return best / (n - 1) * (specLen - 1);
}

function sensParams() {
    const v = document.getElementById('sensSel').value.split(',');
    return { thr: parseFloat(v[0]) / 100, prom: parseFloat(v[1]) / 100, minsep: parseInt(v[2], 10) };
}

function sensQuery() {
    const p = sensParams();
    return '&thr=' + p.thr.toFixed(4) + '&prom=' + p.prom.toFixed(4) + '&minsep=' + p.minsep;
}

async function loadLamps() {
    try {
        const r = await fetch('/cal/lamps');
        const j = await r.json();
        // A reference lamp needs at least 2 lines; the firmware also ignores
        // the placeholder entry, so an empty table is normal.
        lampList = (j.lamps || []).filter(function (l) {
            return l.lines && l.lines.length >= 2;
        });
        const sel = document.getElementById('lampSel');
        sel.innerHTML = '';
        if (lampList.length === 0) {
            const o = document.createElement('option');
            o.value = '';
            o.textContent = '(no lamps yet)';
            sel.appendChild(o);
            sel.disabled = true;
            document.getElementById('autoMatchBtn').disabled = true;
        } else {
            sel.disabled = false;
            document.getElementById('autoMatchBtn').disabled = false;
            lampList.forEach(function (l, i) {
                const o = document.createElement('option');
                o.value = String(i);
                o.textContent = l.name + ' (' + l.lines.length + ' lines)';
                sel.appendChild(o);
            });
        }
        renderPeakTable();
    } catch (e) {
        // Leave the dropdown empty - Find peaks and manual nm entry still work.
        document.getElementById('autoMatchBtn').disabled = true;
    }
}

function currentLampIndex() {
    const i = parseInt(document.getElementById('lampSel').value, 10);
    return isFinite(i) ? i : -1;
}

function currentLamp() {
    return lampList[currentLampIndex()] || null;
}

function updateSelInfo() {
    const el = document.getElementById('selInfo');
    if (selPeak < 0 || selPeak >= detectedPeaks.length) {
        el.textContent = 'Click a peak on the graph or the camera image (or use ←/→) to select it.';
        return;
    }
    const p = detectedPeaks[selPeak];
    el.textContent = 'Peak ' + (selPeak + 1) + '/' + detectedPeaks.length +
        ': row ' + p.px.toFixed(1) + ' = ' + pixelToNmJs(p.px).toFixed(1) + ' nm' +
        (p.line !== null ? (' → assigned ' + p.line.toFixed(1) + ' nm')
                         : ' → type its known wavelength (nm)');
}

function renderPeakTable() {
    const box = document.getElementById('peakTable');
    box.innerHTML = '';
    if (detectedPeaks.length === 0) {
        updateSelInfo();
        updateCamRowLine();
        return;
    }

    const lamp = currentLamp();
    const lines = lamp ? lamp.lines : [];

    detectedPeaks.forEach(function (p, i) {
        const row = document.createElement('div');
        row.className = 'prow' + (i === selPeak ? ' sel' : '');
        row.addEventListener('click', function (ev) {
            if (ev.target.tagName === 'SELECT' || ev.target.tagName === 'INPUT' ||
                ev.target.tagName === 'BUTTON') return;
            selPeak = i;
            renderPeakTable();
            redraw();
        });

        const cb = document.createElement('input');
        cb.type = 'checkbox';
        cb.checked = p.use;
        cb.title = 'Use this peak in the calibration';
        cb.addEventListener('change', function () {
            p.use = cb.checked;
            redraw();
        });
        row.appendChild(cb);

        const num = document.createElement('span');
        num.className = 'pnum';
        num.textContent = String(i + 1);
        row.appendChild(num);

        const label = document.createElement('span');
        label.className = 'plabel';
        label.textContent = 'row ' + p.px.toFixed(1) +
            '  |  now ' + pixelToNmJs(p.px).toFixed(1) + ' nm' +
            '  |  I ' + p.val.toFixed(0) +
            (p.prom > 0 ? '  |  prom ' + p.prom.toFixed(1) : '');
        row.appendChild(label);

        if (lines.length === 0) {
            // No reference lamp table: type the known wavelength by hand.
            const nmIn = document.createElement('input');
            nmIn.type = 'number';
            nmIn.step = '0.1';
            nmIn.placeholder = 'known nm';
            nmIn.title = 'Known wavelength of this peak (nm)';
            nmIn.value = (p.line !== null) ? String(p.line) : '';
            nmIn.addEventListener('change', function () {
                const v = parseFloat(nmIn.value);
                if (isFinite(v) && v > 0) {
                    p.line = v;
                    p.use = true;
                } else {
                    nmIn.value = '';
                    p.line = null;
                    p.use = false;
                }
                renderPeakTable();
                redraw();
                updateSelInfo();
            });
            row.appendChild(nmIn);
        } else {
            const sel = document.createElement('select');
            const none = document.createElement('option');
            none.value = '';
            none.textContent = '(no line)';
            sel.appendChild(none);
            lines.forEach(function (nm) {
                let usedBy = -1;
                for (let k = 0; k < detectedPeaks.length; k++) {
                    const q = detectedPeaks[k];
                    if (k !== i && q.line !== null && Math.abs(q.line - nm) < 0.01) {
                        usedBy = k;
                        break;
                    }
                }
                const o = document.createElement('option');
                o.value = String(nm);
                o.textContent = nm.toFixed(1) + ' nm' + (usedBy >= 0 ? ' (peak ' + (usedBy + 1) + ')' : '');
                if (usedBy >= 0) o.disabled = true;
                sel.appendChild(o);
            });
            if (p.line !== null) sel.value = String(p.line);
            sel.addEventListener('change', function () {
                p.line = sel.value === '' ? null : parseFloat(sel.value);
                if (p.line !== null) p.use = true;
                renderPeakTable();
                redraw();
                updateSelInfo();
            });
            row.appendChild(sel);
        }

        if (p.line !== null) {
            const tag = document.createElement('span');
            tag.className = 'stag';
            tag.textContent = '✓';
            row.appendChild(tag);
        }

        // Delete this peak from the list (one at a time). The checkbox only
        // excludes a peak from Apply; this removes it completely.
        const del = document.createElement('button');
        del.textContent = '×';
        del.title = 'Delete this peak';
        del.style.background = '#4a1414';
        del.style.color = '#ffb3b3';
        del.style.border = '1px solid #a33';
        del.style.borderRadius = '4px';
        del.style.padding = '2px 7px';
        del.style.cursor = 'pointer';
        del.addEventListener('click', function (ev) {
            ev.stopPropagation();
            detectedPeaks.splice(i, 1);
            if (selPeak === i) selPeak = -1;
            else if (selPeak > i) selPeak--;
            renderPeakTable();
            redraw();
        });
        row.appendChild(del);

        box.appendChild(row);
    });
    updateSelInfo();
    updateCamRowLine();
}

async function findPeaks() {
    const el = document.getElementById('calMsg');
    el.textContent = 'finding peaks...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/cal/peaks?t=' + Date.now() + sensQuery());
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'failed');
        if (!j.points || j.points.length === 0) {
            detectedPeaks = [];
            selPeak = -1;
            renderPeakTable();
            redraw();
            el.textContent = 'No peaks found - raise the light level or choose a more sensitive preset';
            el.style.color = '#ff4444';
            return;
        }
        // Keep line assignments already made: re-running the search after a
        // sensitivity change (or a newer frame) must not lose them.
        const prev = detectedPeaks;
        const taken = [];
        detectedPeaks = j.points.map(function (p) {
            let old = null;
            for (let i = 0; i < prev.length; i++) {
                const q = prev[i];
                if (q.line === null || taken.indexOf(q.line) >= 0) continue;
                if (Math.abs(q.px - p.px) < 6) { old = q; break; }
            }
            if (old) taken.push(old.line);
            return { px: p.px, nm: p.nm, val: p.val, prom: p.prom,
                     use: old ? old.use : false, line: old ? old.line : null };
        });
        selPeak = -1;
        renderPeakTable();
        redraw();
        el.textContent = j.points.length + ' peaks (threshold ' +
            (j.thr * 100).toFixed(1) + '%, prominence ' + (j.prom * 100).toFixed(1) +
            '%, gap ' + j.minsep + ' rows). Assign at least 2 lines, or press Auto match.';
        el.style.color = '#00ff88';
    } catch (e) {
        el.textContent = 'peak search failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

// Reuse the firmware's lamp matcher: it tries every (line pair, peak pair)
// as an affine row<-nm hypothesis and keeps the one that explains the most
// lines. Nothing is stored until Apply is pressed.
async function autoMatch() {
    const el = document.getElementById('calMsg');
    const lamp = currentLamp();
    if (!lamp) {
        el.textContent = 'No reference lamp defined - type the known nm for each peak, ' +
                         'or add a lamp table in LAMP_PRESETS (spectrometer.ino)';
        el.style.color = '#ff4444';
        return;
    }
    el.textContent = 'matching ' + lamp.name + ' lines...';
    el.style.color = '#ffaa00';
    try {
        const r = await fetch('/cal/match?lamp=' + currentLampIndex() +
                              '&t=' + Date.now() + sensQuery());
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'failed');

        // Show every detected peak, not only the matched ones: a missed
        // line stays grey in the list so it can be assigned by hand.
        const matched = j.points || [];
        let all = matched;
        try {
            const rp = await fetch('/cal/peaks?t=' + Date.now() + sensQuery());
            const jp = await rp.json();
            if (jp.ok && jp.points && jp.points.length > 0) all = jp.points;
        } catch (e2) { /* fall back to the matched subset */ }

        detectedPeaks = all.map(function (p) {
            let line = null;
            for (let i = 0; i < matched.length; i++) {
                if (Math.abs(matched[i].px - p.px) < 1.0) { line = matched[i].nm; break; }
            }
            return { px: p.px, nm: p.nm, val: p.val, prom: p.prom,
                     use: line !== null, line: line };
        });
        selPeak = -1;
        renderPeakTable();
        redraw();

        let msg = lamp.name + ': matched ' + j.matched + '/' + j.of + ' lines';
        if (matched.length > 0) {
            msg += ', RMS ' + j.residualRows.toFixed(1) + ' row, span ' +
                   j.spanNm.toFixed(0) + ' nm';
        }
        if (j.missing && j.missing.length > 0) {
            msg += ' - missed ' + j.missing.map(function (v) { return v.toFixed(1); }).join(', ') + ' nm';
        }
        if (j.weak) {
            msg += '. Weak match (' + (j.note || 'check the graph') +
                   ') - verify the markers before Apply.';
            el.style.color = '#ffaa00';
        } else {
            msg += '. Check the preview, then Apply.';
            el.style.color = '#00ff88';
        }
        el.textContent = msg;
    } catch (e) {
        el.textContent = 'auto match failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

async function applyCalibration() {
    const el = document.getElementById('calMsg');
    const pts = [];
    detectedPeaks.forEach(function (p) {
        if (!p.use || p.line === null) return;
        pts.push([p.px, p.line]);
    });
    if (pts.length < 2) {
        el.textContent = 'Assign at least 2 peaks to known wavelengths first ' +
                         '(type the nm in the row, or use a lamp preset)';
        el.style.color = '#ff4444';
        return;
    }
    pts.sort(function (a, b) { return a[0] - b[0]; });

    // Keep points already in flash that the preview does not cover (e.g. a
    // line added by hand for a lamp the preset does not list). The firmware
    // stores at most 8 points, so stop when the set is full.
    try {
        const cr = await fetch('/cal');
        const cj = await cr.json();
        (cj.points || []).forEach(function (cp) {
            if (pts.length >= 8) return;
            for (let i = 0; i < pts.length; i++) {
                if (Math.abs(pts[i][0] - cp[0]) < 3) return;   // covered
            }
            for (let i = 0; i < pts.length; i++) {
                if (Math.abs(pts[i][1] - cp[1]) < 0.5) return;  // duplicate nm
            }
            pts.push([cp[0], cp[1]]);
        });
    } catch (e2) { /* merge is best-effort */ }
    pts.sort(function (a, b) { return a[0] - b[0]; });

    const q = pts.map(function (p) {
        return p[0].toFixed(2) + ':' + p[1].toFixed(1);
    }).join(',');
    try {
        const r = await fetch('/cal/set?points=' + encodeURIComponent(q));
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'rejected');
        el.textContent = 'Saved: ' + j.count + ' points, ' +
            j.nmStart.toFixed(0) + '-' + j.nmEnd.toFixed(0) + ' nm';
        el.style.color = '#00ff88';
        update();
        loadCalProfiles();
    } catch (e) {
        el.textContent = 'calibration rejected: ' + e.message;
        el.style.color = '#ff4444';
    }
}

async function resetCalibration() {
    const el = document.getElementById('calMsg');
    try {
        const r = await fetch('/cal/uncalibrate');
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'reset failed');
        detectedPeaks = [];
        selPeak = -1;
        renderPeakTable();
        el.textContent = 'Calibration cleared - not calibrated (fallback mapping). ' +
                         'Pick rows on the camera image to start a manual calibration.';
        el.style.color = '#00ff88';
        update();
        loadCalProfiles();
    } catch (e) {
        el.textContent = 'reset failed: ' + e.message;
        el.style.color = '#ff4444';
    }
}

// Add one row/wavelength pair by hand (for a line the peak finder missed).
async function addManualPoint() {
    const el = document.getElementById('calMsg');
    const px = parseFloat(document.getElementById('calPxInput').value);
    const nm = parseFloat(document.getElementById('calNmInput').value);
    if (!isFinite(px) || !isFinite(nm)) {
        el.textContent = 'Enter both the row index and the known wavelength';
        el.style.color = '#ff4444';
        return;
    }
    try {
        const cr = await fetch('/cal');
        const cj = await cr.json();
        const pts = (cj.points || []).slice();
        pts.push([px, nm]);
        pts.sort(function (a, b) { return a[0] - b[0]; });
        const q = pts.map(function (p) {
            return p[0].toFixed(2) + ':' + p[1].toFixed(1);
        }).join(',');
        const r = await fetch('/cal/set?points=' + encodeURIComponent(q));
        const j = await r.json();
        if (!j.ok) throw new Error(j.err || 'rejected');
        document.getElementById('calPxInput').value = '';
        document.getElementById('calNmInput').value = '';
        el.textContent = 'Saved: ' + j.count + ' points, ' +
            j.nmStart.toFixed(0) + '-' + j.nmEnd.toFixed(0) + ' nm';
        el.style.color = '#00ff88';
        update();
        loadCalProfiles();
    } catch (e) {
        el.textContent = 'point rejected: ' + e.message;
        el.style.color = '#ff4444';
    }
}

document.getElementById('findPeaksBtn').addEventListener('click', findPeaks);
document.getElementById('autoMatchBtn').addEventListener('click', autoMatch);
document.getElementById('applyCalBtn').addEventListener('click', applyCalibration);
document.getElementById('calResetBtn').addEventListener('click', resetCalibration);
document.getElementById('calAddBtn').addEventListener('click', addManualPoint);
document.getElementById('lampSel').addEventListener('change', function () {
    // Line names/duplicates change with the lamp; keep the rows, drop the
    // assignments that do not belong to the new lamp.
    const lamp = currentLamp();
    if (lamp) {
        detectedPeaks.forEach(function (p) {
            if (p.line === null) return;
            let ok = false;
            lamp.lines.forEach(function (nm) { if (Math.abs(nm - p.line) < 0.01) ok = true; });
            if (!ok) { p.line = null; p.use = false; }
        });
    }
    renderPeakTable();
    redraw();
});
document.getElementById('sensSel').addEventListener('change', function () {
    // Only re-read the peak list if the user already has one on screen.
    if (detectedPeaks.length > 0) findPeaks();
});

// Click a peak on the graph. Near a detected peak -> select it; anywhere
// else -> snap to the local maximum and add it as a manual pick.
canvas.addEventListener('click', function (ev) {
    const pt = canvasRowFromEvent(ev);
    if (!pt) return;
    let best = -1, bestD = 12;
    for (let i = 0; i < detectedPeaks.length; i++) {
        const d = Math.abs(detectedPeaks[i].px - pt.row);
        if (d < bestD) { bestD = d; best = i; }
    }
    if (best >= 0) {
        selPeak = best;
    } else {
        const row = snapToLocalMax(pt.row);
        detectedPeaks.push({
            px: row, nm: pixelToNmJs(row), val: specValueAt(row),
            prom: 0, use: false, line: null
        });
        // Append at the bottom (selection order), do not re-sort by row.
        selPeak = detectedPeaks.length - 1;
    }
    renderPeakTable();
    redraw();
});

canvas.addEventListener('mousemove', function (ev) {
    const pt = canvasRowFromEvent(ev);
    hoverRow = pt ? pt.row : -1;
    scheduleRedraw();
});
canvas.addEventListener('mouseleave', function () {
    hoverRow = -1;
    scheduleRedraw();
});

document.addEventListener('keydown', function (ev) {
    if (detectedPeaks.length === 0) return;
    if (ev.key !== 'ArrowLeft' && ev.key !== 'ArrowRight') return;
    // Only step peaks when the graph is the current focus (hovered or a
    // peak already selected) so arrow keys still scroll the page.
    if (selPeak < 0 && hoverRow < 0) return;
    const t = ev.target;
    if (t && (t.tagName === 'INPUT' || t.tagName === 'SELECT')) return;
    ev.preventDefault();
    if (selPeak < 0) selPeak = 0;
    else selPeak = (selPeak + (ev.key === 'ArrowRight' ? 1 : -1) + detectedPeaks.length) % detectedPeaks.length;
    renderPeakTable();
    redraw();
});

document.getElementById('recordBtn').addEventListener('click', recordSample);
document.getElementById('calBtn').addEventListener('click', calibrateAxis);
document.getElementById('autoBtn').addEventListener('click', autoAlign);
document.getElementById('clearBtn').addEventListener('click', clearDataset);

// Manual axis trim: the device applies the delta, locks the line and
// persists it after a short idle period, so a burst of clicks only costs
// one flash write. The snapshot (refreshed every second) shows the result.
async function axisCmd(url) {
    const el = document.getElementById('trimStatus');
    try {
        const r = await fetch(url);
        const j = await r.json();
        showAxis(j);
    } catch (e) {
        el.textContent = 'axis trim failed';
        el.style.color = '#ff4444';
    }
}

function showAxis(j) {
    const el = document.getElementById('trimStatus');
    el.textContent = 'a=' + j.a.toFixed(4) + '  b=' + j.b.toFixed(1) + ' px (locked)';
    el.style.color = '#00ff88';
}

document.querySelectorAll('button.trim').forEach(function (b) {
    b.addEventListener('click', function () {
        axisCmd('/axis/nudge?da=' + b.dataset.da + '&db=' + b.dataset.db);
    });
});
document.getElementById('trimResetBtn').addEventListener('click', function () { axisCmd('/axis/reset'); });
document.getElementById('trimSaveBtn').addEventListener('click', function () { axisCmd('/axis/save'); });
document.getElementById('axisSetBtn').addEventListener('click', function () {
    const a = document.getElementById('axisAInput').value;
    const b = document.getElementById('axisBInput').value;
    axisCmd('/axis/set?a=' + encodeURIComponent(a) + '&b=' + encodeURIComponent(b));
});

// ---- Camera row ruler + click-to-pick --------------------------------
// The snapshot is 640x480; row 0..479 maps directly to the extracted
// spectrum. Hovering shows a horizontal line, clicking adds that exact
// row as a calibration peak (no snap to the brightest pixel).
const camImgEl = document.getElementById('camImg');
const camRowLine = document.getElementById('camRowLine');
const camRowLabel = document.getElementById('camRowLabel');
const camRuler = document.getElementById('camRuler');
const camAxisToggle = document.getElementById('camAxisToggle');
let camHoverRow = -1;
let showAxisOverlay = true;

function buildCamRuler() {
    camRuler.innerHTML = '';
    for (let i = 0; i <= 8; i++) {
        const frac = i / 8;
        const row = Math.round(frac * (specLen - 1));
        const tick = document.createElement('div');
        tick.className = 'tick';
        tick.style.top = (frac * 100) + '%';
        const label = document.createElement('span');
        label.textContent = String(row);
        tick.appendChild(label);
        camRuler.appendChild(tick);
    }
}

function camRowFromEvent(ev) {
    const rect = camImgEl.getBoundingClientRect();
    if (rect.height <= 0) return -1;
    const y = ev.clientY - rect.top;
    if (y < 0 || y > rect.height) return -1;
    const row = Math.round((y / rect.height) * (specLen - 1));
    return Math.max(0, Math.min(specLen - 1, row));
}

function showCamRow(row) {
    if (row < 0 || row > specLen - 1) {
        camRowLine.style.display = 'none';
        return;
    }
    camRowLine.style.display = 'block';
    camRowLine.style.top = ((row / (specLen - 1)) * 100) + '%';
    camRowLabel.textContent = 'row ' + row + '  ' + pixelToNmJs(row).toFixed(1) + ' nm';
    camRowLabel.style.top = (row < 18) ? '2px' : '-16px';
}

function updateCamRowLine() {
    if (camHoverRow >= 0) { showCamRow(camHoverRow); return; }
    if (selPeak >= 0 && selPeak < detectedPeaks.length) {
        showCamRow(Math.round(detectedPeaks[selPeak].px));
    } else {
        showCamRow(-1);
    }
}

function pixelValueAt(row) {
    if (pixelData && pixelData.length > 1) {
        const f = row / (specLen - 1) * (pixelData.length - 1);
        const i = Math.min(pixelData.length - 2, Math.max(0, Math.floor(f)));
        const t = f - i;
        return pixelData[i] * (1 - t) + pixelData[i + 1] * t;
    }
    return specValueAt(row);
}

camImgEl.addEventListener('mousemove', function (ev) {
    camHoverRow = camRowFromEvent(ev);
    updateCamRowLine();
});
camImgEl.addEventListener('mouseleave', function () {
    camHoverRow = -1;
    updateCamRowLine();
});
camImgEl.addEventListener('click', function (ev) {
    const row = camRowFromEvent(ev);
    if (row < 0) return;

    // If the click lands on an existing peak, select it; otherwise add the
    // exact row under the cursor (no auto-detect of the brightest point).
    let idx = -1, best = 1.6;
    for (let i = 0; i < detectedPeaks.length; i++) {
        const d = Math.abs(detectedPeaks[i].px - row);
        if (d < best) { best = d; idx = i; }
    }
    if (idx < 0) {
        detectedPeaks.push({
            px: row,
            nm: pixelToNmJs(row),
            val: pixelValueAt(row),
            prom: 0,
            use: false,
            line: null
        });
        // Append at the bottom (selection order), do not re-sort by row.
        idx = detectedPeaks.length - 1;
    }
    selPeak = idx;
    renderPeakTable();
    redraw();
    const msg = document.getElementById('calMsg');
    msg.textContent = 'Picked row ' + row + ' from the camera (exact row, no auto-detect). ' +
                      'Assign its known wavelength or a lamp line.';
    msg.style.color = '#00ff88';
});

camAxisToggle.addEventListener('change', function () {
    showAxisOverlay = camAxisToggle.checked;
    updateCam();
});

function downloadCameraImage() {
    const a = document.createElement('a');
    a.href = '/capture?download=1&overlay=' + (showAxisOverlay ? '1' : '0') +
             '&t=' + Date.now();
    a.download = 'camera.jpg';
    document.body.appendChild(a);
    a.click();
    a.remove();
}
document.getElementById('camDownloadBtn').addEventListener('click', downloadCameraImage);

buildCamRuler();

function updateCam() {
    camImgEl.src = '/capture?overlay=' + (showAxisOverlay ? '1' : '0') +
                   '&t=' + Date.now();
}

setInterval(update,500);
setInterval(updateCam,1000);
setInterval(updatePixels,1000);
loadLamps();
loadCalProfiles();
loadCamSettings();
update();
updatePixels();
</script>
</body></html>
)rawliteral";

// ============================================================
// CAMERA INITIALIZATION (MANUAL / FIXED SETTINGS)
// ============================================================
static int clampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Load the last camera settings from NVS (called before initCamera so the
// sensor starts with the user's values instead of the compile-time ones).
// Values are stored raw (no limits); applyCameraSettings() clamps to the
// ranges the sensor driver accepts.
void loadCameraSettings() {
    camPrefs.begin("cam", true);
    if (camPrefs.isKey("exp")) {
        camSettings.exposure   = camPrefs.getInt("exp",  MANUAL_EXPOSURE);
        camSettings.gain       = camPrefs.getInt("gain", MANUAL_GAIN);
        camSettings.brightness = camPrefs.getInt("bri",  0);
        camSettings.contrast   = camPrefs.getInt("con",  0);
        camSettings.saturation = camPrefs.getInt("sat",  0);
        camSettings.sharpness  = camPrefs.getInt("sha", -2);
        camSettings.denoise    = camPrefs.getInt("den",  0);
        camSettings.hmirror    = camPrefs.getInt("hm",   0);
        camSettings.vflip      = camPrefs.getInt("vf",   0);
    }
    camPrefs.end();
}

void saveCameraSettings() {
    camPrefs.begin("cam", false);
    camPrefs.putInt("exp",  camSettings.exposure);
    camPrefs.putInt("gain", camSettings.gain);
    camPrefs.putInt("bri",  camSettings.brightness);
    camPrefs.putInt("con",  camSettings.contrast);
    camPrefs.putInt("sat",  camSettings.saturation);
    camPrefs.putInt("sha",  camSettings.sharpness);
    camPrefs.putInt("den",  camSettings.denoise);
    camPrefs.putInt("hm",   camSettings.hmirror);
    camPrefs.putInt("vf",   camSettings.vflip);
    camPrefs.end();
}

// Push the current settings to the sensor. Saturation stays >= 0: the ISP
// pulls R/G/B towards grey at negative values, which blurs the spectral
// channels together (see the note in initCamera).
// Only valid while the SCCB owns pads 8/7 (i.e. inside initCamera, before
// initTouch); returns false if any setter reports a bus error.
// Stored values are unlimited; they are clamped here to what the sensor
// driver accepts (the raw value stays in NVS/UI, the clamp is logged).
bool applyCameraSettings() {
    sensor_t *s = esp_camera_sensor_get();
    if (s == NULL) return false;

    struct Setter { const char *name; int (*fn)(sensor_t *, int); int raw; int value; };
    const Setter setters[] = {
        {"brightness", s->set_brightness, camSettings.brightness, clampInt(camSettings.brightness, -3, 3)},
        {"contrast",   s->set_contrast,   camSettings.contrast,   clampInt(camSettings.contrast, -3, 3)},
        {"saturation", s->set_saturation, camSettings.saturation, clampInt(camSettings.saturation, 0, 4)},
        {"sharpness",  s->set_sharpness,  camSettings.sharpness,  clampInt(camSettings.sharpness, -3, 3)},
        {"denoise",    s->set_denoise,    camSettings.denoise,    clampInt(camSettings.denoise, 0, 8)},
        {"aec_value",  s->set_aec_value,  camSettings.exposure,   camSettings.exposure < 0 ? 0 : camSettings.exposure},
        {"agc_gain",   s->set_agc_gain,   camSettings.gain,       clampInt(camSettings.gain, 0, 64)},
        {"hmirror",    s->set_hmirror,    camSettings.hmirror,    clampInt(camSettings.hmirror, 0, 1)},
        {"vflip",      s->set_vflip,      camSettings.vflip,      clampInt(camSettings.vflip, 0, 1)},
    };
    bool ok = true;
    for (const Setter &st : setters) {
        if (st.value != st.raw) {
            Serial.printf("Camera setting clamped at apply: %s raw=%d applied=%d\n",
                          st.name, st.raw, st.value);
        }
        if (st.fn(s, st.value) < 0) {
            Serial.printf("Camera setter failed: %s=%d\n", st.name, st.value);
            ok = false;
        }
    }
    return ok;
}

bool initCamera() {
    camera_config_t config = {};
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_pwdn = PWDN_GPIO_NUM;
    config.pin_reset = RESET_GPIO_NUM;
    config.pin_xclk = XCLK_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_d7 = Y9_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM;
    config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM;
    config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM;
    config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d0 = Y2_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM;
    config.pin_href = HREF_GPIO_NUM;
    config.pin_pclk = PCLK_GPIO_NUM;

    config.xclk_freq_hz = 20000000;
    config.frame_size = FRAMESIZE_VGA;
    config.pixel_format = PIXEL_FORMAT;
    config.grab_mode = CAMERA_GRAB_LATEST;
    config.fb_location = CAMERA_FB_IN_PSRAM;
    config.jpeg_quality = 0;
    config.fb_count = 2;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        Serial.printf("Camera init failed with error 0x%x\n", err);
        return false;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s == NULL) {
        Serial.println("Failed to get camera sensor");
        return false;
    }

    // === ALL AUTO FEATURES DISABLED FOR SPECTROMETER ===
    s->set_exposure_ctrl(s, 0);
    s->set_gain_ctrl(s, 0);
    s->set_aec2(s, 0);
    s->set_awb_gain(s, 0);
    s->set_wb_mode(s, 0);

    s->set_bpc(s, 0);
    s->set_wpc(s, 0);
    s->set_lenc(s, 0);

    // Apply the values loaded from NVS (or the compile-time defaults on
    // first boot). This includes exposure, gain, brightness, contrast,
    // saturation, sharpness, denoise and mirror/flip.
    applyCameraSettings();

    Serial.printf("Camera initialized (MANUAL): PID=0x%04x exposure=%d gain=%d\n",
                  s->id.PID, camSettings.exposure, camSettings.gain);
    return true;
}

// ============================================================
// WEB SERVER HANDLERS
// ============================================================
void handleRoot() {
    Serial.printf("GET / from %s\n", server.client().remoteIP().toString().c_str());
    server.send(200, "text/html", index_html);
}

void handleData() {
    // Downsample spectrumCombined (REAL, unclamped values) for web
    // transfer. Each output point is the average of its bin, not a
    // single sample, so a narrow line between two sampled rows is not
    // skipped. "scale" tells the client what range the firmware is
    // currently displaying at on the LCD; the values themselves are
    // never clamped.
    String json = "{\"peak\":";
    json += String(webPeakPos, 0);
    json += ",\"peakNm\":";
    json += String(pixelToNm(webPeakPos), 1);
    json += ",\"max\":";
    json += String(webMaxVal, 1);
    json += ",\"scale\":";
    json += String((int)DISPLAY_MAX_INTENSITY);
    json += ",\"nmStart\":";
    json += String(pixelToNm(0), 1);
    json += ",\"nmEnd\":";
    json += String(pixelToNm(SPECTRUM_LEN - 1), 1);
    json += ",\"axisA\":";
    json += String(specSlope, 5);
    json += ",\"axisB\":";
    json += String(specIntercept, 2);
    json += ",\"axisOn\":";
    json += axisDetected ? "true" : "false";
    json += ",\"axisLocked\":";
    json += axisLocked ? "true" : "false";
    json += ",\"invert\":";
    json += spectrumInvert ? "true" : "false";
    json += ",\"orientKnown\":";
    json += spectrumInvertKnown ? "true" : "false";
    json += ",\"combine\":\"";
    json += combineModeName();
    json += "\"";
    json += ",\"col\":";
    json += String(CENTER_COL);
    json += ",\"colRange\":";
    json += String(COL_AVG_RANGE);
    json += ",\"frameWidth\":";
    json += String(FRAME_WIDTH);
    json += ",\"frameHeight\":";
    json += String(FRAME_HEIGHT);
    json += ",\"modelReady\":";
    json += MODEL_READY ? "true" : "false";
    json += ",\"hasPred\":";
    json += hasPrediction ? "true" : "false";
    json += ",\"pred\":";
    json += String(lastPrediction, 3);
    json += ",\"modelUnit\":\"";
    json += MODEL_UNIT;
    json += "\",\"samples\":";
    json += String(datasetSampleCount);
    json += ",\"fps\":";
    json += String(webFPS, 1);
    json += ",\"specLen\":";
    json += String(SPECTRUM_LEN);
    json += ",\"nmMin\":";
    json += String(SPEC_NM_MIN, 0);
    json += ",\"nmMax\":";
    json += String(SPEC_NM_MAX, 0);
    json += ",\"calCount\":";
    json += String(calPointCount);
    json += ",\"calActive\":";
    json += wavelengthCalibrationActive() ? "true" : "false";
    json += ",\"calPoints\":[";
    for (int i = 0; i < calPointCount; i++) {
        if (i > 0) json += ",";
        json += "[";
        json += String(calPointPx[i], 2);
        json += ",";
        json += String(calPointNm[i], 1);
        json += "]";
    }
    json += "]";
    json += ",\"spectrum\":[";

    const int webPoints = WEB_SPECTRUM_POINTS;
    for (int i = 0; i < webPoints; i++) {
        int start = i * SPECTRUM_LEN / webPoints;
        int end = (i + 1) * SPECTRUM_LEN / webPoints;
        if (end <= start) end = start + 1;
        if (end > SPECTRUM_LEN) end = SPECTRUM_LEN;

        float sum = 0.0f;
        int n = 0;
        for (int k = start; k < end; k++) {
            sum += spectrumCombined[k];
            n++;
        }
        json += String(sum / (float)n, 1);
        if (i < webPoints - 1) json += ",";
    }
    json += "]}";

    server.send(200, "application/json", json);
}

// Burn the measurement line into the frame served by /capture. The old
// web overlay was drawn from /data, i.e. from a different frame, so it
// always lagged the image; now the line and the spectrum are the same
// snapshot.
static void drawAxisOnFrame(camera_fb_t *fb) {
    uint16_t *pix = (uint16_t *)fb->buf;
    const int w = fb->width;
    const int h = fb->height;
    const uint16_t lineColor = RGB565(255, 221, 0);   // yellow
    const uint16_t edgeColor = RGB565(110, 100, 30);  // sampled band edges

    for (int y = 0; y < h; y++) {
        int c = (int)(specSlope * (float)y + specIntercept + 0.5f);
        for (int dx = -1; dx <= 1; dx++) {
            int x = c + dx;
            if (x >= 0 && x < w) pix[(size_t)y * w + x] = lineColor;
        }
        int e1 = c - COL_AVG_RANGE;
        int e2 = c + COL_AVG_RANGE;
        if (e1 >= 0 && e1 < w) pix[(size_t)y * w + e1] = edgeColor;
        if (e2 >= 0 && e2 < w) pix[(size_t)y * w + e2] = edgeColor;
    }
}

void handleCapture() {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        server.send(500, "text/plain", "Camera capture failed");
        return;
    }

    // overlay=0 (or hideaxis=1) hides the detected-center line + band edges.
    bool drawOverlay = true;
    if (server.hasArg("overlay")) {
        drawOverlay = server.arg("overlay").toInt() != 0;
    }
    if (server.hasArg("hideaxis")) {
        drawOverlay = server.arg("hideaxis").toInt() == 0;
    }
    if (drawOverlay) drawAxisOnFrame(fb);

    uint8_t* jpg_buf = NULL;
    size_t jpg_len = 0;
    bool converted = fmt2jpg(fb->buf, fb->len, fb->width, fb->height, PIXFORMAT_RGB565, 80, &jpg_buf, &jpg_len);
    esp_camera_fb_return(fb);

    if (!converted || !jpg_buf) {
        server.send(500, "text/plain", "JPEG conversion failed");
        return;
    }

    if (server.hasArg("download")) {
        server.sendHeader("Content-Disposition",
                          "attachment; filename=\"camera.jpg\"");
    }
    server.setContentLength(jpg_len);
    server.send(200, "image/jpeg", "");
    server.client().write(jpg_buf, jpg_len);
    free(jpg_buf);
}

// ============================================================
// CAMERA SETTINGS ENDPOINTS
// ============================================================
static void sendCameraJson(bool ok, const char *err) {
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"exposure\":";
    out += String(camSettings.exposure);
    out += ",\"gain\":";
    out += String(camSettings.gain);
    out += ",\"brightness\":";
    out += String(camSettings.brightness);
    out += ",\"contrast\":";
    out += String(camSettings.contrast);
    out += ",\"saturation\":";
    out += String(camSettings.saturation);
    out += ",\"sharpness\":";
    out += String(camSettings.sharpness);
    out += ",\"denoise\":";
    out += String(camSettings.denoise);
    out += ",\"hmirror\":";
    out += String(camSettings.hmirror);
    out += ",\"vflip\":";
    out += String(camSettings.vflip);
    out += ",\"applying\":";
    out += camApplyPending ? "true" : "false";
    if (err != nullptr) {
        out += ",\"err\":\"";
        out += err;
        out += "\"";
    }
    out += "}";
    server.send(ok ? 200 : 400, "application/json", out);
}

void handleCamGet() {
    if (server.hasArg("download")) {
        server.sendHeader("Content-Disposition",
                          "attachment; filename=\"camera_settings.json\"");
    }
    sendCameraJson(true, nullptr);
}

// /cam/set?exposure=300&gain=0&brightness=0&contrast=0&saturation=0
//          &sharpness=-2&denoise=0&hmirror=0&vflip=0
// Only the supplied arguments change. Values are stored as given (no
// limits in the UI/NVS layer; applyCameraSettings clamps to the sensor
// driver ranges) and persisted immediately (the web panel applies on
// button press, not on every slider move).
void handleCamSet() {
    if (server.hasArg("exposure")) {
        camSettings.exposure = server.arg("exposure").toInt();
    }
    if (server.hasArg("gain")) {
        camSettings.gain = server.arg("gain").toInt();
    }
    if (server.hasArg("brightness")) {
        camSettings.brightness = server.arg("brightness").toInt();
    }
    if (server.hasArg("contrast")) {
        camSettings.contrast = server.arg("contrast").toInt();
    }
    if (server.hasArg("saturation")) {
        camSettings.saturation = server.arg("saturation").toInt();
    }
    if (server.hasArg("sharpness")) {
        camSettings.sharpness = server.arg("sharpness").toInt();
    }
    if (server.hasArg("denoise")) {
        camSettings.denoise = server.arg("denoise").toInt();
    }
    if (server.hasArg("hmirror")) {
        camSettings.hmirror = server.arg("hmirror").toInt();
    }
    if (server.hasArg("vflip")) {
        camSettings.vflip = server.arg("vflip").toInt();
    }

    // Do NOT write sensor registers here: initTouch() owns pads 8/7 now, so
    // SCCB writes time out ~1 s each and freeze the web server. Persist and
    // queue a camera restart for loop() instead (see camApplyPending).
    saveCameraSettings();
    camApplyPending = true;
    camApplyAt = millis();
    Serial.printf("Camera set (queued, restarting camera): exp=%d gain=%d bri=%d con=%d sat=%d sha=%d den=%d\n",
                  camSettings.exposure, camSettings.gain, camSettings.brightness,
                  camSettings.contrast, camSettings.saturation,
                  camSettings.sharpness, camSettings.denoise);
    sendCameraJson(true, nullptr);
}

void handleCamReset() {
    camSettings.exposure   = MANUAL_EXPOSURE;
    camSettings.gain       = MANUAL_GAIN;
    camSettings.brightness = 0;
    camSettings.contrast   = 0;
    camSettings.saturation = 0;
    camSettings.sharpness  = -2;
    camSettings.denoise    = 0;
    camSettings.hmirror    = 0;
    camSettings.vflip      = 0;
    saveCameraSettings();
    camApplyPending = true;
    camApplyAt = millis();
    Serial.println("Camera settings reset to defaults (queued, restarting camera)");
    sendCameraJson(true, nullptr);
}

// ============================================================
// PER-PIXEL SPECTRUM ENDPOINTS
// ============================================================
// Full-resolution combined intensity, one value per extracted row
// (SPECTRUM_LEN = 480). /data stays binned at WEB_SPECTRUM_POINTS for the
// fast wavelength plot; this endpoint feeds the pixel graph and the CSV
// snapshot without changing the dataset/model grid.
void handlePixels() {
    int peak = 0;
    float peakVal = 0.0f;
    for (int i = 0; i < SPECTRUM_LEN; i++) {
        if (spectrumCombined[i] > peakVal) {
            peakVal = spectrumCombined[i];
            peak = i;
        }
    }

    String out;
    out.reserve(SPECTRUM_LEN * 6 + 96);
    out = "{\"ok\":true,\"len\":";
    out += String(SPECTRUM_LEN);
    out += ",\"scale\":";
    out += String((int)PIXEL_GRAPH_MAX);
    out += ",\"peakPx\":";
    out += String(peak);
    out += ",\"peakNm\":";
    out += String(pixelToNm((float)peak), 1);
    out += ",\"data\":[";
    for (int i = 0; i < SPECTRUM_LEN; i++) {
        if (i > 0) out += ",";
        out += String(spectrumCombined[i], 1);
    }
    out += "]}";
    server.send(200, "application/json", out);
}

// Download a snapshot of every pixel: row, wavelength, the three raw
// channels and the combined intensity used by the graph/model.
void handlePixelsCsv() {
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"pixels.csv\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/csv", "");
    server.sendContent("pixel,wavelength_nm,r,g,b,intensity\n");

    for (int i = 0; i < SPECTRUM_LEN; i++) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%.0f,%.1f,%.1f,%.1f,%.1f,%.1f\n",
                 (double)i, (double)pixelToNm((float)i),
                 (double)spectrumSmoothR[i], (double)spectrumSmoothG[i],
                 (double)spectrumSmoothB[i], (double)spectrumCombined[i]);
        server.sendContent(buf);
    }
    server.sendContent("");
}

// Download the current spectrum as a simple wavelength,intensity table.
// No concentration column and no per-channel data: use /pixels.csv for the
// full pixel/RGB snapshot and /dataset.csv for the labelled training set.
// ?points=N resamples to N rows (default = SPECTRUM_LEN = 480).
void handleSpectrumCsv() {
    int points = server.hasArg("points") ? server.arg("points").toInt() : SPECTRUM_LEN;
    if (points < 2) points = 2;
    if (points > SPECTRUM_LEN) points = SPECTRUM_LEN;

    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"spectrum.csv\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/csv", "");
    server.sendContent("wavelength_nm,intensity\n");

    for (int i = 0; i < points; i++) {
        const int idx = (points > 1)
                            ? i * (SPECTRUM_LEN - 1) / (points - 1)
                            : 0;
        char buf[64];
        snprintf(buf, sizeof(buf), "%.1f,%.1f\n",
                 (double)pixelToNm((float)idx),
                 (double)spectrumCombined[idx]);
        server.sendContent(buf);
    }
    server.sendContent("");
}

// ============================================================
// DATASET ENDPOINTS
// ============================================================
void handleRecord() {
    if (!server.hasArg("conc")) {
        server.send(400, "application/json", "{\"ok\":false,\"err\":\"missing conc\"}");
        return;
    }
    if (lastSpectrumMs == 0) {
        server.send(409, "application/json", "{\"ok\":false,\"err\":\"no spectrum yet\"}");
        return;
    }
    if (millis() - lastSpectrumMs > 3000) {
        server.send(409, "application/json", "{\"ok\":false,\"err\":\"spectrum is stale\"}");
        return;
    }
    float conc = server.arg("conc").toFloat();
    // Any non-negative value is a valid label (100, 120, 0.5 mg/L, ...);
    // only reject values that cannot be a concentration.
    if (!isfinite(conc) || conc < 0.0f) {
        server.send(400, "application/json",
                    "{\"ok\":false,\"err\":\"conc must be a number >= 0\"}");
        return;
    }
    if (!appendSample(conc)) {
        server.send(500, "application/json", "{\"ok\":false,\"err\":\"write failed\"}");
        return;
    }
    String out = "{\"ok\":true,\"count\":";
    out += String(datasetSampleCount);
    out += "}";
    server.send(200, "application/json", out);
}

void handleDatasetDownload() {
    if (datasetFS == nullptr) {
        server.send(503, "text/plain", "dataset storage unavailable");
        return;
    }
    fs::File f = datasetFS->open(DATASET_PATH, FILE_READ);
    if (!f) {
        server.send(404, "text/plain", "dataset not found");
        return;
    }
    server.sendHeader("Content-Disposition", "attachment; filename=\"dataset.csv\"");
    server.streamFile(f, "text/csv");
    f.close();
}

void handleDatasetClear() {
    clearDataset();
    server.send(200, "application/json", "{\"ok\":true}");
}

// ---------------- Axis calibration / status endpoints ----------------
bool runAxisCalibration(); // defined with the button handlers below
bool autoAlignAxis();

// The calibrated line lives in NVS so it survives a reboot. It is only
// rewritten by a calibration - never by the per-frame pipeline.
void loadAxisCalibration() {
    axisPrefs.begin("axis", true);
    if (axisPrefs.isKey("a") && axisPrefs.isKey("b")) {
        specSlope = axisPrefs.getFloat("a", 0.0f);
        specIntercept = axisPrefs.getFloat("b", (float)CENTER_COL);
        axisDetected = true;
        axisLocked = true;
        clampSpectrumAxis();
        Serial.printf("Axis loaded from NVS: a=%.4f b=%.1f (locked)\n",
                      specSlope, specIntercept);
    }
    if (axisPrefs.isKey("inv")) {
        setSpectrumInvert(axisPrefs.getBool("inv", false));
        spectrumInvertKnown = true;
        Serial.printf("Spectrum order loaded from NVS: %s\n",
                      spectrumInvert ? "flipped (red at top)" : "normal (blue at top)");
    }
    axisPrefs.end();
}

void saveWavelengthCalibration();  // defined with the calibration table below

void saveAxisCalibration() {
    axisPrefs.begin("axis", false);
    axisPrefs.putFloat("a", specSlope);
    axisPrefs.putFloat("b", specIntercept);
    axisPrefs.putBool("inv", spectrumInvert);
    axisPrefs.end();
    // A row-order flip mirrors the wavelength table (setSpectrumInvert),
    // so persist both together or a reboot would mix old/new order.
    saveWavelengthCalibration();
}

// ---------------- Wavelength calibration (NVS) ----------------
// The measured reference lines are stored separately from the axis so
// either can be changed without touching the other. n=0 means "use the
// compile-time CAL_PIXEL_*/CAL_NM_* fallback".
static const char *CAL_PX_KEYS[] = {
    "px0", "px1", "px2", "px3", "px4", "px5", "px6", "px7"
};
static const char *CAL_NM_KEYS[] = {
    "nm0", "nm1", "nm2", "nm3", "nm4", "nm5", "nm6", "nm7"
};
static_assert(sizeof(CAL_PX_KEYS) / sizeof(CAL_PX_KEYS[0]) >= CAL_MAX_POINTS,
              "CAL_MAX_POINTS must not exceed the NVS key table (8)");
static_assert(sizeof(CAL_NM_KEYS) / sizeof(CAL_NM_KEYS[0]) >= CAL_MAX_POINTS,
              "CAL_MAX_POINTS must not exceed the NVS key table (8)");

// ---------------- Named wavelength calibration profiles ----------------
// Up to 6 named point tables live in NVS namespace "calp". The active
// profile is always mirrored into namespace "cal" (keys above), so all
// existing readers (pixelToNm, /calibration.csv) keep working unchanged.
// Each slot also stores the row-order flag it was saved under; loading a
// slot saved with the opposite order mirrors its points on the fly, so a
// spectrum flip never has to rewrite stored profiles.
#define CAL_PROFILE_COUNT 6
#define CAL_PROFILE_NAME_MAX 31
static int  calActiveProfile = -1;
static char calProfileNames[CAL_PROFILE_COUNT][CAL_PROFILE_NAME_MAX + 1] = {};
static int  calProfileCounts[CAL_PROFILE_COUNT] = {0};

static void sanitizeCalProfileName(const char *in, char *out, size_t outSize, int slot) {
    size_t o = 0;
    if (in != nullptr) {
        for (size_t i = 0; in[i] != '\0' && o + 1 < outSize; i++) {
            unsigned char c = (unsigned char)in[i];
            if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') c = ' ';
            if (o == 0 && c == ' ') continue;  // trim leading spaces
            out[o++] = (char)c;
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;    // trim trailing spaces
    out[o] = '\0';
    if (o == 0) snprintf(out, outSize, "Profile %d", slot + 1);
}

static void calProfileCountKey(char *buf, size_t len, int slot) {
    snprintf(buf, len, "p%dn", slot);
}
static void calProfileInvKey(char *buf, size_t len, int slot) {
    snprintf(buf, len, "p%div", slot);
}

static void refreshCalibrationProfileMeta() {
    Preferences calp;
    const bool open = calp.begin("calp", true);
    for (int s = 0; s < CAL_PROFILE_COUNT; s++) {
        calProfileNames[s][0] = '\0';
        calProfileCounts[s] = 0;
        if (!open) continue;
        char key[16];
        calProfileCountKey(key, sizeof(key), s);
        int n = calp.getInt(key, 0);
        if (n < 2 || n > CAL_MAX_POINTS) continue;
        snprintf(key, sizeof(key), "p%dname", s);
        String nm = calp.getString(key, String(""));
        char clean[CAL_PROFILE_NAME_MAX + 1];
        sanitizeCalProfileName(nm.c_str(), clean, sizeof(clean), s);
        strncpy(calProfileNames[s], clean, sizeof(calProfileNames[s]) - 1);
        calProfileNames[s][sizeof(calProfileNames[s]) - 1] = '\0';
        calProfileCounts[s] = n;
    }
    if (open) calp.end();
}

static bool calProfileSlotExists(int slot) {
    return slot >= 0 && slot < CAL_PROFILE_COUNT && calProfileCounts[slot] >= 2;
}

// Write one slot from the live table.
static void writeCalibrationProfileSlot(int slot, const char *name) {
    Preferences calp;
    if (!calp.begin("calp", false)) return;
    char key[16];
    snprintf(key, sizeof(key), "p%dname", slot);
    calp.putString(key, name);
    calProfileCountKey(key, sizeof(key), slot);
    calp.putInt(key, calPointCount);
    calProfileInvKey(key, sizeof(key), slot);
    calp.putInt(key, spectrumInvert ? 1 : 0);
    for (int i = 0; i < calPointCount; i++) {
        snprintf(key, sizeof(key), "p%dx%d", slot, i);
        calp.putFloat(key, calPointPx[i]);
        snprintf(key, sizeof(key), "p%dm%d", slot, i);
        calp.putFloat(key, calPointNm[i]);
    }
    calp.end();
    strncpy(calProfileNames[slot], name, sizeof(calProfileNames[slot]) - 1);
    calProfileNames[slot][sizeof(calProfileNames[slot]) - 1] = '\0';
    calProfileCounts[slot] = calPointCount;
}

static void persistActiveCalibrationProfile() {
    Preferences calp;
    if (!calp.begin("calp", false)) return;
    calp.putInt("act", calActiveProfile);
    calp.putInt("init", 1);
    calp.end();
}

// Keep the active slot in sync with the live table (points only; the name
// was fixed when the profile was saved/loaded).
static void syncActiveCalibrationProfile() {
    if (!calProfileSlotExists(calActiveProfile)) return;
    if (calPointCount < 2) return;
    char name[CAL_PROFILE_NAME_MAX + 1];
    sanitizeCalProfileName(calProfileNames[calActiveProfile], name, sizeof(name), calActiveProfile);
    writeCalibrationProfileSlot(calActiveProfile, name);
}

static bool readCalibrationProfile(int slot, char *nameOut, size_t nameLen,
                                   float *px, float *nm, int &n, bool &inv) {
    if (slot < 0 || slot >= CAL_PROFILE_COUNT) return false;
    Preferences calp;
    if (!calp.begin("calp", true)) return false;
    char key[16];
    calProfileCountKey(key, sizeof(key), slot);
    n = calp.getInt(key, 0);
    if (n < 2 || n > CAL_MAX_POINTS) { calp.end(); return false; }
    snprintf(key, sizeof(key), "p%dname", slot);
    String stored = calp.getString(key, String(""));
    sanitizeCalProfileName(stored.c_str(), nameOut, nameLen, slot);
    calProfileInvKey(key, sizeof(key), slot);
    inv = calp.getInt(key, 0) != 0;
    for (int i = 0; i < n; i++) {
        snprintf(key, sizeof(key), "p%dx%d", slot, i);
        px[i] = calp.getFloat(key, 0.0f);
        snprintf(key, sizeof(key), "p%dm%d", slot, i);
        nm[i] = calp.getFloat(key, 0.0f);
    }
    calp.end();
    return true;
}

// Mirror points when the row order changed since the slot was saved.
static void flipCalPointArrays(float *px, float *nm, int n) {
    for (int i = 0; i < n; i++) px[i] = (float)(SPECTRUM_LEN - 1) - px[i];
    for (int i = 0, j = n - 1; i < j; i++, j--) {
        float t = px[i]; px[i] = px[j]; px[j] = t;
        t = nm[i]; nm[i] = nm[j]; nm[j] = t;
    }
}

// Load profile metadata, and migrate a legacy single calibration (the
// "cal" namespace written by older firmware) into slot 0 named "Legacy".
void loadCalibrationProfiles() {
    refreshCalibrationProfileMeta();
    Preferences calp;
    bool initialized = false;
    int storedActive = -1;
    if (calp.begin("calp", true)) {
        initialized = calp.isKey("init");
        storedActive = calp.getInt("act", -1);
        calp.end();
    }
    if (!initialized) {
        if (wavelengthCalibrationActive()) {
            writeCalibrationProfileSlot(0, "Legacy");
            calActiveProfile = 0;
            Serial.printf("Migrated existing wavelength calibration to profile '%s'\n",
                          calProfileNames[0]);
        } else {
            calActiveProfile = -1;
        }
        persistActiveCalibrationProfile();
    } else {
        calActiveProfile = calProfileSlotExists(storedActive) ? storedActive : -1;
    }
    refreshCalibrationProfileMeta();
    if (calActiveProfile >= 0) {
        Serial.printf("Wavelength profile active: '%s' (%d points)\n",
                      calProfileNames[calActiveProfile],
                      calProfileCounts[calActiveProfile]);
    }
}

static String jsonEscapeCalName(const char *s) {
    String out;
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
        else if (c < 0x20) out += ' ';
        else out += (char)c;
    }
    return out;
}

void loadWavelengthCalibration() {
    Preferences calPrefs;
    if (calPrefs.begin("cal", true)) {
        int n = calPrefs.getInt("n", 0);
        int pid = calPrefs.getInt("pid", -1);
        if (n > CAL_MAX_POINTS) n = CAL_MAX_POINTS;
        if (n > 0) {
            float px[CAL_MAX_POINTS], nm[CAL_MAX_POINTS];
            for (int i = 0; i < n; i++) {
                px[i] = calPrefs.getFloat(CAL_PX_KEYS[i], 0.0f);
                nm[i] = calPrefs.getFloat(CAL_NM_KEYS[i], 0.0f);
            }
            if (setWavelengthCalibration(px, nm, n)) {
                calActiveProfile = pid;  // validated against profiles in loadCalibrationProfiles()
                Serial.printf("Wavelength calibration loaded: %d points, %.1f-%.1f nm\n",
                              calPointCount, pixelToNm(0.0f),
                              pixelToNm((float)(SPECTRUM_LEN - 1)));
            } else {
                clearWavelengthCalibration();
                calActiveProfile = -1;
                Serial.println("Wavelength calibration in NVS invalid - using default");
            }
        }
        calPrefs.end();
    }
    if (!wavelengthCalibrationActive()) {
        Serial.printf("Wavelength calibration: default 2-point (%.0f-%.0f nm)\n",
                      pixelToNm(0.0f), pixelToNm((float)(SPECTRUM_LEN - 1)));
    }
}

void saveWavelengthCalibration() {
    Preferences calPrefs;
    calPrefs.begin("cal", false);
    calPrefs.putInt("n", calPointCount);
    const int pid = (calPointCount >= 2) ? calActiveProfile : -1;
    calPrefs.putInt("pid", pid);
    for (int i = 0; i < calPointCount; i++) {
        calPrefs.putFloat(CAL_PX_KEYS[i], calPointPx[i]);
        calPrefs.putFloat(CAL_NM_KEYS[i], calPointNm[i]);
    }
    calPrefs.end();

    // Keep the active named profile in sync; an empty (reset) table
    // detaches from its profile without deleting the stored points.
    if (calPointCount >= 2) {
        syncActiveCalibrationProfile();
    } else {
        calActiveProfile = -1;
        persistActiveCalibrationProfile();
    }

    // Mirror the pixel-peak -> wavelength table to flash so it can be
    // downloaded later as /calibration.csv (datasetFS is null when no
    // data partition exists; the endpoint then rebuilds it on the fly).
    writeCalibrationRecord(calPointPx, calPointNm, calPointCount);
}

// Orientation detection needs a line that actually follows the band.
// Before the first axis calibration, fit a temporary line from this
// frame instead of sampling the fallback center column.
static int detectOrientationWithFit(camera_fb_t *fb) {
    float a = specSlope, b = specIntercept;
    if (!axisDetected) {
        float fitA = 0.0f, fitB = 0.0f;
        if (fitSpectrumAxis(fb, fitA, fitB)) {
            a = fitA;
            b = fitB;
        }
    }
    return detectSpectrumOrientation(fb, a, b);
}

// ---------------- Spectrum order endpoints (web) ----------------
// /spectrum/flip toggles the extracted row order; /spectrum/orient runs
// the red/blue centroid detector once. Both persist the result together
// with the axis so the setting survives a reboot.

// One-shot order detection, shared by the web endpoint and the on-screen
// calibration menu. Returns 1 = updated, 0 = no red/blue info, -1 = camera
// busy (a monochromatic source cannot decide the order and keeps it).
static int autoDetectSpectrumOrder() {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return -1;

    const int vote = detectOrientationWithFit(fb);
    esp_camera_fb_return(fb);

    if (vote < 0) return 0;

    setSpectrumInvert(vote != 0);
    spectrumInvertKnown = true;
    saveAxisCalibration();
    return 1;
}

static void sendSpectrumOrderJson(bool ok, const char *err) {
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"invert\":";
    out += spectrumInvert ? "true" : "false";
    out += ",\"orientKnown\":";
    out += spectrumInvertKnown ? "true" : "false";
    out += ",\"combine\":\"";
    out += combineModeName();
    out += "\",\"a\":";
    out += String(specSlope, 5);
    out += ",\"b\":";
    out += String(specIntercept, 2);
    if (err != nullptr) {
        out += ",\"err\":\"";
        out += err;
        out += "\"";
    }
    out += "}";
    server.send(200, "application/json", out);
}

void handleSpectrumFlip() {
    setSpectrumInvert(!spectrumInvert);
    spectrumInvertKnown = true;
    saveAxisCalibration();
    Serial.printf("Spectrum order flipped: %s\n",
                  spectrumInvert ? "red at top" : "blue at top");
    sendSpectrumOrderJson(true, nullptr);
}

void handleSpectrumOrient() {
    const int r = autoDetectSpectrumOrder();
    if (r < 0) {
        sendSpectrumOrderJson(false, "camera busy");
        return;
    }
    if (r == 0) {
        sendSpectrumOrderJson(false, "no red/blue info");
        return;
    }
    Serial.printf("Spectrum order auto: %s\n",
                  spectrumInvert ? "flipped (red at top)" : "normal (blue at top)");
    sendSpectrumOrderJson(true, nullptr);
}

// ---------------- Wavelength calibration endpoints (web) ----------------
static void sendCalibrationJson(bool ok, const char *err) {
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"count\":";
    out += String(calPointCount);
    out += ",\"active\":";
    out += wavelengthCalibrationActive() ? "true" : "false";
    out += ",\"uncalibrated\":";
    out += wavelengthCalibrationActive() ? "false" : "true";
    out += ",\"nmStart\":";
    out += String(pixelToNm(0.0f), 1);
    out += ",\"nmEnd\":";
    out += String(pixelToNm((float)(SPECTRUM_LEN - 1)), 1);
    out += ",\"points\":[";
    for (int i = 0; i < calPointCount; i++) {
        if (i > 0) out += ",";
        out += "[";
        out += String(calPointPx[i], 2);
        out += ",";
        out += String(calPointNm[i], 1);
        out += "]";
    }
    out += "]";
    out += ",\"profileId\":";
    out += String(calActiveProfile);
    out += ",\"profileName\":\"";
    out += (calActiveProfile >= 0 && calActiveProfile < CAL_PROFILE_COUNT)
               ? jsonEscapeCalName(calProfileNames[calActiveProfile]) : String("");
    if (err != nullptr) {
        out += ",\"err\":\"";
        out += err;
        out += "\"";
    }
    out += "}";
    server.send(ok ? 200 : 400, "application/json", out);
}

void handleCalGet() {
    sendCalibrationJson(true, nullptr);
}

// Peak-finder settings shared by /cal/peaks and /cal/match. The web page
// sends thr/prom as fractions of the frame maximum and minsep in rows.
static void parsePeakParams(float &thr, float &prom, int &minsep, int &maxp) {
    thr = server.hasArg("thr") ? server.arg("thr").toFloat() : 0.06f;
    prom = server.hasArg("prom") ? server.arg("prom").toFloat() : 0.02f;
    minsep = server.hasArg("minsep") ? server.arg("minsep").toInt() : 0;
    maxp = server.hasArg("max") ? server.arg("max").toInt() : 12;

    if (thr < 0.005f) thr = 0.005f;
    if (thr > 0.60f) thr = 0.60f;
    if (prom < 0.002f) prom = 0.002f;
    if (prom > 0.60f) prom = 0.60f;
    if (maxp < 2) maxp = 2;
    if (maxp > 16) maxp = 16;
    const int sepDefault = SPECTRUM_LEN / 96;
    if (minsep <= 0) minsep = sepDefault;
    if (minsep < 1) minsep = 1;
    if (minsep > 40) minsep = 40;
}

// Detected peaks in the current (already smoothed) spectrum. The web
// page shows them so the user only has to assign the known wavelength of
// each reference line.
void handleCalPeaks() {
    if (lastSpectrumMs == 0 || millis() - lastSpectrumMs > 3000) {
        server.send(409, "application/json",
                    "{\"ok\":false,\"err\":\"spectrum is stale\"}");
        return;
    }

    float thr, prom;
    int minsep, maxp;
    parsePeakParams(thr, prom, minsep, maxp);

    SpectrumPeak peaks[16];
    const int n = findSpectrumPeaksEx(spectrumCombined, SPECTRUM_LEN, peaks,
                                      maxp, thr, prom, minsep);

    String out = "{\"ok\":true,\"count\":";
    out += String(n);
    out += ",\"thr\":";
    out += String(thr, 4);
    out += ",\"prom\":";
    out += String(prom, 4);
    out += ",\"minsep\":";
    out += String(minsep);
    out += ",\"points\":[";
    for (int i = 0; i < n; i++) {
        if (i > 0) out += ",";
        out += "{\"px\":";
        out += String(peaks[i].pos, 2);
        out += ",\"nm\":";
        out += String(pixelToNm(peaks[i].pos), 1);
        out += ",\"val\":";
        out += String(peaks[i].value, 1);
        out += ",\"prom\":";
        out += String(peaks[i].prominence, 1);
        out += "}";
    }
    out += "]}";
    server.send(200, "application/json", out);
}

// The reference-lamp presets the UI can offer for auto matching.
void handleCalLamps() {
    String out = "{\"ok\":true,\"lamps\":[";
    bool first = true;
    for (int i = 0; i < LAMP_PRESET_COUNT; i++) {
        if (!lampPresetAvailable(i)) continue;
        if (!first) out += ",";
        first = false;
        out += "{\"name\":\"";
        out += LAMP_PRESETS[i].name;
        out += "\",\"lines\":[";
        for (int k = 0; k < LAMP_PRESETS[i].count; k++) {
            if (k > 0) out += ",";
            out += String(LAMP_PRESETS[i].lines[k], 1);
        }
        out += "]}";
    }
    out += "]}";
    server.send(200, "application/json", out);
}

// RMS distance (rows) of the matched points from their own least-squares
// rows <- nm line. A small residual means the match is self-consistent.
static float calResidualRows(const float *px, const float *nm, int n,
                             float *scaleOut, float *offsetOut) {
    if (px == nullptr || nm == nullptr || n < 2) return 0.0f;

    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < n; i++) {
        sx += nm[i];
        sy += px[i];
        sxx += (double)nm[i] * (double)nm[i];
        sxy += (double)nm[i] * (double)px[i];
    }
    const double den = n * sxx - sx * sx;
    if (fabs(den) < 1e-9) return 0.0f;

    const double a = (n * sxy - sx * sy) / den;   // rows per nm
    const double b = (sy - a * sx) / (double)n;
    double err = 0;
    for (int i = 0; i < n; i++) {
        const double e = px[i] - (a * nm[i] + b);
        err += e * e;
    }
    if (scaleOut != nullptr) *scaleOut = (float)a;
    if (offsetOut != nullptr) *offsetOut = (float)b;
    return (float)sqrt(err / (double)n);
}

// Local helper defined further down (with the on-screen calibration menu).
// Declared here because the web handler below uses it; the Arduino
// prototype generator would put the same declaration at the top anyway.
static int matchLampLines(const SpectrumPeak *peaks, int np, int lampIndex,
                          float *px, float *nm);

// Suggest a wavelength calibration from a reference lamp without storing
// it: the user inspects the preview (residual, missed lines) and presses
// Apply, which goes through /cal/set like the manual flow.
void handleCalMatch() {
    if (lastSpectrumMs == 0 || millis() - lastSpectrumMs > 3000) {
        server.send(409, "application/json",
                    "{\"ok\":false,\"err\":\"spectrum is stale\"}");
        return;
    }

    int lampIndex = server.hasArg("lamp") ? server.arg("lamp").toInt() : 0;
    if (lampIndex < 0) lampIndex = 0;
    if (lampIndex >= LAMP_PRESET_COUNT) lampIndex = LAMP_PRESET_COUNT - 1;
    if (!lampPresetAvailable(lampIndex)) {
        server.send(400, "application/json",
                    "{\"ok\":false,\"err\":\"no reference lamp defined (add one to LAMP_PRESETS)\"}");
        return;
    }

    float thr, prom;
    int minsep, maxp;
    parsePeakParams(thr, prom, minsep, maxp);

    SpectrumPeak peaks[16];
    const int np = findSpectrumPeaksEx(spectrumCombined, SPECTRUM_LEN, peaks,
                                       maxp, thr, prom, minsep);

    float px[CAL_MAX_POINTS], nm[CAL_MAX_POINTS];
    const int n = matchLampLines(peaks, np, lampIndex, px, nm);

    float scale = 0.0f, offset = 0.0f;
    const float rms = calResidualRows(px, nm, n, &scale, &offset);
    const float span = (n > 0) ? (nm[n - 1] - nm[0]) : 0.0f;

    // RANSAC can fit three unrelated peaks to a squeezed lamp pattern
    // (the tolerance is in rows, so compression is not penalised). Flag
    // such suggestions instead of silently offering them: too few lines,
    // too narrow a span, or a dispersion far from the current mapping.
    String note = "";
    if (n < 3) {
        note = "fewer than 3 lines";
    } else if (span < LAMP_MIN_SPAN_NM) {
        note = "span too small for a reliable map";
    } else if (n * 10 < LAMP_PRESETS[lampIndex].count * 6) {
        note = "only part of the lamp was matched";
    } else if (calPointCount >= 2) {
        const float spanPx = calPointPx[calPointCount - 1] - calPointPx[0];
        const float spanNm = calPointNm[calPointCount - 1] - calPointNm[0];
        if (spanNm > 1.0f) {
            const float expected = spanPx / spanNm;
            if (scale < expected * 0.5f || scale > expected * 2.0f) {
                note = "dispersion far from the stored calibration";
            }
        }
    }

    String out = "{\"ok\":true,\"lamp\":\"";
    out += LAMP_PRESETS[lampIndex].name;
    out += "\",\"matched\":";
    out += String(n);
    out += ",\"of\":";
    out += String(LAMP_PRESETS[lampIndex].count);
    out += ",\"weak\":";
    out += (note.length() > 0) ? "true" : "false";
    out += ",\"note\":\"";
    out += note;
    out += "\"";
    out += ",\"residualRows\":";
    out += String(rms, 2);
    out += ",\"spanNm\":";
    out += String(span, 1);
    out += ",\"rowsPerNm\":";
    out += String(scale, 4);
    out += ",\"points\":[";
    for (int i = 0; i < n; i++) {
        int bi = 0;
        float bd = 1e9f;
        for (int k = 0; k < np; k++) {
            const float d = fabsf(peaks[k].pos - px[i]);
            if (d < bd) { bd = d; bi = k; }
        }
        if (i > 0) out += ",";
        out += "{\"px\":";
        out += String(px[i], 2);
        out += ",\"nm\":";
        out += String(nm[i], 1);
        out += ",\"val\":";
        out += String(peaks[bi].value, 1);
        out += ",\"prom\":";
        out += String(peaks[bi].prominence, 1);
        out += "}";
    }
    out += "],\"missing\":[";
    bool first = true;
    for (int i = 0; i < LAMP_PRESETS[lampIndex].count; i++) {
        const float line = LAMP_PRESETS[lampIndex].lines[i];
        bool used = false;
        for (int k = 0; k < n; k++) {
            // Lines closer than the merge tolerance share one peak (the
            // 577/579 doublet), so they are not reported as missed.
            if (fabsf(nm[k] - line) < LAMP_MERGE_NM) { used = true; break; }
        }
        if (used) continue;
        if (!first) out += ",";
        first = false;
        out += String(line, 1);
    }
    out += "]}";
    server.send(200, "application/json", out);
}

// points=<px>:<nm>,<px>:<nm>,...   (2..CAL_MAX_POINTS pairs)
void handleCalSet() {
    String arg = server.arg("points");
    if (arg.length() == 0) {
        sendCalibrationJson(false, "missing points");
        return;
    }

    int pairs = 1;
    for (unsigned int i = 0; i < arg.length(); i++) {
        if (arg[i] == ',') pairs++;
    }
    if (pairs > CAL_MAX_POINTS) {
        sendCalibrationJson(false, "too many points");
        return;
    }

    float px[CAL_MAX_POINTS], nm[CAL_MAX_POINTS];
    int n = 0;
    int start = 0;
    while (start < (int)arg.length() && n < CAL_MAX_POINTS) {
        int comma = arg.indexOf(',', start);
        String pair = (comma < 0) ? arg.substring(start)
                                  : arg.substring(start, comma);
        int colon = pair.indexOf(':');
        if (colon > 0) {
            px[n] = pair.substring(0, colon).toFloat();
            nm[n] = pair.substring(colon + 1).toFloat();
            n++;
        }
        if (comma < 0) break;
        start = comma + 1;
    }
    if (n < 2) {
        sendCalibrationJson(false, "need at least 2 points");
        return;
    }
    if (!setWavelengthCalibration(px, nm, n)) {
        sendCalibrationJson(false, "need at least 2 distinct pixel rows");
        return;
    }

    saveWavelengthCalibration();
    Serial.printf("Wavelength calibration: %d points, %.1f-%.1f nm\n",
                  calPointCount, pixelToNm(0.0f),
                  pixelToNm((float)(SPECTRUM_LEN - 1)));
    sendCalibrationJson(true, nullptr);
}

void handleCalReset() {
    clearWavelengthCalibration();
    saveWavelengthCalibration();
    Serial.println("Wavelength calibration reset to default");
    sendCalibrationJson(true, nullptr);
}

// Clear the measured calibration completely: the firmware falls back to
// the compile-time 2-point mapping and the UI reports "not calibrated".
// Also removes the mirrored /calibration.csv record so the reset is not
// mistaken for a saved calibration.
void uncalibrateWavelength() {
    clearWavelengthCalibration();
    saveWavelengthCalibration();
    if (datasetFS != nullptr) datasetFS->remove(CAL_RECORD_PATH);
    Serial.println("Wavelength calibration cleared (uncalibrated)");
}

void handleCalUncalibrate() {
    uncalibrateWavelength();
    sendCalibrationJson(true, nullptr);
}

// ---------------- Named calibration profiles (web) ----------------
static void sendCalibrationProfilesJson(bool ok, const char *err) {
    refreshCalibrationProfileMeta();
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"active\":";
    out += String(calActiveProfile);
    out += ",\"activeName\":\"";
    out += (calActiveProfile >= 0 && calActiveProfile < CAL_PROFILE_COUNT)
               ? jsonEscapeCalName(calProfileNames[calActiveProfile]) : String("");
    out += "\",\"profiles\":[";
    for (int s = 0; s < CAL_PROFILE_COUNT; s++) {
        if (calProfileCounts[s] < 2) continue;
        if (out.endsWith("[") == false && out.endsWith(",") == false && s > 0) out += ",";
        out += "{\"id\":";
        out += String(s);
        out += ",\"name\":\"";
        out += jsonEscapeCalName(calProfileNames[s]);
        out += "\",\"count\":";
        out += String(calProfileCounts[s]);
        out += "}";
    }
    out += "]";
    if (err != nullptr) {
        out += ",\"err\":\"";
        out += err;
        out += "\"";
    }
    out += "}";
    server.send(ok ? 200 : 400, "application/json", out);
}

void handleCalProfiles() {
    sendCalibrationProfilesJson(true, nullptr);
}

// Save the live table as a profile. ?name=<text> gives the name (blank =
// keep the existing name when overwriting, else "Profile N"); ?id=N
// overwrites that slot, otherwise the first free slot is used.
void handleCalProfileSave() {
    if (!wavelengthCalibrationActive()) {
        sendCalibrationProfilesJson(false, "no active calibration to save");
        return;
    }
    refreshCalibrationProfileMeta();
    int slot = -1;
    if (server.hasArg("id")) {
        slot = server.arg("id").toInt();
        if (slot < 0 || slot >= CAL_PROFILE_COUNT) {
            sendCalibrationProfilesJson(false, "invalid profile id");
            return;
        }
    } else {
        for (int s = 0; s < CAL_PROFILE_COUNT; s++) {
            if (calProfileCounts[s] < 2) { slot = s; break; }
        }
        if (slot < 0) {
            sendCalibrationProfilesJson(false, "profile slots full (6) - delete one first");
            return;
        }
    }
    char name[CAL_PROFILE_NAME_MAX + 1];
    if (server.hasArg("name")) {
        sanitizeCalProfileName(server.arg("name").c_str(), name, sizeof(name), slot);
        // sanitize() substitutes a default for blank input; keep the old
        // name when overwriting a slot with a blank name.
        if (server.arg("name").length() == 0 && calProfileSlotExists(slot)) {
            strncpy(name, calProfileNames[slot], sizeof(name) - 1);
            name[sizeof(name) - 1] = '\0';
        }
    } else if (calProfileSlotExists(slot)) {
        strncpy(name, calProfileNames[slot], sizeof(name) - 1);
        name[sizeof(name) - 1] = '\0';
    } else {
        sanitizeCalProfileName("", name, sizeof(name), slot);
    }
    writeCalibrationProfileSlot(slot, name);
    calActiveProfile = slot;
    persistActiveCalibrationProfile();
    saveWavelengthCalibration();  // mirrors to "cal" + /calibration.csv, re-syncs slot
    Serial.printf("Calibration profile saved: id=%d name='%s' (%d points)\n",
                  slot, calProfileNames[slot], calPointCount);
    sendCalibrationProfilesJson(true, nullptr);
}

void handleCalProfileLoad() {
    if (!server.hasArg("id")) {
        sendCalibrationProfilesJson(false, "missing id");
        return;
    }
    const int slot = server.arg("id").toInt();
    char name[CAL_PROFILE_NAME_MAX + 1];
    float px[CAL_MAX_POINTS], nm[CAL_MAX_POINTS];
    int n = 0;
    bool inv = false;
    if (!readCalibrationProfile(slot, name, sizeof(name), px, nm, n, inv)) {
        sendCalibrationProfilesJson(false, "profile not found");
        return;
    }
    // Saved under the opposite row order: mirror back to the current one.
    if (inv != spectrumInvert) flipCalPointArrays(px, nm, n);
    if (!setWavelengthCalibration(px, nm, n)) {
        sendCalibrationProfilesJson(false, "profile table invalid");
        return;
    }
    calActiveProfile = slot;
    persistActiveCalibrationProfile();
    saveWavelengthCalibration();
    refreshCalibrationProfileMeta();
    Serial.printf("Calibration profile loaded: id=%d name='%s' (%d points)\n",
                  slot, calProfileNames[slot], calPointCount);
    sendCalibrationProfilesJson(true, nullptr);
}

// Deleting the active profile only detaches it; the live table stays
// active (unsaved) so nothing on screen changes unexpectedly.
void handleCalProfileDelete() {
    if (!server.hasArg("id")) {
        sendCalibrationProfilesJson(false, "missing id");
        return;
    }
    const int slot = server.arg("id").toInt();
    refreshCalibrationProfileMeta();
    if (!calProfileSlotExists(slot)) {
        sendCalibrationProfilesJson(false, "profile not found");
        return;
    }
    Preferences calp;
    if (calp.begin("calp", false)) {
        char key[16];
        snprintf(key, sizeof(key), "p%dname", slot);
        calp.remove(key);
        calProfileCountKey(key, sizeof(key), slot);
        calp.remove(key);
        calProfileInvKey(key, sizeof(key), slot);
        calp.remove(key);
        for (int i = 0; i < CAL_MAX_POINTS; i++) {
            snprintf(key, sizeof(key), "p%dx%d", slot, i);
            calp.remove(key);
            snprintf(key, sizeof(key), "p%dm%d", slot, i);
            calp.remove(key);
        }
        calp.end();
    }
    calProfileNames[slot][0] = '\0';
    calProfileCounts[slot] = 0;
    if (calActiveProfile == slot) {
        calActiveProfile = -1;
        persistActiveCalibrationProfile();
        saveWavelengthCalibration();  // updates pid=-1 in the "cal" mirror
    }
    Serial.printf("Calibration profile deleted: id=%d\n", slot);
    sendCalibrationProfilesJson(true, nullptr);
}

// Download the saved calibration table: one row per measured pixel peak
// and its assigned wavelength. The same table is mirrored to flash as
// /calibration.csv whenever the calibration is saved.
void handleCalibrationCsv() {
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"calibration.csv\"");

    if (datasetFS != nullptr) {
        fs::File f = datasetFS->open(CAL_RECORD_PATH, FILE_READ);
        if (f) {
            server.streamFile(f, "text/csv");
            f.close();
            return;
        }
    }

    // No stored record yet (default 2-point mapping): emit the live table.
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/csv", "");
    server.sendContent("pixel,wavelength_nm\n");
    for (int i = 0; i < calPointCount; i++) {
        char buf[48];
        snprintf(buf, sizeof(buf), "%.2f,%.1f\n",
                 (double)calPointPx[i], (double)calPointNm[i]);
        server.sendContent(buf);
    }
    server.sendContent("");
}

// Download the peaks the peak finder currently detects: pixel position,
// wavelength from the active calibration, intensity and prominence.
void handleCalPeaksCsv() {
    float thr, prom;
    int minsep, maxp;
    parsePeakParams(thr, prom, minsep, maxp);

    SpectrumPeak peaks[16];
    const int n = findSpectrumPeaksEx(spectrumCombined, SPECTRUM_LEN, peaks,
                                      maxp, thr, prom, minsep);

    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"calibration_peaks.csv\"");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/csv", "");
    server.sendContent("pixel,wavelength_nm,intensity,prominence\n");
    for (int i = 0; i < n; i++) {
        char buf[80];
        snprintf(buf, sizeof(buf), "%.2f,%.1f,%.1f,%.1f\n",
                 (double)peaks[i].pos, (double)pixelToNm(peaks[i].pos),
                 (double)peaks[i].value, (double)peaks[i].prominence);
        server.sendContent(buf);
    }
    server.sendContent("");
}

void handleCalibrate() {
    bool ok = runAxisCalibration();
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"locked\":";
    out += axisLocked ? "true" : "false";
    out += ",\"a\":";
    out += String(specSlope, 5);
    out += ",\"b\":";
    out += String(specIntercept, 2);
    out += "}";
    server.send(200, "application/json", out);
}

void handleAxis() {
    String out = "{\"a\":";
    out += String(specSlope, 5);
    out += ",\"b\":";
    out += String(specIntercept, 2);
    out += ",\"detected\":";
    out += axisDetected ? "true" : "false";
    out += ",\"locked\":";
    out += axisLocked ? "true" : "false";
    out += "}";
    server.send(200, "application/json", out);
}

// One-shot detection used by /axis/auto and serial 'a': fit the current
// frame, lock the result and store it. Never runs on its own.
bool autoAlignAxis() {
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) return false;

    float a = 0.0f, b = 0.0f;
    bool ok = fitSpectrumAxis(fb, a, b);
    int orient = ok ? detectSpectrumOrientation(fb, a, b) : -1;
    esp_camera_fb_return(fb);

    if (!ok) {
        Serial.println("Auto axis: no spectrum detected");
        return false;
    }

    specSlope = a;
    specIntercept = b;
    axisDetected = true;
    axisLocked = true;
    clampSpectrumAxis();
    if (orient >= 0) {
        setSpectrumInvert(orient != 0);
        spectrumInvertKnown = true;
    }
    saveAxisCalibration();
    Serial.printf("Auto axis: a=%.4f b=%.1f (locked), order=%s\n",
                  specSlope, specIntercept,
                  spectrumInvertKnown ? (spectrumInvert ? "flipped" : "normal") : "unchanged");
    return true;
}

// Drop the manual lock and let the per-frame tracker take over again
// (only useful when AXIS_AUTO_DETECT is 1).
void handleAxisAuto() {
    bool ok = autoAlignAxis();
    String out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"locked\":";
    out += axisLocked ? "true" : "false";
    out += ",\"a\":";
    out += String(specSlope, 5);
    out += ",\"b\":";
    out += String(specIntercept, 2);
    out += "}";
    server.send(200, "application/json", out);
}

// ---------------- Manual axis trim (web) ----------------
// Detection can land a few pixels (or a fraction of a degree) off when the
// band is weak or partly clipped. These endpoints move/lock the calibrated
// line by hand. Writes to NVS are deferred so a burst of clicks costs one
// flash write instead of one per request.
bool          axisSavePending = false;
unsigned long axisSaveAt      = 0;

static void sendAxisJson() {
    String out = "{\"ok\":true";
    out += ",\"a\":";
    out += String(specSlope, 5);
    out += ",\"b\":";
    out += String(specIntercept, 2);
    out += ",\"locked\":";
    out += axisLocked ? "true" : "false";
    out += "}";
    server.send(200, "application/json", out);
}

// Apply a delta, keep the line inside the sensor, lock it and queue a save.
static void axisTrimApply(float da, float db) {
    specSlope += da;
    specIntercept += db;
    if (specSlope > AXIS_MAX_SLOPE)  specSlope = AXIS_MAX_SLOPE;
    if (specSlope < -AXIS_MAX_SLOPE) specSlope = -AXIS_MAX_SLOPE;
    axisDetected = true;
    axisLocked   = true;
    clampSpectrumAxis();
    axisSavePending = true;
    axisSaveAt = millis();
    Serial.printf("Axis trim: a=%.4f b=%.1f\n", specSlope, specIntercept);
}

// /axis/nudge?da=<px-per-row>&db=<px>
void handleAxisNudge() {
    float da = server.hasArg("da") ? server.arg("da").toFloat() : 0.0f;
    float db = server.hasArg("db") ? server.arg("db").toFloat() : 0.0f;
    if (!isfinite(da) || !isfinite(db)) {
        server.send(400, "application/json", "{\"ok\":false,\"err\":\"bad value\"}");
        return;
    }
    axisTrimApply(da, db);
    sendAxisJson();
}

// /axis/set?a=<a>&b=<b>  (absolute values)
void handleAxisSet() {
    float a = server.hasArg("a") ? server.arg("a").toFloat() : specSlope;
    float b = server.hasArg("b") ? server.arg("b").toFloat() : specIntercept;
    if (!isfinite(a) || !isfinite(b)) {
        server.send(400, "application/json", "{\"ok\":false,\"err\":\"bad value\"}");
        return;
    }
    specSlope = a;
    specIntercept = b;
    axisTrimApply(0.0f, 0.0f);
    sendAxisJson();
}

// /axis/reset -> horizontal line through CENTER_COL
void handleAxisReset() {
    specSlope = 0.0f;
    specIntercept = (float)CENTER_COL;
    axisTrimApply(0.0f, 0.0f);
    sendAxisJson();
}

// /axis/save -> flush a pending trim immediately
void handleAxisSave() {
    saveAxisCalibration();
    axisSavePending = false;
    sendAxisJson();
}

// ============================================================
// SETUP
// ============================================================
void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
        Serial.printf("[ap] client connected (aid=%u)\n",
                      (unsigned)info.wifi_ap_staconnected.aid);
    } else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
        Serial.println("[ap] client disconnected");
    }
}

void setup() {
    Serial.begin(115200);
    while (!Serial && millis() < 3000);

    Serial.println("\n=== ESP32-S3 Spectrometer + Web (AP mode, column-center, RGB-separate) ===");

    pinMode(DARKFRAME_BUTTON_PIN, INPUT_PULLUP); // BOOT button: HIGH = not pressed, LOW = pressed
#if CAL_BUTTON_PIN >= 0
    pinMode(CAL_BUTTON_PIN, INPUT_PULLUP);
#endif

    // Init LCD
    if (!initDisplay()) {
        Serial.println("Display init failed!");
    }

    // Init Camera
    loadCameraSettings();
    if (!initCamera()) {
        gfx->setCursor(10, 50);
        gfx->setTextColor(RED);
        gfx->println("CAMERA FAILED!");
        gfx->flush();
        while (1) delay(100);
    }

    resetTemporalBuffer();
    loadAxisCalibration();
    loadWavelengthCalibration();
    loadCalibrationProfiles();
#if !SPECTRUM_AUTO_ORIENT
    // No runtime detection: keep the compile-time/NVS order as final.
    spectrumInvertKnown = true;
#endif
    Serial.printf("Spectrum combine: %s, row order: %s\n",
                  combineModeName(),
                  spectrumInvertKnown ? (spectrumInvert ? "flipped" : "normal") : "auto pending");

    // Init WiFi AP
    WiFi.onEvent(onWiFiEvent);
    if (!WiFi.softAP(ssid, password)) {
        Serial.println("WiFi AP failed to start!");
    }
    WiFi.setSleep(false);
    IPAddress IP = WiFi.softAPIP();
    Serial.print("WiFi AP started: ");
    Serial.println(ssid);
    Serial.print("IP address: ");
    Serial.println(IP);
    Serial.printf("AP channel: %d\n", WiFi.channel());

    // Captive portal: resolve every hostname to this AP so phones/PCs pop
    // up the page automatically after joining the network. Typing
    // http://192.168.4.1 (or http://spectrometer.local) still works.
    dnsServer.start(53, "*", WiFi.softAPIP());
    Serial.println("Captive portal DNS started");

    if (MDNS.begin("spectrometer")) {
        MDNS.addService("http", "tcp", 80);
        Serial.println("mDNS: http://spectrometer.local");
    }

    // Web server must be listening BEFORE the boot splash delay,
    // otherwise a client that joins the AP right away gets
    // "connection refused" and no request ever reaches the board.
    server.on("/", HTTP_GET, handleRoot);
    server.on("/data", HTTP_GET, handleData);
    server.on("/capture", HTTP_GET, handleCapture);
    server.on("/record", HTTP_GET, handleRecord);
    server.on("/dataset.csv", HTTP_GET, handleDatasetDownload);
    server.on("/dataset/clear", HTTP_GET, handleDatasetClear);
    server.on("/calibrate", HTTP_GET, handleCalibrate);
    server.on("/axis", HTTP_GET, handleAxis);
    server.on("/axis/auto", HTTP_GET, handleAxisAuto);
    server.on("/axis/nudge", HTTP_GET, handleAxisNudge);
    server.on("/axis/set", HTTP_GET, handleAxisSet);
    server.on("/axis/reset", HTTP_GET, handleAxisReset);
    server.on("/axis/save", HTTP_GET, handleAxisSave);
    server.on("/spectrum/flip", HTTP_GET, handleSpectrumFlip);
    server.on("/spectrum/orient", HTTP_GET, handleSpectrumOrient);
    server.on("/cal", HTTP_GET, handleCalGet);
    server.on("/cal/peaks", HTTP_GET, handleCalPeaks);
    server.on("/cal/lamps", HTTP_GET, handleCalLamps);
    server.on("/cal/match", HTTP_GET, handleCalMatch);
    server.on("/cal/set", HTTP_GET, handleCalSet);
    server.on("/cal/reset", HTTP_GET, handleCalReset);
    server.on("/cal/uncalibrate", HTTP_GET, handleCalUncalibrate);
    server.on("/cal/profiles", HTTP_GET, handleCalProfiles);
    server.on("/cal/profile/save", HTTP_GET, handleCalProfileSave);
    server.on("/cal/profile/load", HTTP_GET, handleCalProfileLoad);
    server.on("/cal/profile/delete", HTTP_GET, handleCalProfileDelete);
    server.on("/calibration.csv", HTTP_GET, handleCalibrationCsv);
    server.on("/cal/peaks.csv", HTTP_GET, handleCalPeaksCsv);
    server.on("/pixels", HTTP_GET, handlePixels);
    server.on("/pixels.csv", HTTP_GET, handlePixelsCsv);
    server.on("/spectrum.csv", HTTP_GET, handleSpectrumCsv);
    server.on("/cam", HTTP_GET, handleCamGet);
    server.on("/cam/set", HTTP_GET, handleCamSet);
    server.on("/cam/reset", HTTP_GET, handleCamReset);
    server.on("/ping", HTTP_GET, []() {
        server.send(200, "text/plain", "pong");
    });
    // Anything else is treated as a captive-portal probe (Android's
    // /generate_204, Apple's /hotspot-detect.html, Windows NCSI, ...) and
    // redirected to the main page so the phone/PC opens it by itself.
    server.onNotFound([]() {
        String uri = server.uri();
        Serial.printf("PORTAL %s\n", uri.c_str());
        String target = String("http://") + WiFi.softAPIP().toString() + "/";
        server.sendHeader("Location", target, true);
        server.send(302, "text/plain", "");
    });
    server.begin();
    httpsProbe.begin();
    Serial.println("Web server started on port 80");
    Serial.printf("Open: http://%s/   (no port needed, HTTP/80)\n",
                  WiFi.softAPIP().toString().c_str());

    // Dataset storage + touch panel
    initDataset();
    initTouch();

    // Show IP on LCD (boot splash)
    gfx->fillScreen(BLACK);
    gfx->setTextColor(CYAN);
    gfx->setCursor(10, 200);
    gfx->println("WiFi AP Started");
    gfx->setCursor(10, 220);
    gfx->print("SSID: ");
    gfx->println(ssid);
    gfx->setCursor(10, 240);
    gfx->print("IP: ");
    gfx->println(IP.toString());
    gfx->setCursor(10, 258);
    gfx->setTextSize(1);
    gfx->println("http://192.168.4.1");
    gfx->flush();
    delay(1500);

    // Initial LCD screen
    gfx->fillScreen(BLACK);
    drawAxes();
    drawColorBar();
    drawPredictButton(false);
    drawFuncButton(false);
    drawGraphButton(false);
    gfx->flush();

    Serial.println("Setup complete. Starting capture...");
    Serial.println("Serial commands: c=axis calibrate (locks), d=dark frame, p=predict, a=auto align, i=flip spectrum order, m=calibration menu, w=wavelength peaks, r=uncalibrate wavelength, g=graph mode");
}

// ============================================================
// BUTTON HANDLING (BOOT short/long press, on-screen touch button)
// ============================================================
unsigned long lastFrameTime = 0;
unsigned long popupUntil = 0;
float popupValue = 0.0f;
bool popupOk = false;

void triggerPrediction() {
    float v = 0.0f;
    bool ok = runPrediction(v);
    popupValue = v;
    popupOk = ok;
    popupUntil = millis() + 4000;
    Serial.printf("Predict: %s value=%.3f\n", ok ? "ok" : "not-ready", v);
}

static void sortFloats(float *v, int n) {
    for (int i = 1; i < n; i++) {
        float key = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > key) {
            v[j + 1] = v[j];
            j--;
        }
        v[j + 1] = key;
    }
}

// Axis (tilt/offset) calibration: average the fitted center line over a
// short burst and lock it in. Point the spectrometer at a known, steady
// light source before running this. While locked, updateSpectrumAxis()
// stops tracking so the line only changes on the next calibration
// ('c' = 20-frame median, 'a' or /axis/auto = single-frame refit).
bool runAxisCalibration() {
    gfx->fillScreen(BLACK);
    gfx->setTextSize(1);
    gfx->setTextColor(YELLOW);
    gfx->setCursor(10, DISP_HEIGHT / 2);
    gfx->println("Axis calibration...");
    gfx->println("Point at a steady light source");
    gfx->flush();

    const int N = 20;
    float slopes[N], intercepts[N];
    int m = 0;
    int orientValid = 0, orientFlip = 0;

    for (int i = 0; i < N; i++) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb) {
            float a = 0.0f, b = 0.0f;
            if (fitSpectrumAxis(fb, a, b)) {
                slopes[m] = a;
                intercepts[m] = b;
                m++;

                int orient = detectSpectrumOrientation(fb, a, b);
                if (orient >= 0) {
                    orientValid++;
                    if (orient != 0) orientFlip++;
                }
            }
            esp_camera_fb_return(fb);
        }
        delay(40);
    }

    gfx->fillScreen(BLACK);
    gfx->setTextSize(1);
    gfx->setCursor(10, DISP_HEIGHT / 2);

    if (m >= 5) {
        sortFloats(slopes, m);
        sortFloats(intercepts, m);
        specSlope = slopes[m / 2];
        specIntercept = intercepts[m / 2];
        axisDetected = true;
        axisLocked = true;   // freeze the line until the next calibration
        clampSpectrumAxis();
        // Only change the row order when enough frames had both a red and
        // a blue end; a monochromatic source must not flip the spectrum.
        if (orientValid >= 5) {
            setSpectrumInvert(orientFlip * 2 > orientValid);
            spectrumInvertKnown = true;
        }
        saveAxisCalibration();
        gfx->setTextColor(GREEN);
        gfx->printf("Axis OK (locked)\n a = %+.4f\n b = %.1f px\n order: %s",
                    specSlope, specIntercept,
                    spectrumInvertKnown ? (spectrumInvert ? "flipped" : "normal") : "unchanged");
        Serial.printf("Axis calib: a=%.4f b=%.1f (from %d frames, locked), order=%s (%d/%d flipped)\n",
                      specSlope, specIntercept, m,
                      spectrumInvertKnown ? (spectrumInvert ? "flipped" : "normal") : "unchanged",
                      orientFlip, orientValid);
    } else {
        gfx->setTextColor(RED);
        gfx->println("Axis calibration failed");
        gfx->println("(no spectrum detected)");
        Serial.printf("Axis calib failed (only %d valid frames)\n", m);
    }
    gfx->flush();
    delay(1500);

    gfx->fillScreen(BLACK);
    drawAxes();
    drawColorBar();
    drawPredictButton(false);
    drawFuncButton(false);
    gfx->flush();
    lastFrameTime = millis();
    return (m >= 5);
}

void runDarkFrame() {
    gfx->fillScreen(BLACK);
    gfx->setTextSize(1);
    gfx->setTextColor(YELLOW);
    gfx->setCursor(10, DISP_HEIGHT / 2);
    gfx->println("Capturing dark frame...");
    gfx->println("Cover the spectrometer slit!");
    gfx->flush();
    delay(2000);

    captureDarkFrame(); // also resets the temporal buffer internally

    gfx->fillScreen(BLACK);
    gfx->setTextColor(GREEN);
    gfx->setCursor(10, DISP_HEIGHT / 2);
    gfx->println("Dark frame captured!");
    gfx->flush();
    delay(1000);

    gfx->fillScreen(BLACK);
    drawAxes();
    drawColorBar();
    drawPredictButton(false);
    drawFuncButton(false);
    gfx->flush();
    lastFrameTime = millis();
}

// ============================================================
// CALIBRATION MENU (on-screen, touch)
// ============================================================
// Fallback for when the web page cannot be opened: the MENU button shows
// this list on the LCD and every action runs locally. Wavelength
// calibration needs the known lines of a reference lamp, so it works from
// compiled-in presets: tap "Lamp preset" to cycle, then "Calibrate
// wavelength" to match the detected peaks to that lamp and save the table.
// (LampPreset / LAMP_PRESETS live near the top of the file - see the note
// there about the Arduino prototype generator.)

bool menuOpen = false;
int menuPage = 0;                  // 0 = calibration, 1 = camera settings
int lampPresetIndex = 0;
int menuSel = -1;                 // BOOT-button highlight (-1 = none)
char menuStatus[72] = "";

static int menuRowCount() {
    return (menuPage == 1) ? MENU_ROW_COUNT_CAM : MENU_ROW_COUNT_CAL;
}

// Match the preset lines to detected peaks without trusting the current
// mapping: every (line pair, peak pair) hypothesis gives an affine
// row<-nm map, and the one that explains the most lines wins (RANSAC
// style). Dispersion is close enough to linear over one frame for this
// to pick the right lines even when the placeholder map is far off.
//
// The tolerance is a few rows (not nm) so a "compressed" hypothesis that
// squeezes the whole lamp into a small part of the sensor cannot match
// unrelated peaks. A merged doublet (577/579 nm in a fluorescent tube)
// may share one peak; it still counts as a single row.
static int matchLampHypothesis(const SpectrumPeak *peaks, int np,
                               int lampIndex, float scale, float offset,
                               float *px, float *nm, float *errorOut) {
    const LampPreset &lamp = LAMP_PRESETS[lampIndex];

    int owner[LAMP_MAX_PEAKS];
    for (int i = 0; i < np && i < LAMP_MAX_PEAKS; i++) owner[i] = -1;

    int n = 0;
    float error = 0.0f;

    for (int i = 0; i < lamp.count; i++) {
        const float predict = scale * lamp.lines[i] + offset;
        int best = -1;
        float bestDist = LAMP_TOL_ROWS;
        for (int m = 0; m < np && m < LAMP_MAX_PEAKS; m++) {
            const float d = fabsf(peaks[m].pos - predict);
            if (d >= bestDist) continue;
            if (owner[m] >= 0 &&
                fabsf(lamp.lines[i] - lamp.lines[owner[m]]) > LAMP_MERGE_NM) {
                continue;
            }
            bestDist = d;
            best = m;
        }
        if (best < 0) continue;

        error += bestDist * bestDist;
        if (owner[best] >= 0) continue;   // merged doublet: keep one row
        owner[best] = i;
        if (n < CAL_MAX_POINTS) {
            px[n] = peaks[best].pos;
            nm[n] = lamp.lines[i];
            n++;
        }
    }

    if (errorOut != nullptr) *errorOut = error;
    return n;
}

// Returns the number of (row, nm) pairs written to px/nm (0 = no match).
// Parameters are limited to built-in types on purpose: the Arduino IDE
// generates prototypes for these functions at the top of the .ino, where
// a sketch-local struct (LampPreset) is not visible yet.
static int matchLampLines(const SpectrumPeak *peaks, int np, int lampIndex,
                          float *px, float *nm) {
    const LampPreset &lamp = LAMP_PRESETS[lampIndex];

    int bestRows = 0;
    float bestError = 0.0f, bestScale = 0.0f, bestOffset = 0.0f;

    for (int a = 0; a < lamp.count; a++) {
        for (int b = a + 1; b < lamp.count; b++) {
            const float dnm = lamp.lines[b] - lamp.lines[a];
            if (dnm < 1.0f) continue;
            for (int j = 0; j < np; j++) {
                for (int k = j + 1; k < np; k++) {
                    const float dpx = peaks[k].pos - peaks[j].pos;
                    if (dpx < 1.0f) continue;

                    const float scale = dpx / dnm;   // rows per nm
                    const float offset = peaks[j].pos - scale * lamp.lines[a];

                    float error = 0.0f;
                    const int rows = matchLampHypothesis(peaks, np, lampIndex, scale,
                                                         offset, px, nm, &error);

                    if (rows > bestRows ||
                        (rows == bestRows && error < bestError)) {
                        bestRows = rows;
                        bestError = error;
                        bestScale = scale;
                        bestOffset = offset;
                    }
                }
            }
        }
    }

    if (bestRows < 3 || bestScale <= 0.0f) return 0;

    // Re-run the winning hypothesis so px/nm hold its rows.
    return matchLampHypothesis(peaks, np, lampIndex, bestScale, bestOffset,
                               px, nm, nullptr);
}

// Detect the selected lamp's lines and store them as the runtime
// wavelength calibration. On failure the previous table is untouched.
static bool applyLampCalibration(String &msg) {
    if (!lampPresetAvailable(lampPresetIndex)) {
        msg = "No lamp preset - add lines to LAMP_PRESETS";
        return false;
    }
    const LampPreset &lamp = LAMP_PRESETS[lampPresetIndex];

    if (lastSpectrumMs == 0 || millis() - lastSpectrumMs > 3000) {
        msg = "No fresh spectrum - wait a frame";
        return false;
    }

    SpectrumPeak peaks[12];
    const int np = findSpectrumPeaks(spectrumCombined, SPECTRUM_LEN, peaks, 12);
    if (np < 2) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Only %d peak(s) - raise the light level", np);
        msg = buf;
        return false;
    }

    float px[CAL_MAX_POINTS], nm[CAL_MAX_POINTS];
    const int n = matchLampLines(peaks, np, lampPresetIndex, px, nm);
    if (n < 3) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%s: matched %d row(s), need 3", lamp.name, n);
        msg = buf;
        return false;
    }

    // Rows are stored in increasing nm order. A cluster of neighbouring
    // lines (e.g. only the 640-668 nm neon group) gives a map that would
    // extrapolate wildly across the sensor, so ask for a real spread.
    if (nm[n - 1] - nm[0] < LAMP_MIN_SPAN_NM) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%s: span %.0f nm, need %.0f nm", lamp.name,
                 (double)(nm[n - 1] - nm[0]), (double)LAMP_MIN_SPAN_NM);
        msg = buf;
        return false;
    }

    if (!setWavelengthCalibration(px, nm, n)) {
        msg = "Rejected - check the row order first";
        return false;
    }

    saveWavelengthCalibration();
    Serial.printf("Lamp cal (%s): %d/%d lines, %.1f-%.1f nm\n",
                  lamp.name, n, lamp.count, pixelToNm(0.0f),
                  pixelToNm((float)(SPECTRUM_LEN - 1)));
    for (int i = 0; i < calPointCount; i++) {
        Serial.printf("  px=%.2f -> %.1f nm\n", calPointPx[i], calPointNm[i]);
    }

    char buf[48];
    snprintf(buf, sizeof(buf), "%d pts, %d-%d nm", n,
             (int)pixelToNm(0.0f), (int)pixelToNm((float)(SPECTRUM_LEN - 1)));
    msg = buf;
    return true;
}

static void drawMenu() {
    drawMenuScreen(lampPresetAvailable(lampPresetIndex)
                       ? LAMP_PRESETS[lampPresetIndex].name
                       : "(none)",
                   menuStatus, menuSel, menuPage);
    gfx->flush();
}

static void openMenu() {
    menuOpen = true;
    menuPage = 0;
    menuSel = -1;
    menuStatus[0] = '\0';
    drawMenu();
}

static void closeMenu() {
    menuOpen = false;
    menuPage = 0;
    gfx->fillScreen(BLACK);
    drawAxes();
    drawColorBar();
    drawPredictButton(false);
    drawFuncButton(false);
    drawGraphButton(false);
    gfx->flush();
    lastFrameTime = millis();
}

// GRAPH button: switch the LCD plot between wavelength and pixel row.
// The axes/labels sit outside the graph interior, so clear the whole
// screen and rebuild the frame; the next loop pass draws the curve.
static void toggleGraphMode() {
    graphMode = (graphMode == 0) ? 1 : 0;
    gfx->fillScreen(BLACK);
    drawAxes();
    drawColorBar();
    drawPredictButton(false);
    drawFuncButton(false);
    drawGraphButton(false);
    gfx->flush();
    lastFrameTime = 0;
    Serial.printf("Graph mode: %s\n", graphMode == 0 ? "wavelength" : "pixel");
}

// Queue one NVS write + camera restart after the taps settle. No direct
// register writes here (SCCB loses pads 8/7 to Wire after initTouch).
static void queueCameraSave() {
    camSavePending = true;
    camSaveAt = millis();
}

static void cycleInt(int &v, int lo, int hi) {
    v++;
    if (v > hi) v = lo;
}

static void runMenuAction(int row) {
    // ---- Camera page ----
    if (menuPage == 1) {
        switch (row) {
            case 0:
                camSettings.exposure -= 50;
                break;
            case 1:
                camSettings.exposure += 50;
                break;
            case 2:
                camSettings.gain -= 2;
                break;
            case 3:
                camSettings.gain += 2;
                break;
            case 4:
                cycleInt(camSettings.brightness, -2, 2);
                break;
            case 5:
                cycleInt(camSettings.contrast, -2, 2);
                break;
            case 6:
                cycleInt(camSettings.saturation, 0, 2);
                break;
            default:
                menuPage = 0;
                menuSel = -1;
                menuStatus[0] = '\0';
                drawMenu();
                return;
        }
        queueCameraSave();
        snprintf(menuStatus, sizeof(menuStatus), "exp %d gain %d",
                 camSettings.exposure, camSettings.gain);
        drawMenu();
        return;
    }

    // ---- Calibration page ----
    switch (row) {
        case 0: {
            const bool ok = runAxisCalibration();
            snprintf(menuStatus, sizeof(menuStatus), "Axis: %s a=%+.4f b=%.1f",
                     ok ? "locked" : "failed", specSlope, specIntercept);
            break;
        }
        case 1:
            runDarkFrame();
            snprintf(menuStatus, sizeof(menuStatus), "Dark frame captured");
            break;
        case 2:
            setSpectrumInvert(!spectrumInvert);
            spectrumInvertKnown = true;
            saveAxisCalibration();
            snprintf(menuStatus, sizeof(menuStatus), "Order: %s",
                     spectrumInvert ? "flipped" : "normal");
            break;
        case 3: {
            const int r = autoDetectSpectrumOrder();
            snprintf(menuStatus, sizeof(menuStatus), "%s",
                     r == 1 ? "Order detected from frame"
                            : (r == 0 ? "No red/blue info - keep order"
                                      : "Camera busy"));
            break;
        }
        case 4: {
            const int next = nextLampPreset(lampPresetIndex);
            if (!lampPresetAvailable(next)) {
                snprintf(menuStatus, sizeof(menuStatus),
                         "No lamp preset - add in LAMP_PRESETS");
            } else {
                lampPresetIndex = next;
                snprintf(menuStatus, sizeof(menuStatus), "Lamp: %s",
                         LAMP_PRESETS[lampPresetIndex].name);
            }
            break;
        }
        case 5: {
            String msg;
            applyLampCalibration(msg);
            snprintf(menuStatus, sizeof(menuStatus), "%s", msg.c_str());
            break;
        }
        case 6:
            menuPage = 1;
            menuSel = -1;
            menuStatus[0] = '\0';
            drawMenu();
            return;
        default:
            closeMenu();
            return;
    }
    drawMenu();
}

// BOOT button: short press = predict, long press (>= DARKFRAME_HOLD_MS)
// = dark frame. Acting on release keeps both actions unambiguous.
// While the calibration menu is open the same button navigates it, so the
// menu is usable even if the touch panel stops responding:
//   short = next item, long = run the highlighted item.
void handleBootButton() {
    static bool wasPressed = false;
    static unsigned long pressStart = 0;

    bool pressed = (digitalRead(DARKFRAME_BUTTON_PIN) == LOW);

    if (pressed && !wasPressed) {
        wasPressed = true;
        pressStart = millis();
    } else if (!pressed && wasPressed) {
        wasPressed = false;
        const bool held = (millis() - pressStart >= DARKFRAME_HOLD_MS);

        if (menuOpen) {
            if (held) {
                if (menuSel >= 0) runMenuAction(menuSel);
                else closeMenu();
            } else {
                menuSel = (menuSel + 1) % menuRowCount();
                drawMenu();
            }
            return;
        }

        if (held) runDarkFrame();
        else triggerPrediction();
    }
}

// Optional third button: run axis (tilt/offset) calibration on release.
void handleCalButton() {
#if CAL_BUTTON_PIN >= 0
    static bool wasPressed = false;
    bool pressed = (digitalRead(CAL_BUTTON_PIN) == LOW);
    if (pressed && !wasPressed) {
        wasPressed = true;
    } else if (!pressed && wasPressed) {
        wasPressed = false;
        runAxisCalibration();
    }
#endif
}

// Serial fallback so axis calibration / dark frame / predict can be run
// from the Serial Monitor without any button.
//   c = axis calibration (locks the line), d = dark frame, p = predict,
//   a = auto align (fit + lock), i = flip spectrum row order,
//   m = open/close the on-screen calibration menu (BOOT then navigates),
//   w = wavelength calibration report (points + detected peaks),
//   r = clear/uncalibrate the wavelength table,
//   g = switch the LCD graph between wavelength and pixel row
static void printCalibrationReport() {
    Serial.printf("Wavelength calibration: %s, %d points\n",
                  wavelengthCalibrationActive() ? "custom" : "default",
                  calPointCount);
    for (int i = 0; i < calPointCount; i++) {
        Serial.printf("  %d: px=%.2f -> %.1f nm\n",
                      i, calPointPx[i], calPointNm[i]);
    }
    SpectrumPeak peaks[12];
    int n = findSpectrumPeaks(spectrumCombined, SPECTRUM_LEN, peaks, 12);
    Serial.printf("Detected peaks (%d):\n", n);
    for (int i = 0; i < n; i++) {
        Serial.printf("  %.2f px -> %.1f nm  I=%.1f prom=%.1f\n",
                      peaks[i].pos, pixelToNm(peaks[i].pos),
                      peaks[i].value, peaks[i].prominence);
    }
    Serial.printf("Axis: %.1f-%.1f nm\n", pixelToNm(0.0f),
                  pixelToNm((float)(SPECTRUM_LEN - 1)));
}

void handleSerialCommands() {
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c == 'c' || c == 'C') {
            runAxisCalibration();
        } else if (c == 'd' || c == 'D') {
            runDarkFrame();
        } else if (c == 'p' || c == 'P') {
            triggerPrediction();
        } else if (c == 'a' || c == 'A') {
            autoAlignAxis();
        } else if (c == 'i' || c == 'I') {
            setSpectrumInvert(!spectrumInvert);
            spectrumInvertKnown = true;
            saveAxisCalibration();
            Serial.printf("Spectrum order flipped: %s\n",
                          spectrumInvert ? "red at top" : "blue at top");
        } else if (c == 'm' || c == 'M') {
            if (menuOpen) closeMenu();
            else openMenu();
        } else if (c == 'w' || c == 'W') {
            printCalibrationReport();
        } else if (c == 'r' || c == 'R') {
            uncalibrateWavelength();
        } else if (c == 'g' || c == 'G') {
            toggleGraphMode();
        }
    }
}

void handleTouchButton() {
    static unsigned long lastPoll = 0;
    static bool wasDown = false;

    if (!touchAvailable) return;

    unsigned long now = millis();
    if (now - lastPoll < TOUCH_POLL_MS) return;
    lastPoll = now;

    uint16_t x = 0, y = 0;
    bool down = readTouch(x, y);

    if (down && !wasDown) {
        wasDown = true;
        if (menuOpen) {
            const int row = menuRowAt(x, y, menuRowCount());
            if (row >= 0) {
                runMenuAction(row);   // redraws the menu (or closes it)
            }
        } else if (pointInPredictButton(x, y)) {
            drawPredictButton(true);
            gfx->flush();
            triggerPrediction();
        } else if (pointInFuncButton(x, y)) {
            drawFuncButton(true);
            gfx->flush();
            openMenu();
        } else if (pointInGraphButton(x, y)) {
            drawGraphButton(true);
            gfx->flush();
            toggleGraphMode();
        }
        return;
    }

    if (!down && wasDown) {
        wasDown = false;
        if (menuOpen) {
            drawMenu();
        } else {
            drawFuncButton(false);
            drawPredictButton(false);
            drawGraphButton(false);
            gfx->flush();
        }
    }
}

// Re-init the camera so initCamera() can write the new settings while the
// SCCB still owns pads 8/7, then hand the pads back to touch/TCA. On
// failure the values are already in NVS, so a plain reboot also works.
static bool restartCameraWithSettings() {
    esp_camera_deinit();
    if (!initCamera()) {
        Serial.println("Camera re-init failed -> restarting");
        ESP.restart();
        return false;
    }
    initTouch();
    resetTemporalBuffer();
    lastFrameTime = 0;
    Serial.printf("Camera settings applied (exp=%d gain=%d)\n",
                  camSettings.exposure, camSettings.gain);
    return true;
}

// ============================================================
// LOOP
// ============================================================
void loop() {
    // Always handle web clients (non-blocking)
    server.handleClient();
    dnsServer.processNextRequest();

    // Accept and immediately close HTTPS attempts so the serial log can
    // show that the browser was trying https:// instead of http://.
    {
        WiFiClient probe = httpsProbe.available();
        if (probe) {
            Serial.printf("[443] TLS attempt from %s - use http:// not https://\n",
                          probe.remoteIP().toString().c_str());
            probe.stop();
        }
    }

    // Heartbeat: confirms the firmware is alive and whether a client is
    // actually associated with the AP (stations stays 0 if the phone/PC
    // never joined "ITIM-project").
    static unsigned long lastHeartbeat = 0;
    if (millis() - lastHeartbeat >= 5000) {
        lastHeartbeat = millis();
        Serial.printf("[hb] up=%lus stations=%d heap=%u\n",
                      millis() / 1000,
                      WiFi.softAPgetStationNum(),
                      (unsigned)ESP.getFreeHeap());
    }

    handleBootButton();
    handleCalButton();
    handleTouchButton();
    handleSerialCommands();

    static int frameCount = 0;
    static unsigned long fpsTimer = 0;
    static float fps = 0;

    unsigned long now = millis();

    // Persist a manual axis trim once the user stops clicking.
    if (axisSavePending && now - axisSaveAt > 1500) {
        saveAxisCalibration();
        axisSavePending = false;
        Serial.printf("Axis trim saved: a=%.4f b=%.1f\n", specSlope, specIntercept);
    }

    // Same deferred write for camera-menu taps; then queue the restart
    // (already past the 250 ms HTTP flush delay, so it runs this pass).
    if (camSavePending && now - camSaveAt > 1500) {
        saveCameraSettings();
        camSavePending = false;
        camApplyPending = true;
        camApplyAt = now - 300;
        Serial.printf("Camera settings saved: exp=%d gain=%d\n",
                      camSettings.exposure, camSettings.gain);
    }

    // Apply queued camera changes by restarting the camera. The delay
    // lets the /cam/set HTTP response flush before the frame stops.
    if (camApplyPending && now - camApplyAt > 250) {
        camApplyPending = false;
        restartCameraWithSettings();
    }

    // Spectrum update at a fixed interval
    if (now - lastFrameTime < FRAME_INTERVAL_MS) {
        return;
    }
    lastFrameTime = now;

    // Capture frame
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        Serial.println("Frame capture failed");
        return;
    }

    // Follow the (possibly tilted) spectrum band before sampling it.
    updateSpectrumAxis(fb);

#if SPECTRUM_AUTO_ORIENT
    // First usable frame: work out which end of the sensor is blue.
    // Retry on later frames if this one is too dark or monochromatic.
    if (!spectrumInvertKnown) {
        int vote = detectOrientationWithFit(fb);
        if (vote >= 0) {
            setSpectrumInvert(vote != 0);
            spectrumInvertKnown = true;
            saveAxisCalibration();
            Serial.printf("Spectrum order auto: %s\n",
                          spectrumInvert ? "flipped (red at top)" : "normal (blue at top)");
        }
    }
#endif

    extractSpectrum(fb, spectrumRawR, spectrumRawG, spectrumRawB);
    esp_camera_fb_return(fb);

    // Noise reduction pipeline - RGB channels stay separate throughout,
    // and nothing here is clamped to 255.
    applyDarkFrameSubtraction(spectrumRawR, spectrumRawG, spectrumRawB);
    applyTemporalAverage(spectrumRawR, spectrumRawG, spectrumRawB,
                          spectrumSmoothR, spectrumSmoothG, spectrumSmoothB);

    // Static (not stack) scratch buffers: three float[480] arrays are
    // ~5.7 KB, enough to overflow the default 8 KB loop task stack.
    static float tmpR[SPECTRUM_LEN], tmpG[SPECTRUM_LEN], tmpB[SPECTRUM_LEN];
    applyMovingAverage(spectrumSmoothR, tmpR, SPECTRUM_LEN, SMOOTH_WINDOW);
    applyMovingAverage(spectrumSmoothG, tmpG, SPECTRUM_LEN, SMOOTH_WINDOW);
    applyMovingAverage(spectrumSmoothB, tmpB, SPECTRUM_LEN, SMOOTH_WINDOW);
    memcpy(spectrumSmoothR, tmpR, sizeof(tmpR));
    memcpy(spectrumSmoothG, tmpG, sizeof(tmpG));
    memcpy(spectrumSmoothB, tmpB, sizeof(tmpB));

    // Combine to a single value ONLY for graphing / recording (real R/G/B
    // data stays intact in spectrumSmoothR/G/B for future analysis).
    combineForDisplay(spectrumSmoothR, spectrumSmoothG, spectrumSmoothB, spectrumCombined);

    // Find real (unclamped) max + its position
    float maxVal = 0;
    int peakIdx = 0;
    for (int i = 0; i < SPECTRUM_LEN; i++) {
        if (spectrumCombined[i] > maxVal) { maxVal = spectrumCombined[i]; peakIdx = i; }
    }

    // Update web shared data
    webPeakPos = peakIdx;
    webMaxVal = maxVal;
    webFPS = fps;
    lastSpectrumMs = millis();

    // Update LCD. The calibration menu owns the screen while it is open,
    // so the spectrum keeps being measured without overwriting the menu.
    if (!menuOpen) {
        drawSpectrum(spectrumCombined);
        drawColorBar();

        // Calculate FPS
        frameCount++;
        if (now - fpsTimer >= 1000) {
            fps = frameCount * 1000.0f / (now - fpsTimer);
            frameCount = 0;
            fpsTimer = now;
        }

        drawInfo(spectrumCombined, maxVal, fps);
        drawPredictButton(false);
        drawFuncButton(false);
        if (popupUntil != 0 && millis() < popupUntil) {
            drawPredictionPopup(popupValue, popupOk);
        }
        gfx->flush();
    } else {
        frameCount = 0;
        fpsTimer = now;
    }
}
