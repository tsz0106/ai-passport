<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Living QR Passport Protocol (`v0.1.0`)

This directory defines the minimal, fork-interoperable state specification and
SVG renderer for the **Living QR Experiment**.

## Files

- `passport.schema.json`: JSON Schema (Draft 2020-12) for the specimen state.
- `specimen.json`: Live specimen state updated by GitHub Actions or local CLI runs.
- `feed_qr.py`: Dependency-free Python 3 feeder, LT-Code (`K=8`) Fountain Code
  encoder/decoder, and SVG renderer.
- `living-qr.svg`: Rendered 21x21 matrix embedded in the branch README.

## Fork Interoperability Contract

Every fork and downstream tool MUST obey three rules:

1. **Keep `genesisSeed` immutable** once bound to a fork or hardware MAC.
2. **Preserve unknown keys inside `extensions` verbatim** on every read/write cycle,
   so fork-specific attributes survive round-trips across different implementations.
3. **Use the compact LT-Code (`K=8`) wire frame** (`[mask, seq_lo, xor_payload...]`)
   so optical extraction works between README SVGs, handheld Passport displays,
   and mobile cameras without network connectivity.

## Local Usage

```bash
# Re-render the SVG from the current specimen without changing state
python3 passport/feed_qr.py --render-only

# Feed a nutrient event locally
python3 passport/feed_qr.py --event commit --commit-msg "tune wave rhythm"
python3 passport/feed_qr.py --event hotfix --hour-utc 2
python3 passport/feed_qr.py --event pr_merge --actor "contributor"
```
