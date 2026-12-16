# FunKey S Screen Recorder (`screenrec_funkey-s.opk`)

Lightweight background framebuffer (`/dev/fb0`) screen recorder for the **FunKey S** (FunKey-OS), plus a macOS companion script to convert captures into crisp nearest-neighbor upscaled MP4 or GIF videos.

## How It Works

Because the FunKey S has 64 MB RAM and a single-core Cortex-A7 CPU, live H.264 encoding would cause severe frame drops in emulators. Instead:

1. **On the FunKey S (`fbrec`):** Captures `/dev/fb0` (240×240 RGB565, handling double-buffered `yoffset` page-flipping) at 20 FPS using fast XOR-delta + `zlib` (`Z_BEST_SPEED`) compression and identical-frame elision, writing timestamped frames directly to `/mnt/FunKey/recordings/REC_XXXX.frec`.
2. **On your Mac (`convert_frec.py`):** Decodes `.frec` files, resamples timestamps to constant framerate, and pipes into `ffmpeg` with nearest-neighbor scaling (`4×` = 960×960) to produce a clean `.mp4` or `.gif`.

## Installation & Usage on FunKey S

1. Connect your FunKey S via USB (**MOUNT USB**) or insert its microSD card.
2. Copy `output/screenrec_funkey-s.opk` into the `Applications/` folder on the FunKey S partition (so it sits at `/mnt/FunKey/Applications/screenrec_funkey-s.opk` on the device).
3. Eject/unmount USB safely.
4. Open **Applications → Screen Recorder**:
   - **First launch:** Shows `REC STARTED` briefly and returns to the menu while recording in the background. Launch any game/emulator and play normally.
   - **Second launch:** Stops the background recorder cleanly and shows `REC SAVED` with filename, duration, frame count, and size.
5. Recordings are saved to `/mnt/FunKey/recordings/REC_0001.frec`, `REC_0002.frec`, etc.

### Optional Configuration

Create `/mnt/FunKey/recordings/screenrec.conf` on the FunKey S SD card to override defaults:

```sh
FPS=15
```

Lower FPS (e.g. `15`) reduces CPU and SD write overhead in heavier emulators like PS1/GBA.

## Converting Recordings on Mac

Copy `.frec` files from `FunKey/recordings/` to your Mac (or point directly at the mounted USB volume) and run:

```bash
# Convert a single file -> REC_0001.mp4 (960x960 crisp pixel art)
python3 convert_frec.py /path/to/REC_0001.frec

# Convert all recordings in a folder into ./videos/
python3 convert_frec.py /Volumes/FUNKEY/recordings -o ./videos

# Export an animated GIF at 3x scale (720x720)
python3 convert_frec.py /path/to/REC_0001.frec --gif --scale 3
```

Requires `ffmpeg` (`brew install ffmpeg`) and Python 3 (standard library only).

## Rebuilding from Source

```bash
# 1. Download the prebuilt FunKey-OS 2.3.0 SDK into sdk/
curl -L -o sdk/FunKey-sdk-2.3.0.tar.gz https://github.com/FunKey-Project/FunKey-OS/releases/download/FunKey-OS-2.3.0/FunKey-sdk-2.3.0.tar.gz

# 2. Ensure Colima is running and Docker points to colima context
docker context use colima

# 3. (One-time) Build the SDK Docker image
docker build --platform linux/amd64 -t funkey-sdk:2.3.0 ./sdk

# 4. Cross-compile ARM musl binaries and package the OPK
./build_opk.sh
```
