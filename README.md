# Usage

### Synopsis

```bash
lrpt_encoder [OPTIONS]
```

### Channel inputs (exactly three required)

Each flag supplies one image for a specific APID:

* `--ch1 FILE` → APID 64
* `--ch2 FILE` → APID 65
* `--ch3 FILE` → APID 66
* `--ch4 FILE` → APID 67
* `--ch5 FILE` → APID 68
* `--ch6 FILE` → APID 69

### Other options

* `-q, --quality N` — JPEG quality `20..100` (default **90**)
* `-o, --output FILE` — Output path (default **output.cadu**; in `--mode=tx` → **output.bin**)
* `--mode cadu|tx` — default **cadu**

  * `cadu` (default): emit plain CCSDS CADUs (no PRBS/NRZ-M)
  * `tx`: apply CCSDS PRBS per frame, then NRZ-M to produce a modulator-ready bitstream
* `-v, --verbose` — Verbose logging

### Requirements

* Provide **exactly three** channel images (8-bit grayscale PNG).
* All three images must be the **same size**: **width = 1568 px**, **height multiple of 8**.

---

## Examples

### Generate plain CADUs

```bash
lrpt_encoder --ch1 ch1.png --ch3 ch3.png --ch5 ch5.png -q 90 -o meteor_m2x.cadu --mode cadu
```

### Generate a TX-ready stream (PRBS + NRZ-M)

```bash
lrpt_encoder --ch2 ch2.png --ch4 ch4.png --ch6 ch6.png -q 85 -o tx_stream.bin --mode tx
```

**Notes**

* `--mode cadu` outputs raw 1024-byte CADUs (AOS framing + RS tail).
* `--mode tx` outputs a modulator-ready bitstream (per-frame PRBS, then NRZ-M over the full frame).
