#!/usr/bin/env python3
"""Backwards-compatible entry point - always trains PLSR.

All options live in train_model.py; use that script directly to compare
PLSR with linear (ridge/OLS) regression:

    python train_model.py --csv dataset.csv --model both
"""

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))

from train_model import main  # noqa: E402

if __name__ == "__main__":
    main(default_model="plsr")
