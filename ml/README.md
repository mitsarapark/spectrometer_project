# ML pipeline (PLSR / linear regression)

Workflow for turning spectrometer measurements into an on-device
concentration prediction.

```
ESP32 (record samples)  ->  dataset.csv  ->  train_model.py  ->  model_weights.h  ->  reflash
```

## 1. Collect data on the device

1. Put the reference sample in the spectrometer and wait ~2 s for the
   graph to settle (temporal averaging needs a few frames).
2. Open `http://192.168.4.1`, enter the known concentration and press
   **Record sample**. One CSV row is appended to device filesystem (LittleFS/FFat).
3. Repeat for every sample. Use several concentrations, ideally
   including repeats, so the model can separate signal from noise.
4. Press **Download CSV** to save `dataset.csv` to your PC.

The concentration label is any number **>= 0** in your own unit — `100`,
`120`, `0.5` are all equally valid. The device rejects negative or
non-numeric values with HTTP 400. Keep one unit for the whole dataset
(do not mix `120 mg/L` with `0.12 g/L`) and pass the same unit to the
trainer via `--unit`.

CSV layout (written by `spectrometer/dataset.h`):

```
405.0,406.2,...,700.0,concentration
  12.3, 11.9,...,  4.2, 0.250
  ...
```

* header = wavelength of each column (from the active calibration)
* data rows = combined intensity (R/G/B average by default)
* last column = known concentration

## 2. Train on the PC

```bash
cd ml
python -m pip install -r requirements.txt

# train PLSR and linear regression, keep the better one
python train_model.py --csv dataset.csv --model both --unit "mg/L"

# only one family
python train_model.py --csv dataset.csv --model plsr
python train_model.py --csv dataset.csv --model linear

# no cross-validation leakage-safe augmentation
python train_model.py --csv dataset.csv --model plsr --no-augment
```

`train_plsr.py` still works (thin wrapper that always picks `--model plsr`).

What the script does:

1. loads the CSV and validates it (finite values, `concentration >= 0`),
2. optionally augments the data (see below; `--no-augment` to disable),
3. standardises the spectra,
4. cross-validates candidates with `GroupKFold`, so all synthetic copies
   of one real sample stay in the same fold (no leakage):
   * **PLSR** — searches `n_components = 1..--max-components`,
   * **linear** — plain OLS and/or ridge, searching `--linear-alphas`,
5. fits the winner and collapses standardisation + model into a single
   coefficient vector (`y = B0 + sum(B[i] * x[i])`),
6. verifies the exported dot product reproduces scikit-learn output,
7. writes `../spectrometer/model_weights.h` for the best model
   (with `--model both` the runner-up goes to `model_weights_<kind>.h`).

Both models end up in the same on-device form, so `inference.h` and the
firmware never change — only `MODEL_B[]` / `MODEL_B0`.

## 3. Augmentation (before training)

Every real spectrum is copied `--augment-copies` times with small,
physically plausible perturbations (the label is left unchanged):

| perturbation | flag | default | models |
|---|---|---|---|
| Gaussian noise | `--noise` | `0.01` | shot / sensor noise |
| baseline offset | `--baseline` | `1.0` | stray light, dark drift |
| intensity scaling | `--scale` | `0.03` | lamp/exposure drift ±3 % |
| spectral shift | `--shift` | `2.0` | tilt / mechanical drift, ±2 bins |

`--shift` moves the spectrum along the wavelength axis with sub-pixel
linear interpolation and edge replication, matching a small drift of the
image on the sensor.

Augmentation does **not** create chemical information. The CV score is
still computed on grouped real samples, so it stays honest.

## 4. Options worth knowing

| flag | meaning |
|---|---|
| `--model plsr\|linear\|both` | model family to train (default `both`) |
| `--unit "mg/L"` | unit string shown on the LCD / web page |
| `--max-components 15` | upper bound for the PLS component search |
| `--linear-alphas 0,0.1,1,10,100` | ridge alpha candidates; `0` = plain OLS |
| `--augment-copies 5` | synthetic variants per real sample |
| `--shift 2.0` | max spectral shift in bins (`0` disables) |
| `--seed 42` | RNG seed for augmentation and folds |
| `--out <path>` | header path (default `../spectrometer/model_weights.h`) |

## 5. Flash and predict

Copy/replace `spectrometer/model_weights.h`, rebuild, upload.

* `MODEL_READY 1` makes the PREDICT button active,
* tap **PREDICT** on the LCD (or short-press BOOT) to run a prediction,
* the result also appears on the web page.

## Important consistency rules

The model is only valid under the **same measurement conditions** it was
trained on. If any of these change, collect a new dataset and retrain:

* `MANUAL_EXPOSURE` / `MANUAL_GAIN`
* `COL_AVG_RANGE`, `TEMPORAL_FRAMES`, `SMOOTH_WINDOW`
* `COMBINE_MODE` (Rec.709 / Rec.601 / average) and `COMBINE_GAIN_*`
* the wavelength calibration (NVS `cal` or `CAL_*`) - this changes the axis
* `CSV_POINTS` - must equal `MODEL_INPUT_DIM`

## Dataset size guidance

| samples | expectation |
|---|---|
| < 10 | only a sanity check, model will not generalise |
| 20-50 | usable for a narrow concentration range |
| 100+ | reasonable for real measurements |

Both models are linear: PLSR handles collinear spectra and few samples,
ridge/OLS needs more samples than wavelengths to be stable. If the
response is strongly non-linear, the firmware interface is still a single
`predictConcentration()` call, so it can be swapped later.
