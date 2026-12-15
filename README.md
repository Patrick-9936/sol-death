# The Sun, five billion years from now

A volumetric render of the Sun's death, written from scratch in C.

Nothing here uses ffmpeg, a GPU, an image library or a 3D package. The renderer
raises its own H.264 bitstream through libx264 and `pack.py` writes the MP4
container by hand, box by box.

## What is on screen

| act | what happens | radius (today = 1) | surface |
|-----|--------------|--------------------|---------|
| 1 | today, quiet main sequence | 1 | 5772 K |
| 2 | hydrogen shell burning, swelling | 4 | 5000 K |
| 3 | red giant branch | 26 | 4100 K |
| 4 | tip of the branch, Mercury and Venus gone | 168 | 3200 K |
| 5 | helium flash, the star settles | 11 | 6200 K |
| 6 | asymptotic giant, thermal pulses, dust | 62 | 3300 K |
| 7 | envelope thrown off | — | 3100 K |
| 8 | planetary nebula, ionising core | 0.9 | 92 000 K |
| 9 | white dwarf cooling | 0.11 | 12 000 K |

## How it is rendered

* **Star colour is computed, not chosen.** Planck's law is integrated against the
  CIE 1931 observer (Wyman/Sloan/Shirley multi-lobe fit), converted to linear
  sRGB and normalised to unit luminance. A 3200 K surface comes out deep orange
  because physics says so, not because someone picked a palette.
* **Photosphere** is analytic: a sphere intersection, gradient-noise convection
  with intergranular lanes, magnetic spots by latitude, and Eddington limb
  darkening with the blue channel falling off hardest, which is why the limb
  turns red.
* **Corona and prominences** are marched volumetrically. Emission is divided by
  the stellar radius so surface brightness stays fixed as the star grows.
* **Planetary nebula** is a hollow expanding shell with an ionisation gradient,
  O III teal inside and H-alpha crimson outside, dust lanes and turbulent
  clumps.
* **Post**: Gaussian bloom, ACES filmic curve, vignette, grain.

## Build and run

```sh
sudo apt-get install build-essential libx264-dev
W=1280 H=720 FPS=30 NFRAMES=1200 NTHREADS=4 sh build.sh
./sun 0 1200 4                 # renders frames.bin + frames.txt
W=1280 H=720 FPS=30 NFRAMES=1200 OUT=Sun-Death.mp4 python3 pack.py
```

Probe a single moment without encoding anything:

```sh
STILLS=0.02,0.40,0.80 ./sun     # writes still-00.ppm, still-01.ppm, ...
```

## Rendering on GitHub

`.github/workflows/render.yml` builds and renders the whole film on a free
runner and publishes the MP4 as a release asset.

## Honest limits

The timeline is compressed. Real red giant convection, mass loss and dust
formation are far more complex than a noise field, and a real supercomputer
would not resolve a stellar surface in this detail either. The shapes and
colours are ballpark-correct; the small-scale structure is plausible, not
measured.
