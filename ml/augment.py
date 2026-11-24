"""Simple spectrum data augmentation for linear-model training.

Only physically plausible perturbations are applied:
  * additive Gaussian noise (sensor / shot noise)
  * a constant baseline offset (stray light, dark drift)
  * a small multiplicative gain change (lamp intensity drift)
  * a small shift along the wavelength axis (camera tilt / mechanic drift)

These do NOT create new chemical information - they only make the model
less sensitive to measurement noise. Real samples are still required.
"""

import numpy as np


def _shift_rows(X, offsets):
    """Shift every spectrum by a (fractional) number of bins.

    Positive offset moves the spectrum towards higher indices. Samples are
    linearly interpolated, and the edges replicate the border value so the
    shape is kept without introducing zeros.
    """
    n, k = X.shape
    idx = np.arange(k, dtype=float)
    out = np.empty_like(X)
    for i in range(n):
        d = offsets[i]
        if d == 0.0:
            out[i] = X[i]
            continue
        out[i] = np.interp(idx + d, idx, X[i],
                           left=X[i, 0], right=X[i, -1])
    return out


def augment_dataset(X, y, copies=5, noise=0.01, baseline=1.0, scale=0.03,
                    shift=2.0, seed=42, return_groups=False):
    """
    Parameters
    ----------
    X : (n_samples, n_features) intensity matrix
    y : (n_samples,) concentration vector
    copies : how many synthetic variants per real sample
    noise : Gaussian sigma relative to each row's max intensity
    baseline : max absolute offset added to a whole spectrum
    scale : relative multiplicative gain variation (+/- fraction)
    shift : max shift along the wavelength axis, in bins (0 disables)
    seed : RNG seed for reproducibility
    return_groups : also return the origin index of every row, so the
        training script can keep the copies of one sample in the same
        cross-validation fold

    Returns
    -------
    X_aug, y_aug (and optionally groups), originals first.
    """
    rng = np.random.default_rng(seed)
    X = np.asarray(X, dtype=float)
    y = np.asarray(y, dtype=float)

    X_out = [X]
    y_out = [y]

    row_max = np.maximum(X.max(axis=1, keepdims=True), 1.0)

    for _ in range(copies):
        n = rng.normal(0.0, noise, X.shape) * row_max
        b = rng.uniform(-baseline, baseline, (X.shape[0], 1))
        s = 1.0 + rng.uniform(-scale, scale, (X.shape[0], 1))
        d = rng.uniform(-shift, shift, X.shape[0]) if shift > 0 else None

        variant = X * s + n + b
        if d is not None:
            variant = _shift_rows(variant, d)
        X_out.append(variant)
        y_out.append(y.copy())

    X_aug = np.vstack(X_out)
    y_aug = np.concatenate(y_out)

    if return_groups:
        groups = np.tile(np.arange(len(y)), copies + 1)
        return X_aug, y_aug, groups
    return X_aug, y_aug
