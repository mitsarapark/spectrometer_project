# AGENTS.md

คู่มือสำหรับ AI agent / ผู้พัฒนาที่กลับมาทำงานต่อในโปรเจกต์นี้
**อ่านไฟล์นี้ก่อนแก้โค้ดทุกครั้ง** — เนื้อหาด้านล่างคือสถานะจริงของโค้ด ณ commit ล่าสุด

อัปเดตล่าสุด: 2026-11-17

---

## 1. เป้าหมายโปรเจกต์

เครื่อง spectrometer แบบพกพาบนบอร์ด **Waveshare ESP32-S3-Touch-LCD-3.5B**
ใช้กล้อง onboard อ่านสเปกตรัมที่ผ่าน grating (กระจายแนวตั้ง) แล้ว:

1. dark frame capture
2. อ่านสเปกตรัมจาก **แนวกลางของแถบแสง** (auto tilt/offset detection)
3. วาดกราฟ intensity vs wavelength (nm) บน LCD
4. WiFi AP + เว็บดูภาพกล้อง/กราฟ พร้อมเส้น/แถบแสดงแนวที่วัด
5. เก็บ dataset CSV ลง flash ผ่านเว็บ → เทรน PLSR บน PC
6. รันโมเดลบน ESP32 ทำนายความเข้มข้นเมื่อกดปุ่ม
7. captive portal + mDNS ให้เข้าเว็บง่าย

---

## 2. สถานะปัจจุบัน (สรุปสั้น)

**ทำงานได้แล้ว**
- กล้อง RGB565 VGA + LCD + กราฟ + color bar + info
- WiFi AP `ITIM-project` / `http://192.168.4.1` (port 80, ไม่ต้องใส่ port)
- captive portal (เด้งหน้าเว็บเองหลังต่อ WiFi) + mDNS `http://spectrometer.local`
- dark frame (BOOT ค้าง), temporal/moving average, equal-weight `(R+G+B)/3` combine
- 2-point wavelength calibration (ค่า default 380–700 nm)
- auto center-line: fit `x(y)=a*y+b` ตามแถบหลัก, **lock + NVS** (ไม่มี auto-track), เส้นเหลืองฝังในภาพ `/capture` จากเฟรมเดียวกัน
- row order runtime: auto-detect ปลายน้ำเงิน (red/blue centroid) + `/spectrum/flip` + `/spectrum/orient` + serial `i`, เก็บ NVS (`inv`)
- wavelength calibration runtime: N-point (สูงสุด 8) px→nm ผ่านเว็บ (หา peak อัตโนมัติ/กรอกเอง) + NVS (`cal`), fallback เป็น 2-point `CAL_*`
- **เมนู calibrate บนจอ** (ปุ่ม MENU ข้าง PREDICT): axis calibrate / dark frame / flip+auto row order / เลือกหลอด reference (แตะซ้ำ) / calibrate wavelength จาก preset / back — ใช้ได้แม้เปิดเว็บไม่ได้; BOOT สั้น = เลื่อน, ค้าง = รัน, serial `m` เปิดเมนู
- axis calibration (`/calibrate`, ปุ่มที่สามถ้าต่อ, serial `c`)
- dataset CSV ลง LittleFS **หรือ** FFat (เลือกตาม partition อัตโนมัติ) + ดาวน์โหลด/ล้าง
- **กราฟที่สอง (pixel vs intensity 0-255)**: ปุ่ม **GRAPH** บนจอ (top-right) / serial `g` สลับกับกราฟ wavelength; เว็บมี canvas ที่สอง + `/pixels` (JSON 480 จุด)
- **แกน x ของกราฟ wavelength คงที่ 380–700 nm**: กราฟ plot ตาม `pixelToNm()` (ไม่ใช่ row index) ทำให้ peak/marker อยู่ตรงตำแหน่ง nm จริงแม้ calibration จะเรียงกลับด้าน; ป้ายแกนไม่สลับตามการ flip row order
- **ปรับกล้อง**: หน้าเว็บ Camera controls + หน้า **CAMERA** ในเมนูบนจอ (exposure/gain/brightness/contrast/saturation/sharpness/denoise/mirror/flip) เก็บ NVS namespace `cam`
- **บันทึกต่อ pixel**: `/pixels.csv` (pixel, nm, R, G, B, intensity ครบ 480 แถว)
- **ดาวน์โหลด spectrum อย่างเดียว**: `/spectrum.csv` (`wavelength_nm,intensity`, ไม่มี concentration; `?points=N`) + ปุ่มบนเว็บ
- **ซ่อนเส้น axis / ดาวน์โหลดภาพกล้อง**: `/capture?overlay=0` + `/capture?download=1` พร้อม toggle/ปุ่มบนเว็บ
- **ดาวน์โหลดค่ากล้อง**: `/cam?download=1` (JSON: exposure/gain/brightness/contrast/saturation/sharpness/denoise/mirror/flip)
- **บันทึก calibration**: `/calibration.csv` (pixel peak ↔ nm, mirror ลง flash ทุกครั้งที่ save) + `/cal/peaks.csv` (peak ที่ตรวจได้) + ตาราง saved points บนเว็บ
- **เลือก row จากภาพกล้อง (เว็บ)**: เลื่อนเมาส์บนภาพ → เส้นเหลืองตาม row + ป้าย row/nm; คลิก = เพิ่มจุดที่ row นั้นตรง ๆ (ไม่ snap ไปจุดสว่างสุด) พร้อม ruler row 0–479 ข้างภาพ
- **ลบ peak ทีละตัว**: ปุ่ม `×` ในตาราง Find peaks (checkbox ยังใช้แค่เลือก/ไม่เลือกตอน Apply)
- **Reset/uncalibrate**: ปุ่ม **Reset / uncalibrate** + `/cal/uncalibrate` + serial `r` → ล้างจุด calibration กลับเป็น uncalibrated (fallback 380–700)
- PLSR / linear (ridge-OLS) training pipeline (`ml/`) + on-device dot-product inference
- ปุ่ม PREDICT บนจอ (ถ้า touch ใช้ได้) + BOOT สำรอง

**ยังค้าง / ต้องทำต่อ**
- **Touch**: เดิมไม่เจอ (`0x3B: not found`) เพราะ Bus เดิม 21/22 ผิด — แก้เป็น **8/7 + Waveshare BSP** (`bsp_touch_init`) แล้ว รอทดสอบบนเครื่อง
- **ปุ่มกายภาพ**: ผู้ใช้บอก BOOT ใช้ไม่ได้ และมีปุ่มอื่นทำ dark/predict อยู่ — ยังไม่ทราบ GPIO
  (`DARKFRAME_BUTTON_PIN = 0`, `CAL_BUTTON_PIN = -1` ต้องแก้เมื่อรู้ GPIO)
- **Wavelength calibration จริง** (405/546 nm จากหลอด fluorescent) ยังไม่ได้วัด
- **โมเดลจริง** ยังเป็น placeholder (`MODEL_READY 0`)
- Fe analysis / multi-peak analysis

---

## 3. โครงสร้างไฟล์

```
spectrometer/                 <-- sketch หลัก (ชื่อโฟลเดอร์ต้องตรงกับ .ino)
  spectrometer.ino            setup/loop, camera, WiFi/WebServer/HTML, ปุ่ม, pipeline
  spectrum_processing.h       axis detection, extraction, dark frame, averaging,
                              combine, calibration (pixelToNm), peak finder
                              (findSpectrumPeaks/Ex), wavelengthToRGB
  display.h                   วาดกราฟ/แกน/color bar/ข้อมูล/ปุ่ม MENU+PREDICT/
                              หน้าจอเมนู calibrate/ป็อปอัปผล
  dataset.h                   CSV ลง LittleFS หรือ FFat + นับ sample + clear
  inference.h                 PLS dot product บนเครื่อง
  model_weights.h             โมเดลจาก ml/ (placeholder => MODEL_READY 0)
  touch.h                     อ่าน touch AXS15231B @ 0x3B ผ่าน BSP (bus 8/7, fallback ไป BOOT)
ml/                           เทรน linear model บน PC
  train_model.py              CSV -> augment -> CV (PLSR / ridge-OLS) -> export header
  train_plsr.py               wrapper เดิม = train_model.py --model plsr
  augment.py                  noise / baseline / gain drift / spectral shift
  README.md                   วิธีเก็บข้อมูล + เทรน + flash
test/                         โค้ดทดสอบ display/camera (reference เท่านั้น)
PROJECT_STATUS.md             สถานะ + ค่าคอนฟิก + roadmap
problem.md                    บันทึกปัญหาที่ยังเปิดอยู่ + ข้อมูลที่ต้องเก็บ (P1-P5)
README.md                     ภาพรวม + build/flash
```

โฟลเดอร์ `final/` ถูกลบแล้ว (ประวัติอยู่ใน git)

---

## 4. Hardware / Board settings

- Board: **ESP32S3 Dev Module**
- PSRAM: **OPI PSRAM** (จำเป็น)
- Partition: **Huge APP (3MB No OTA/1MB SPIFFS)** หรือ **16M Flash (3MB APP/9.9MB FATFS)**
  (โค้ดเลือก LittleFS/FFat เอง; ผู้ใช้ใช้ FATFS อยู่)
- USB CDC On Boot: **Enabled**
- Libraries: `esp32-camera` (มากับ core), `Arduino_GFX`, `TCA9554`

### Pin map (ห้ามเดา)

```
LCD QSPI : CS=12, CLK=5, D0=1, D1=2, D2=3, D3=4, BL=6
Camera   : XCLK=38, SIOD=8, SIOC=7, D7..D0=21,39,40,42,46,48,47,45,
           VSYNC=17, HREF=18, PCLK=41, PWDN=-1, RESET=-1
I2C      : SDA=8, SCL=7 (TCA9554 @0x20, touch @0x3B — แชร์กับ camera SCCB)
BOOT     : GPIO0 (INPUT_PULLUP, active LOW)
```

> หมายเหตุ: touch/TCA9554 อยู่บน **8/7** ไม่ใช่ 21/22 (GPIO21 เป็น camera D7)
> `initTouch()` ต้อง `Wire.end()/Wire.begin(8,7)` ใหม่หลัง `esp_camera_init()`
> เพราะกล้องยึด pad เดียวกันไปแล้ว

---

## 5. Data flow

```
esp_camera_fb_get() [RGB565 VGA 640x480]
  -> updateSpectrumAxis(fb)   no-op เมื่อ locked / AXIS_AUTO_DETECT=0 (แนวไม่ขยับเอง)
  -> detectSpectrumOrientation() ครั้งแรก/ตอน calibrate (หา blue end)
  -> extractSpectrum(fb)      อ่านตามแนว x(y) ± COL_AVG_RANGE -> R/G/B ต่อ row + flip ตาม spectrumInvert
  -> applyDarkFrameSubtraction()
  -> applyTemporalAverage()   4 เฟรม
  -> applyMovingAverage()     window 7
  -> combineForDisplay()      average (R+G+B)/3
  -> pixelToNm()              N-point piecewise map (fallback 2-point) สำหรับแกน/CSV/peak
  -> LCD: drawSpectrum/drawColorBar/drawInfo/drawPredictButton/drawFuncButton/drawGraphButton -> gfx->flush()
     (GRAPH สลับแกน x ระหว่าง nm และ pixel row; ข้ามการวาดทั้งหมดเมื่อเมนูเปิด — pipeline ยังวัดต่อ)
  -> Web: /data (JSON 160 จุด + nm + axis + order + model) + /pixels (JSON 480 px)
          + /capture (JPEG) + /cam (ค่ากล้อง)
  -> /record?conc=.. -> dataset.h -> /dataset.csv
  -> /pixels.csv (pixel,nm,R,G,B,intensity), /calibration.csv, /cal/peaks.csv
  -> predictConcentration(): dot product บน spectrumCombined
```

กฎสำคัญ:
- **ห้าม clamp ข้อมูลจริง** ที่ 255; clamp เฉพาะตอนแปลงเป็นพิกัด pixel
- RGB แยก channel ตลอด; combine เฉพาะกราฟ/CSV/โมเดล
- combine ค่าเริ่มต้นคือ equal-weight `(R+G+B)/3` — **ห้ามใช้ Rec.709 เป็นค่า spectral power** (blue เหลือ 7.2%)
- index 0 ของสเปกตรัมต้องเป็นปลายน้ำเงินเสมอ; ถ้าเปลี่ยน combine/gain/order ต้องเก็บ dataset ใหม่
- `CSV_POINTS` ต้องเท่ากับ `MODEL_INPUT_DIM` (มี `#error` กันไว้)
- การ resample ต้องใช้ grid เดียวกันทั้ง `dataset.h` และ `inference.h`
  (`i * (SPECTRUM_LEN - 1) / (N - 1)`)

---

## 6. ค่าคอนฟิกหลัก (`spectrometer/spectrometer.ino`)

| Macro | ค่า | ความหมาย |
|---|---|---|
| `CENTER_COL` | 320 | fallback เมื่อยัง detect แนวไม่ได้ |
| `COL_AVG_RANGE` | 10 | เฉลี่ย ±10 คอลัมน์รอบแนว |
| `SPECTRUM_LEN` | 480 | = FRAME_HEIGHT |
| `SPECTRUM_INVERT` | 0 | ค่าเริ่มต้นตอนบูต (runtime auto/flip ได้) |
| `SPECTRUM_AUTO_ORIENT` | 1 | 1 = auto-detect ปลายน้ำเงินจากเฟรมแรก |
| `TEMPORAL_FRAMES` | 4 | จำนวนเฟรมเฉลี่ย |
| `SMOOTH_WINDOW` | 7 | moving average |
| `FRAME_INTERVAL_MS` | 300 | คาบอัปเดต |
| `COMBINE_MODE` | `COMBINE_AVERAGE` | equal-weight `(R+G+B)/3`; Rec.709/601 เป็น legacy |
| `COMBINE_GAIN_R/G/B` | 1.0 (ปิด) | trim ราย channel หลังวัด white reference |
| `WEB_SPECTRUM_POINTS` | 160 | จำนวนจุดกราฟเว็บ (bin average) |
| `CAL_PIXEL_1/2` | 0 / 479 | fallback 2-point (เต็มคอลัมน์) |
| `CAL_NM_1/2` | 380 / 700 | fallback 2-point (visible) |
| `CAL_MAX_POINTS` | 8 | จำนวนจุดสูงสุดของ runtime calibration (NVS `cal`) |
| `SPEC_NM_MIN/MAX` | 380 / 700 | ช่วง default ของ fallback และแกนเริ่มต้น (ไม่ clamp `pixelToNm()` แล้ว) |
| `MANUAL_EXPOSURE` | 300 | tune กับแสงจริง |
| `MANUAL_GAIN` | 0 | tune กับแสงจริง |
| `DISPLAY_MAX_INTENSITY` | 300 | สเกลจอ (ไม่ clamp ข้อมูล) |
| `PIXEL_GRAPH_MAX` | 255 | สเกลแกน Y ของกราฟ pixel (display-only; `display.h`) |
| `DARKFRAME_BUTTON_PIN` | 0 | ปุ่ม action (สั้น=predict, ค้าง=dark) |
| `DARKFRAME_HOLD_MS` | 1500 | เวลากดค้าง |
| `CAL_BUTTON_PIN` | -1 | ปุ่มที่สาม (axis calibrate) — ยังไม่ต่อ |
| `TOUCH_ENABLE` | 1 | เปิด/ปิด touch |
| `TOUCH_I2C_ADDR` | 0x3B | AXS15231B touch |
| `TOUCH_POLL_MS` | 60 | คาบ poll touch |
| `LAMP_TOL_ROWS` | 4.0 | tolerance (row) ตอนจับคู่เส้นหลอด reference ในเมนู |
| `LAMP_MERGE_NM` | 3.5 | เส้นที่ห่าง ≤ ค่านี้ใช้ peak เดียวกันได้ (577/579) |
| `LAMP_MIN_SPAN_NM` | 50 | span nm ต่ำสุดของจุดที่จับคู่ได้ก่อนยอมรับ calibration |

Axis detection (`spectrum_processing.h`):

`fitSpectrumAxisProjection()` ทำ per-row background removal + normalize 0–255 เฉพาะ row ที่มีแถบ
(row ที่ mx < `AXIS_PEAK_FRACTION`×frame peak หรือ span < `AXIS_MIN_BRIGHT`/2 จะถูก zero)
เพื่อให้ปลายน้ำเงินที่จางกว่าออกเสียงเท่าปลายแดงตอน stack row; ถ้าล้มเหลวจึง fallback ไป walk fit

| Macro | ค่า | ความหมาย |
|---|---|---|
| `AXIS_AUTO_DETECT` | **0** | 0 = เส้นขยับเฉพาะตอนสั่ง calibrate (ตั้งใน `spectrometer.ino`) |
| `AXIS_ROW_STEP` | 4 | sample ทุก 4 แถว |
| `AXIS_MIN_ROWS` | 40 | จำนวนจุดขั้นต่ำที่เชื่อถือ |
| `AXIS_MAX_SLOPE` | 0.30 | |a| สูงสุด (px/row) |
| `AXIS_EMA_ALPHA` | 0.25 | ความลื่นระหว่างเฟรม (โหมด auto เท่านั้น) |
| `AXIS_MIN_BRIGHT` | 12 | กัน noise ในเฟรมมืด |
| `AXIS_PRED_WIN` | 24 | หน้าต่างค้นหา ±px รอบตำแหน่งที่ทำนาย |
| `AXIS_SELECT_FRACTION` | 0.80 | เลือก peak ที่ใกล้ prediction ถ้าความสว่าง ≥ 80% ของ peak ในหน้าต่าง |
| `AXIS_PEAK_FRACTION` | 0.15 | row peak ต้อง ≥ 15% ของ frame peak |
| `AXIS_INLIER_PX` | 3.0 | เกณฑ์ outlier ของ robust fit |

**Axis calibration**: `/calibrate`, ปุ่มที่สาม หรือ serial `c` → fit 20 เฟรม → median `a`,`b` → **lock + บันทึก NVS**
(`Preferences` namespace `axis`) ค่าจึงคงอยู่ข้าม reboot และไม่มี auto-tracking มาเขียนทับ
`/axis/auto` หรือ serial `a` = fit เฟรมเดียวแล้ว lock (one-shot, ไม่รันเอง)
ถ้ายังไม่ตรงแนว ใช้แถบ **Axis trim** บนหน้าเว็บ (`/axis/nudge`, `/axis/set`, `/axis/reset`, `/axis/save`) ขยับ tilt/offset เองได้

**Row order**: `detectSpectrumOrientation()` เทียบ centroid ของแสงแดงกับน้ำเงิน (ลบ dark offset)
ถ้าแดงอยู่ row น้อยกว่าน้ำเงินจะ flip; ต้องมีทั้งสองปลายจึงตัดสินได้ (monochromatic → คงค่าเดิม)
ผลถูกเก็บ NVS key `inv` พร้อม axis; `/spectrum/flip` และ serial `i` ใช้สลับเองได้

**Wavelength calibration**: ถ้ามีจุด calibrate ≥2 จุดใน NVS (`cal`) `pixelToNm()` จะใช้ piecewise-linear
ผ่านจุดที่วัด (ไม่ใช่ 2-point เดิม) ทำให้ dispersion ที่ไม่เป็นเชิงเส้นตรงขึ้น; ถ้าไม่มีจะ fallback ไป `CAL_*`
- หน้าเว็บมี 2 ทาง: **Auto match** (ต้องมี preset หลอดใน `LAMP_PRESETS` → matcher ตัวเดียวกับเมนูบนจอ → preview + residual, ยังไม่บันทึก)
  และ **Find peaks** แล้วคลิก peak บนกราฟ / กด ←→ เลือก แล้วพิมพ์ nm ของเส้นนั้นลงช่องในแถว (ไม่มี preset ก็ใช้ทางนี้ได้)
- แผง **Wavelength calibration (manual)** อยู่เหนือกราฟ; ทุก peak มีเลขกำกับบนกราฟและในตาราง (index เดียวกัน)
- `/cal/peaks?thr=&prom=&minsep=&max=` รับค่า sensitivity จาก UI (fraction ของ max และระยะห่างเป็น row)
- `/cal/peaks` หา peak จาก `spectrumCombined` (sub-pixel, prominence, แยกกันอย่างน้อยตาม `minsep` row)
- `/cal/match?lamp=N` ใช้ `findSpectrumPeaksEx()` + `matchLampLines()` แล้วคืน `points`,`matched/of`,
  `residualRows`,`spanNm`,`rowsPerNm`,`missing`,`weak`+`note` (เตือนเมื่อจับได้ <60% ของเส้น, span สั้น,
  หรือ dispersion ห่างจากตารางที่เก็บไว้เกิน 2 เท่า) — **ไม่บันทึก** จนกว่าจะกด Apply (`/cal/set`)
- `/cal/set?points=<px>:<nm>,...` บันทึก 2-8 จุด (sort ตาม px; ค่า nm ไม่จำกัดช่วง 380-700 และไม่ต้องเรียงขึ้น; แถวซ้ำถูกตัดทิ้ง)
- `/cal/reset` ล้างกลับไปใช้ 2-point fallback
- `/spectrum/flip` / serial `i` จะ **mirror ตาราง cal** ตามลำดับ row และบันทึกทั้ง axis+cal พร้อมกัน
- ลำดับ row ไม่ต้องเป็นน้ำเงิน→แดงก่อน calibrate แล้ว (แต่กราฟ/สีจะอ่านง่ายกว่าถ้าเรียงถูก)

**On-screen calibration menu** (`MENU` button ใน `display.h`, โลจิกใน `spectrometer.ino`):
ใช้เมื่อเปิดเว็บไม่ได้ — เมนูมี 7 แถว: Axis calibrate / Dark frame / Flip row order / Auto row order /
Lamp preset / Calibrate wavelength / Back. `menuOpen=true` แล้ว loop จะ **ไม่วาดกราฟ** (ยังวัดต่อ)
- `Lamp preset` แตะซ้ำเพื่อวน preset ที่บรรจุในโค้ด (`LAMP_PRESETS` ใน `spectrometer.ino`)
  — เพิ่มหลอดด้วย `LAMP_ENTRY("Neon", LAMP_NEON_NM)` ซึ่งนับจำนวนเส้นให้เอง (C array ไม่มี `.size()`)
  ถ้าตารางไม่มีรายการที่ใช้ได้ (เส้น ≥2) เมนูจะขึ้น "(none)" / "No lamp preset"
- `Calibrate wavelength` = `matchLampLines()` จับคู่เส้นหลอดกับ peak ที่ตรวจได้ โดยลองทุก
  (คู่เส้น × คู่ peak) เป็นสมการ affine row = scale*nm + offset แล้วเลือกสมการที่อธิบายเส้นได้มากสุด
  (RANSAC) — **ไม่ใช้ `pixelToNm()` เดิม** จึง calibrate ได้แม้ mapping ยังเพี้ยน
  - tolerance เป็น row (`LAMP_TOL_ROWS` 4) ไม่ใช่ nm → สมการที่บีบสเปกตรัมจนแคบจับ noise ไม่ได้
  - เส้นที่ห่างกัน ≤ `LAMP_MERGE_NM` (577/579) ใช้ peak เดียวกันได้ แต่บันทึกเป็น row เดียว
  - ต้องได้ ≥3 row และ span ≥ `LAMP_MIN_SPAN_NM` (50 nm) ไม่งั้นปฏิเสธและคงตารางเดิม
  - สำเร็จ → `setWavelengthCalibration()` + `saveWavelengthCalibration()` (NVS `cal` ชุดเดียวกับเว็บ)
- BOOT: สั้น = เลื่อนไฮไลต์, ค้าง = รันแถวที่ไฮไลต์ (เมนูจึงใช้ได้แม้ touch เสีย); serial `m` เปิด/ปิดเมนู

---

## 7. Web UI / Endpoints

| Path | งาน |
|---|---|
| `/` | หน้าเว็บ (กราฟ + ภาพกล้อง + overlay + Axis trim + Dataset panel) |
| `/data` | JSON: `peak`, `peakNm`, `max`, `scale`, `nmStart/End`, `nmMin/Max`, `specLen`, `calCount`, `calActive`, `calPoints`, `axisA/B/On`, `invert`, `orientKnown`, `combine`, `col`, `colRange`, `modelReady`, `hasPred`, `pred`, `modelUnit`, `samples`, `fps`, `spectrum[160]` |
| `/capture` | JPEG snapshot; `?overlay=0` (หรือ `?hideaxis=1`) ซ่อนเส้น center/ขอบที่ตรวจได้; `?download=1` บังคับดาวน์โหลดเป็น `camera.jpg` |
| `/record?conc=<value>` | บันทึกแถว CSV (ปฏิเสธถ้าสเปกตรัมเก่า > 3 s หรือ `conc` ไม่ใช่ตัวเลข/ติดลบ) |
| `/dataset.csv` | ดาวน์โหลด CSV |
| `/dataset/clear` | ล้าง dataset |
| `/calibrate` | เก็บ 20 เฟรม → median `a`,`b` แล้ว **lock** แนว (คืน `ok`,`locked`) |
| `/axis` | `{"a":..,"b":..,"detected":..,"locked":..}` |
| `/axis/auto` | fit เฟรมเดียวแล้ว lock + บันทึก NVS (one-shot) |
| `/axis/nudge?da=<a>&db=<b>` | ขยับแนวเองทีละนิด (tilt a / offset b px) → lock + บันทึก NVS (หน่วง 1.5 s) |
| `/axis/set?a=<a>&b=<b>` | ตั้งค่า `a`,`b` แบบ absolute → lock + บันทึก NVS |
| `/axis/reset` | กลับเป็นเส้นตรงกลาง (`a=0`, `b=CENTER_COL`) แล้ว lock |
| `/axis/save` | บันทึก NVS ทันที (flush ค่าที่ค้างอยู่) |
| `/spectrum/flip` | สลับลำดับ row (blue↔red) + lock + NVS |
| `/spectrum/orient` | auto-detect ปลายน้ำเงินจากเฟรมปัจจุบัน + lock + NVS |
| `/cal` | `{"count","active","nmStart","nmEnd","points":[[px,nm],...]}` |
| `/cal/peaks` | peak ที่ตรวจได้: `px`, `nm` (ตาม cal ปัจจุบัน), `val`, `prom`; รับ `thr`,`prom`,`minsep`,`max` (clamp ฝั่ง firmware) และ echo ค่าที่ใช้จริงกลับมา |
| `/cal/lamps` | รายการ preset หลอด: `{"lamps":[{"name","lines":[nm,...]},...]}` (มาจาก `LAMP_PRESETS`; ว่างได้ = `lamps:[]`; หลอดที่มีเส้น <2 ถูกข้าม) |
| `/cal/match?lamp=N` | ข้อเสนอ calibration จากหลอด preset (ไม่บันทึก): `points`, `matched/of`, `residualRows`, `spanNm`, `rowsPerNm`, `missing`, `weak`+`note`; ถ้าไม่มี preset → 400 |
| `/cal/set?points=<px>:<nm>,...` | บันทึก 2-8 จุด (sort ตาม px; nm ไม่จำกัด 380-700 และไม่ต้องเรียงขึ้น; แถวซ้ำถูกตัด) |
| `/cal/reset` | ล้าง calibration กลับไปใช้ `CAL_*` |
| `/cal/uncalibrate` | ล้างจุด calibration + ลบ `/calibration.csv` (สถานะ uncalibrated; fallback 380–700) |
| `/cal/profiles` | รายการ named wavelength profiles (สูงสุด 6 ชุด ใน NVS `calp`): `{"active","activeName","profiles":[{"id","name","count"}]}` |
| `/cal/profile/save?name=<text>&id=N` | บันทึกตารางปัจจุบันเป็น profile (ไม่ใส่ `id` = ช่องว่างแรก; ชื่อว่าง = ชื่อเดิม/สำรอง `Profile N`); ชุดที่ active จะ sync อัตโนมัติทุกครั้งที่ calibration ถูกบันทึก |
| `/cal/profile/load?id=N` | โหลด profile มาใช้ (mirror จุดให้ตรงลำดับ row ปัจจุบันถ้าเซฟมาตอน order ตรงข้าม) |
| `/cal/profile/delete?id=N` | ลบ profile (ถ้าเป็นชุด active จะแค่ detach — ตารางปัจจุบันยังอยู่แบบ unsaved) |
| `/calibration.csv` | ดาวน์โหลดตาราง calibration ที่บันทึกไว้ (`pixel,wavelength_nm`; mirror ลง flash เป็น `/calibration.csv`) |
| `/cal/peaks.csv` | ดาวน์โหลด peak ที่ตรวจได้ (`pixel,wavelength_nm,intensity,prominence`; รับ `thr`,`prom`,`minsep`,`max`) |
| `/pixels` | JSON ความเข้มรวมราย pixel ครบ `SPECTRUM_LEN` (480) + `peakPx`,`peakNm`,`scale` (255) สำหรับกราฟ pixel |
| `/pixels.csv` | ดาวน์โหลด snapshot ราย pixel (`pixel,wavelength_nm,r,g,b,intensity`) |
| `/spectrum.csv` | ดาวน์โหลด spectrum อย่างเดียว (`wavelength_nm,intensity`, ไม่มี concentration); `?points=N` เลือกจำนวนแถว (ค่าเริ่มต้น 480) |
| `/cam` | JSON ค่าตั้งกล้องปัจจุบัน (`exposure`,`gain`,`brightness`,`contrast`,`saturation`,`sharpness`,`denoise`,`hmirror`,`vflip`); `?download=1` ดาวน์โหลดเป็น `camera_settings.json` |
| `/cam/set?exposure=&gain=&...` | ปรับค่ากล้อง (เก็บค่าดิบ ไม่ clamp ใน UI/NVS; clamp เฉพาะตอน apply ลงเซนเซอร์), apply + เก็บ NVS `cam` |
| `/cam/reset` | กลับค่า default (`MANUAL_EXPOSURE`/`MANUAL_GAIN`, sat 0, sharp -2) |
| `/ping` | `pong` (ทดสอบเร็ว) |

อื่น ๆ: captive portal redirect ทุก path ที่ไม่รู้จัก, `[443]` probe log เมื่อ browser ใช้ HTTPS

---

## 8. ปุ่ม / input

| อินพุต | ผล |
|---|---|
| BOOT สั้น (<1.5 s) | predict (ถ้าเมนูเปิด = เลื่อนไปรายการถัดไป) |
| BOOT ค้าง (>=1.5 s) | dark frame (ถ้าเมนูเปิด = รันรายการที่ไฮไลต์) |
| `CAL_BUTTON_PIN` (ถ้าตั้ง) | axis calibration (lock แนว) |
| Touch ปุ่ม PREDICT บนจอ | predict (ถ้า touch เจอ) |
| Touch ปุ่ม MENU บนจอ | เปิดเมนู calibrate (แตะแถวเพื่อรัน) |
| Touch ปุ่ม GRAPH บนจอ (มุมขวาบน) | สลับกราฟ wavelength (nm) ↔ pixel row |
| Touch แถว **Camera settings** ในเมนู | เปิดหน้า CAMERA: Exposure ±50, Gain ±2, Brightness/Contrast/Saturation (แตะวนค่า) แล้ว Back |
| เว็บ: hover/click ภาพกล้อง | เส้นเหลืองตาม row ใต้เมาส์; คลิก = เพิ่มจุด calibration ที่ row นั้นตรง ๆ (ไม่ snap จุดสว่างสุด) + ruler row 0–479 |
| เว็บ: ปุ่ม `×` ในตาราง peak | ลบ peak ที่ Find peaks ตรวจได้ทีละตัว |
| เว็บ: **Reset / uncalibrate** | ล้างจุด calibration กลับเป็น uncalibrated |
| เว็บ: **Show detected axis** | ซ่อน/แสดงเส้น center + ขอบบนภาพกล้อง (`/capture?overlay=`) |
| เว็บ: **Download image** | ดาวน์โหลดภาพ JPEG จากกล้อง (ตามสถานะ overlay) |
| เว็บ: **Download settings** | ดาวน์โหลดค่ากล้อง (`/cam?download=1`) |
| เว็บ: **Download spectrum CSV** | ดาวน์โหลด `wavelength_nm,intensity` ไม่มี concentration (`/spectrum.csv`) |
| Serial `c` | axis calibration (lock แนว) |
| Serial `a` | auto align ครั้งเดียว (fit + lock + NVS) |
| Serial `d` | dark frame |
| Serial `p` | predict |
| Serial `i` | flip ลำดับ row (blue↔red) + NVS |
| Serial `m` | เปิด/ปิดเมนู calibrate บนจอ (แล้วใช้ BOOT เลื่อน/รัน) |
| Serial `g` | สลับกราฟ LCD ระหว่าง wavelength (nm) และ pixel row |
| Serial `w` | พิมพ์ calibration points + peak ที่ตรวจได้ |
| Serial `r` | ล้าง/uncalibrate ตาราง wavelength calibration |

**ต้องแก้เมื่อรู้ GPIO**: `DARKFRAME_BUTTON_PIN`, `CAL_BUTTON_PIN`

---

## 9. ML workflow

1. วัด sample ที่รู้ความเข้มข้น → เว็บกรอกค่า → **Record sample**
2. ทำหลายความเข้มข้น (แนะนำ ≥20 samples)
3. **Download CSV**
4. ```bash
   cd ml
   python -m pip install -r requirements.txt
   python train_model.py --csv dataset.csv --model both --unit "<หน่วย>"
   ```
   `--model plsr|linear|both` — `both` เทรนทั้งคู่แล้วเลือก cv-RMSE ต่ำสุดเป็น `model_weights.h`
   (อีกตัวได้ `model_weights_plsr.h` / `model_weights_linear.h`); `train_plsr.py` ยังใช้ได้ (wrapper ของ `--model plsr`)
5. Augmentation (เปิดไว้ ไม่ต้องสั่ง): noise, baseline offset, gain scale และ **spectral shift**
   (`--noise`, `--baseline`, `--scale`, `--shift`; ปิดด้วย `--no-augment`)
   CV ใช้ `GroupKFold` เพื่อไม่ให้สำเนา augmentation ของ sample เดียวกันรั่วข้าม fold
6. คัดลอก `ml/model_weights.h` (ค่า default path คือ `spectrometer/model_weights.h`) ทับ แล้ว flash ใหม่
7. `MODEL_READY` จะเป็น 1 → PREDICT ใช้งานได้

ข้อบังคับ: เปลี่ยน exposure/gain/calibration/COMBINE_MODE/COMBINE_GAIN/CSV_POINTS → **เก็บ dataset ใหม่และเทรนใหม่**
ค่า `conc` ที่กรอกเป็นเลขอะไรก็ได้ที่ **≥ 0** ในหน่วยของผู้ใช้ (100, 120, 0.5) — ห้ามปนหน่วยในชุดเดียว

---

## 10. การ build / flash

เครื่อง develop ปกติ**ไม่มี** `arduino-cli` หรือ `pio` (ตรวจก่อนใช้)

1. เปิด `spectrometer/spectrometer.ino` ใน Arduino IDE
2. Board: ESP32S3 Dev Module / OPI PSRAM / partition ตามข้อ 4 / USB CDC On Boot = Enabled
3. Verify / Upload
4. ต่อ WiFi `ITIM-project` (`itimsarapark`) → หน้าเว็บเด้งเอง หรือ `http://192.168.4.1`
5. กด BOOT ค้างเพื่อ dark frame (ปิดช่องรับแสง)

---

## 11. Debug quick reference

Log ที่ควรเห็นตอนบูต:
```
WiFi AP started: ITIM-project
IP address: 192.168.4.1
Captive portal DNS started
mDNS: http://spectrometer.local
Web server started on port 80
Open: http://192.168.4.1/   (no port needed, HTTP/80)
FAT partition 'ffat' at 0x...... , xxxx KB
Dataset ready: N samples in /dataset.csv
Touch 0x3B: found
Axis loaded from NVS: a=... b=... (locked)
Spectrum order loaded from NVS: normal (blue at top)
Spectrum combine: average, row order: normal
Wavelength calibration loaded: 3 points, 380.0-700.0 nm
Setup complete. Starting capture...
Serial commands: c=axis calibrate (locks), d=dark frame, p=predict, a=auto align, i=flip spectrum order
[hb] up=..s stations=.. heap=..
```

อาการ → ตรวจ:
| อาการ | ตรวจ |
|---|---|
| เปิดเว็บไม่ได้ | `[ap] client connected` มีไหม, `GET /` มีไหม, `[443]` ขึ้นไหม (browser ใช้ https) |
| บอร์ดรีบูต | `Stack canary` / panic → array ใหญ่บน stack (กฎใน §12) |
| เส้นเหลืองไม่ทับแถบ | `/axis` (`detected`,`locked`), กด **Calibrate axis** / **Auto align** ใหม่, ดู `AXIS_PEAK_FRACTION` / `AXIS_PRED_WIN` |
| dataset ไม่ขึ้น | log partition backend (LittleFS/FFat) |
| ค่า intensity ต่ำ | ตรวจ `a`,`b` ว่าตรงแนว, tune exposure |
| ปลายน้ำเงินต่ำผิดปกติ/อยู่ผิดข้าง | `/data` (`invert`,`orientKnown`,`combine`), กด **Auto detect order** หรือ **Flip spectrum**; หลอดไฟต้องมีทั้งปลายแดงและน้ำเงิน |
| สเปกตรัมกลับด้าน (แดงซ้าย) | `/spectrum/flip` หรือ serial `i`; ค่าเก็บใน NVS |
| peak nm ไม่ตรงกับหลอด reference | หน้า **Wavelength calibration** → ถ้าหลอดอยู่ใน preset ให้กด **Auto match** (ดู `matched/of`, `RMS`, ป้าย "Weak match"); ถ้าไม่ใช่ ใช้ Find peaks → คลิก peak บนกราฟ (หรือ ←/→) → เลือกเส้น; ตรวจ `/data` (`calCount`,`nmStart/End`); serial `w` พิมพ์ peak ทั้งหมด |
| เปิดเว็บไม่ได้แต่ต้อง calibrate | กด **MENU** บนจอ (หรือ serial `m`) แล้วเลือกรายการ — BOOT สั้นเลื่อน, ค้างรัน; ดู `menuStatus` บนจอและ log `Lamp cal (...)` |

เครื่องมือทดสอบ offline (ไม่ต้องมี ESP32): compile `spectrum_processing.h` ด้วย g++ + stub
แล้วสร้างเฟรมสังเคราะห์เรียก `fitSpectrumAxis()` / `detectSpectrumOrientation()` — ใช้ตรวจ regression ของ algorithm ได้

---

## 12. Known issues / gotchas

- **Touch**: แก้เป็น bus **8/7 + BSP** แล้ว (เดิม 21/22 ผิด) — ถ้ายังไม่ขึ้นให้ดู log `Touch 0x3B:` ตอนบูต และ fallback ไป BOOT
- **ปุ่มจริงยังไม่ผูก**: BOOT อาจเสีย, ต้องตั้ง `DARKFRAME_BUTTON_PIN`/`CAL_BUTTON_PIN` ให้ตรง
- **Camera settings**: เก็บค่าดิบใน NVS namespace `cam` โดยไม่มีลิมิต (เว็บ/เมนูจอพิมพ์เกินช่วงได้) — clamp เกิดเฉพาะใน `applyCameraSettings()` ตอนลงเซนเซอร์ (gain 0–64, brightness/contrast/sharpness −3..3, denoise 0–8, saturation **0..4 ตอน apply** เพราะค่าลบทำให้ ISP ผสม R/G/B แม้ NVS จะเก็บลบได้) และ log ค่า raw→applied ไว้ใน Serial; ค่าที่เห็นบนเว็บจึงอาจไม่เท่าค่าจริงในเซนเซอร์ถ้าเกินช่วง — เปลี่ยน exposure/gain/brightness แล้วต้องประเมิน/เก็บ dataset ใหม่ถ้าจะเทรนโมเดล
- **Camera apply = restart**: หลัง `initTouch()` ขา 8/7 เป็นของ Arduino Wire (I2C0) ส่วน SCCB อยู่ I2C1 → เขียน register กล้องตรง ๆ จะ timeout ~1 วิ/setter และเว็บค้าง (loop task เดียวกัน) ดังนั้น `/cam/set`, `/cam/reset` และเมนู CAMERA แค่บันทึก NVS + ตั้ง `camApplyPending`; `loop()` เรียก `restartCameraWithSettings()` (deinit→`initCamera()`→`initTouch()`) ให้ apply มีผล (preview กระตุก ~1 วิ, `applyCameraSettings()` ใช้ได้เฉพาะตอน SCCB ถือ bus คือใน `initCamera`)
- **Wavelength profiles**: ตารางหลายชุดอยู่ใน NVS `calp` (6 ช่อง ตั้งชื่อได้) ส่วน `cal` ยังเป็น mirror ของชุด active เท่านั้น — `saveWavelengthCalibration()` จะ sync ช่อง active ให้ทุกครั้งที่บันทึก (ทุกทาง: เว็บ/เมนูหลอด/flip) และ detach เป็น `pid=-1` เมื่อ reset/uncalibrate โดย **ไม่ลบ profile ที่เก็บไว้**; แต่ละช่องจำ `inv` ตอนเซฟ โหลดข้ามการ flip จะ mirror จุดให้เอง (อย่าไป flip ข้อมูลใน NVS ทุกช่องซ้ำ)
- **GRAPH button**: ปุ่มอยู่แถบบน (มุมขวา) ไม่ทับ MENU/PREDICT; ถ้า touch ไม่ทำงานใช้ serial `g`
- **Graph x-axis**: กราฟ wavelength plot ตาม `pixelToNm()` บนแกนคงที่ 380–700 nm; ถ้า calibration เรียงกลับด้าน (row มาก = nm น้อย) เส้นจะถูกวาดจากขวาไปซ้ายแต่ตำแหน่ง peak/marker ยังตรงกับ nm ในตาราง
- **Camera row pick (เว็บ)**: y ของภาพ 640x480 = row 0–479 ตรงกับ index ของ spectrum; คลิกเพิ่ม row ตรง ๆ (ไม่ snap) ถ้าคลิกใกล้ peak ที่มีอยู่ ≤1.6 row จะเลือก peak นั้นแทน
- **Reset/uncalibrate**: `/cal/uncalibrate` ล้างจุดที่วัดได้และลบ `/calibration.csv` แต่ยังใช้ fallback 380–700 (ไม่ใช่ raw pixel); ดูค่า row ดิบได้จากกราฟ pixel
- **Stack**: ห้าม array ใหญ่ (~2 KB+) บน stack ของ loop task; ใช้ `static` (เคย crash canary)
- **Arduino auto-prototype**: IDE สร้าง prototype ของทุกฟังก์ชันใน `.ino` ไว้บนไฟล์ (ก่อนตัวแปร global)
  → ถ้า signature ใช้ `struct`/`class` ที่ประกาศกลางไฟล์จะได้ `'X' does not name a type`
  แม้ประกาศก่อนฟังก์ชันแล้วก็ตาม. ทางแก้: ประกาศ type ไว้บนสุดก่อนทุกฟังก์ชัน **และ/หรือ** เลี่ยงใช้ type นั้นใน
  signature (ส่ง index/pointer แทน) — เคสนี้คือ `matchLampLines(..., int lampIndex, ...)`
- ค่า fallback ของ wavelength ยังเป็น 380–700 แบบ uncalibrated; ใช้หน้า **Wavelength calibration** วัดเส้นจริง (เช่น 405/546 nm) แล้วบันทึก — ไม่ต้อง reflash
- Calibration points ถูก sort ตาม pixel อัตโนมัติ; ค่า nm ไม่จำกัด 380–700 และไม่ต้องเรียงขึ้น (ใช้ UV/IR ได้); แถวซ้ำถูกตัดทิ้ง
- ไม่ต้องเรียงลำดับ row (blue→red) ก่อน calibrate แล้ว แต่กราฟ/สีจะอ่านง่ายกว่าถ้าเรียงถูก
- Auto row order ต้องมีทั้งปลายแดง/น้ำเงิน; แหล่ง monochromatic จะคงค่าเดิม (`orientKnown=false`)
- เมนูบนจอ (preset หลอด) ต้องมีเส้นของหลอดนั้น ≥3 เส้นและ span ≥50 nm; ถ้าไม่ผ่านจะขึ้นข้อความและคงตารางเดิม
  ถ้า `LAMP_PRESETS` ไม่มีหลอดที่ใช้ได้ calibrate ได้ 2 ทาง: หน้าเว็บ (Find peaks → คลิก peak → พิมพ์ nm → Apply)
  หรือ `/cal/set`; เพิ่มหลอดด้วย `LAMP_ENTRY("Neon", LAMP_NEON_NM)` ในตารางนั้น (นับเส้นให้เอง)
- `/cal/match` เป็นข้อเสนอ (advisory) เท่านั้น: matcher ยอมรับ hypothesis ที่ "บีบ" สเปกตรัมได้ เพราะ tolerance
  เป็น row → เคสหลอดผิด (เช่นเอา Neon ไปจับเส้น Hg) อาจได้ 3 จุดที่ residual ต่ำ; ดู `weak`+`note`
  (matched <60%, span สั้น, หรือ dispersion ต่างจากตารางเดิมเกิน 2 เท่า) และตรวจ marker บนกราฟก่อน Apply
- peak finder มี 2 ระดับ: `findSpectrumPeaks()` (ค่า default เดิม 6%/2%/5 row — ใช้โดยเมนูบนจอ) และ
  `findSpectrumPeaksEx()` ที่รับ threshold/prominence/minSep จากเว็บ (preset: Weak lines/Normal/Sensitive/Very sensitive)
- คลิกบนกราฟ = snap ไป peak ที่ตรวจได้ภายใน ±12 row; ถ้าไม่มี peak ใกล้จะ snap ไป local max ของกราฟ 160 bin
  (ความละเอียด ~3 row) แล้วเพิ่มเป็นจุดที่กำหนดเส้นเองได้ — จุดที่เพิ่มแบบนี้ `prom=0`
- เปิดเมนูต้องมี touch หรือ serial `m`; ถ้า BOOT เสียและ touch ไม่เจอ จะสั่ง calibrate ได้ทางเว็บ/serial เท่านั้น
- ช่อง B ของกล้องอาจตอบสนองต่ำกว่า G จริง; ถ้าปลายน้ำเงินยังอ่อนเทียบ white reference ให้วัดแล้วตั้ง `COMBINE_GAIN_B` (แล้วเทรนใหม่)
- saturation ถูกตั้งเป็น 0 เพื่อไม่ให้ ISP ผสม R/G/B; อย่าลดติดลบอีก
- `/capture` แย่ง frame กับ loop (ยอมรับได้)
- `MANUAL_EXPOSURE` / `MANUAL_GAIN` ยังไม่ tune
- ยังไม่ init PMU (AXP2101) — บาง revision อาจต้องทำก่อนใช้กล้อง
- หน้าเว็บ `https://` ใช้ไม่ได้ (มีแต่ HTTP 80) — ถ้า browser บังคับ https จะเห็น `[443]` ใน log
- `test/` เป็น reference เก่า ห้ามใช้ build หลัก

---

## 13. กติกาการทำงาน

- **ทุกครั้งที่แก้ไฟล์ ให้ commit ทันที** หลังตรวจแล้ว การ commit แต่ละครั้งให้ใส่สิ่งที่ทำลงไปไม่ใช่ชื่อมั่ว
- ก่อน commit: `git status`, `git diff`, เช็กไม่มี secret
- commit message สั้น ตรงงาน prefix: `feat:`, `fix:`, `refactor:`, `docs:`, `chore:`
- **ห้าม push ขึ้น remote เอง** เว้นแต่ผู้ใช้สั่ง
- ไม่ใส่ comment ที่ไม่จำเป็น; โค้ดมี comment เฉพาะส่วนสำคัญ
- ไม่แน่ใจ hardware/tuning → ถามผู้ใช้ก่อนเดา

---

## 14. Checklist ก่อนส่งงาน

1. `SPECTRUM_LEN` / buffer / index bounds ตรงกัน (480)
2. ไม่มี identifier เก่า (`CENTER_ROW`, `ROW_AVG_RANGE`, `AXIS_COL_STEP`)
3. แก้ HTML/JS → `handleData()` ส่ง field ครบตามที่ JS ใช้
4. แก้ `model_weights.h` → `MODEL_INPUT_DIM` == `CSV_POINTS` == จำนวนคอลัมน์ CSV
5. อัปเดต `PROJECT_STATUS.md` และ (ถ้ามีปัญหาใหม่) `problem.md`
6. Compile ผ่าน syntax check ด้วย stub (ถ้าทำได้) + JS `node --check`

---

## 15. ประวัติสำคัญ (commit map)

| Commit | สิ่งที่ทำ |
|---|---|
| `49853b1` | snapshot ก่อน refactor |
| `d31acaa` | ย้าย `files (4)/` → `spectrometer/` |
| `edbe048` | อ่านคอลัมน์กลาง + overlay แนวตั้ง + 300 ms |
| `71fb27a` | AGENTS/PROJECT_STATUS/README |
| `cc7365d` | ลบ `final/` |
| `a9de3f2` | Rec.709, 2-point calibration, dataset, inference |
| `616af03` | docs ML |
| `e95a534` | จำกัดขนาด dataset |
| `1f3b7ba` | map 380–700 nm + clamp |
| `a26213b` | diagnostics `/ping`, AP event, TLS probe |
| `b3be4d2` | FFat + captive portal + mDNS |
| `3604d8b` | เริ่ม web server ก่อน splash |
| `af1a461` | ย้าย buffer ใหญ่ off-stack (แก้ canary) |
| `b81443c` | auto axis (tilt/offset) + calibrate |
| `a526655` | serial commands c/d/p |
| `9687e08` | แก้ scope bug ของ axis fit |
| `3d13bab` | เปลี่ยนเป็น track แถบหลัก (กันแสงหักเหข้าง ๆ) |
| `68ccbcd` | lock แนวเมื่อ calibrate + ย้าย touch ไป I2C 8/7 ด้วย BSP driver |
| `177c733` | vendor Waveshare AXS15231B touch driver ใน sketch folder |
| `b6cdeeb` | calibrate แบบ manual เท่านั้น + NVS, fit half-max midpoint, เส้นเหลืองฝังใน /capture |
| `0ab187e` | equal-weight combine, runtime row order (auto/flip/NVS), max-channel axis brightness, saturation 0 |
| `1bd1f8c` | runtime N-point wavelength calibration (peak finder, web panel, NVS `cal`) |
| `cd02134` | เมนู calibrate บนจอ (ปุ่ม MENU + preset หลอด reference + matcher แบบ affine RANSAC, BOOT/serial `m` navigate) |
| `1861044` | fix Arduino auto-prototype: ย้าย `LampPreset`/`LAMP_PRESETS` ขึ้นบนสุด และส่ง `lampIndex` แทน reference |
| `7b50255` | fix projection axis fit: เติม pass คำนวณ brightness/globalPeak กลับมา + per-row normalize (row ที่ไม่มีแถบเป็น 0) |
| `650f10b` | เลือก peak ง่ายขึ้น: `/cal/lamps` + `/cal/match` (auto match จาก preset + residual/weak), คลิก/←→ บนกราฟ + overlay marker, `findSpectrumPeaksEx()` + sensitivity 4 ระดับ |
| `e68ef8e` | `/record` ปฏิเสธ conc ติดลบ/ไม่ใช่ตัวเลข (ค่า ≥0 อะไรก็ได้), `ml/train_model.py` เทรน PLSR หรือ linear (ridge/OLS) + `--model both`, augmentation เพิ่ม spectral shift + GroupKFold กัน leakage |
| `1e82725` | แผง Wavelength calibration (manual) ย้ายขึ้นเหนือกราฟ, peak มีเลข badge บนกราฟตรงกับตาราง, พิมพ์ nm ราย peak ได้เมื่อไม่มี preset, `LAMP_PRESETS` ว่าง (placeholder) + guard `/cal/lamps`,`/cal/match`, เมนู, แก้ JS พัง `ctx.(` |
| `a0bf394` | กราฟ pixel vs intensity (ปุ่ม GRAPH/serial `g`, canvas ที่สองบนเว็บ), ปรับกล้องเว็บ + หน้า CAMERA บนจอ (NVS `cam`), `/pixels` + `/pixels.csv`, `/calibration.csv` + `/cal/peaks.csv` + ตาราง saved points |
| `c116981` | เลือก row จากภาพกล้อง (hover/click ตามเมาส์ ไม่ snap) + ruler row 0–479, ลบ peak ทีละตัว, reset/uncalibrate (`/cal/uncalibrate`, serial `r`) |
| `396d0d5` | ปลดข้อจำกัด calibration 380–700/เรียง nm ขึ้น (sort ตาม px, ตัดแถวซ้ำ, `pixelToNm` ไม่ clamp), จุดที่เลือกใหม่ต่อท้ายตาราง |
| `d33a743` | `/spectrum.csv` (ไม่มี concentration), toggle ซ่อน detected axis (`/capture?overlay=0`), ดาวน์โหลดภาพกล้อง (`/capture?download=1`) และค่ากล้อง (`/cam?download=1`) |
| `5ec1fde` | กราฟ wavelength ใช้แกน x คงที่ 380–700 nm (ไม่สลับตามการ flip) ทั้ง LCD/เว็บ |
| `5accc4e` | กราฟ wavelength plot ตาม `pixelToNm()` บนแกน 380–700 (peak/marker ตรง nm จริงแม้ calibration เรียงกลับด้าน); แกนสีคงที่; click/hover ใช้ inverse mapping |
