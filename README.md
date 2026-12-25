<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Living QR Passport (`feature/qr-pet-passport`)

![Living QR Specimen](passport/living-qr.svg)

> An open-source hardware + repository experiment: can a static 2D QR code be
> nourished with everyday developer activity, room acoustics, and ambient 2.4 GHz
> RF traffic until it wakes up into a continuous optical Fountain Code stream?

## What This Branch Does

This fork branch pairs two linked pieces on top of the ESP32-C3 AI Passport
hardware baseline:

1. **Repository Living QR (`passport/` + GitHub Actions)**
   - Forking binds a deterministic `genesisSeed` (`GEN-XXXX-XXXX`) in
     [passport/specimen.json](passport/specimen.json).
   - Every commit, CI refactor, late-night hotfix, or merged PR triggers
     [.github/workflows/living-qr-feed.yml](.github/workflows/living-qr-feed.yml)
     and updates [passport/living-qr.svg](passport/living-qr.svg).
   - Across 4 stages (`DORMANT` → `STIRRING` → `MUTATING` → `AWAKE`), the static
     monochrome matrix starts breathing, shifts along a 3-axis wave balance and
     organic/ordered spectrum, and finally fractures into an animated 8-chunk
     **LT-Code Fountain Stream (`K=8`)**.
   - Unknown keys inside `extensions` are preserved verbatim across forks so
     downstream experiments stay interoperable (see
     [passport/README.md](passport/README.md)).

2. **ESP32-C3 Handheld Firmware (`main/`)**
   - A dedicated dark-terminal UI redesigned from scratch for the 240×320
     rounded-corner display (`BSP_LVGL_SCREEN_RADIUS = 30`).
   - **Specimen View**: renders the live 21×21 matrix on screen (`DORMANT`
     monochrome → `MUTATING` reactive pixels → `AWAKE` live Fountain Stream).
   - **Acoustic Feeding (ES8311 Mic)**: samples real room sound in a low-RAM
     streaming window (no large audio buffer), classifies low hum / high pulse /
     organic noise, feeds the specimen, and responds with procedural `bi-bi-bi`
     pulses on the speaker.
   - **Ambient RF Scan (ESP32-C3 Wi-Fi STA)**: performs a non-connecting 2.4 GHz
     channel sweep to harvest ambient signal density as non-mechanical wave
     nutrients.
   - **Fountain Transfer Mode**: folds the specimen state into a live 21×21
     LT-Code (`K=8`) optical droplet stream (Acid Color or High-Contrast B&W)
     ready for air-gapped camera extraction.
   - **Persistence & Power**: saves specimen state to NVS and shows live CW2017
     battery percentage in the top-right corner (gracefully hidden if unavailable).

## Three-Button Controls (ESP32-C3)

| Button | Short Click | Long Press |
| --- | --- | --- |
| `UP` | Previous view (`MATRIX` / `FEED` / `WAVE` / `FOUNTAIN`) | — |
| `DOWN` | Next view (`MATRIX` / `FEED` / `WAVE` / `FOUNTAIN`) | — |
| `OK` | Context action: ping (`bi-bi-bi`) on `MATRIX`, sample Mic (`FEED`), scan Wi-Fi (`WAVE`), or toggle Acid / B&W mode (`FOUNTAIN`) | On `MATRIX`: toggle Fountain mode; on `FEED`: cycle quick test pulse; on `FOUNTAIN`: cycle FPS (`4`/`6`/`8`) |

## Validation

```bash
./tools/validate.sh --static    # repo rules, passport tests, and C host tests
./tools/validate.sh --firmware  # ESP-IDF 5.5.3 esp32c3 build + image checks
```

Hardware notes and upstream BSP references live in [docs/README.md](docs/README.md).
