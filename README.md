# NAUTILUS

<p align="center">
  <img src="docs/screenshots/boot.png" width="320" alt="NAUTILUS boot screen: a nautilus shell cut in half, its chambers growing along a spiral, pearls lying on one ray">
  <img src="docs/screenshots/home.png" width="320" alt="HOME page: a small nautilus spiral with the partials as pearls on it, and the partials as lines under a bell-shaped window">
</p>
<p align="center">
  <img src="docs/screenshots/slide.png" width="320" alt="HOME page in SLIDE: three voices, their partials in pearl, coral and lilac across the window">
  <img src="docs/screenshots/arp.png" width="320" alt="ARP page with ACCEL: three rows of pulses, the middle one loudest, speeding up">
</p>

> [!WARNING]
> **Not tested on a real FM‑1 yet.** NAUTILUS has only been tested on a computer. Install it on your FM‑1 at your own
> risk, and keep the stock firmware or another firmware ready to flash back.

NAUTILUS is an **instrument that climbs for ever**, for the **M‑VAVE FM‑1**.

Every note is a **Shepard tone**: eight partials an octave apart, heard through a window that fades the highest and the
lowest away. Let a note rise and it rises, and rises, and never gets anywhere: the top partial fades out as a new one
fades in at the bottom. A nautilus grows the same way, one chamber after another, every turn a copy of the last.

- **The CLIMB.** Hold a chord (SEL keeps it) and every voice walks up the scale, or down, without end: a step every
  8 bars, or every 1/32, in **STEPS**, in **GLIDES**, or as a **SLIDE** (Risset's endless glissando).
- **OCT+ / OCT−**: a step up / down the stairs; hold them and you keep climbing. The **SELECT** knob is an endless
  knob for an endless staircase: a step a detent.
- **The window**: CENTER (dark .. bright) and WIDTH (2 .. 8 octaves). The LFO's **TIDE** moves it in and out.
- **Three engines, no resonators, no strings**: **PEARL** (sines that grow an organ's mixture), **REED** (sines that
  grow a soft saw) and **WIND** (narrow bands of noise: a wind that whistles in tune).
- **SPREAD**: each partial sits left or right by where it is in its octave, so a climbing note swings across you.
- **The arp**: UP, DOWN, UP‑DOWN, RANDOM, **SPIRAL** (a step higher every round), **PARADOX** (each note, then a tritone
  away: is that up or down?). **ACCEL** makes it a **Risset rhythm**: it speeds up for ever (or slows down for ever).
- **SEQ**: step‑record up to 16 notes; **SPIRAL** lifts the loop a step every time round, for ever.
- **HOME is the shell**: a nautilus, one turn an octave, every partial a pearl on it; next to it the partials across the
  window, marching out at the top and coming back in at the bottom. A **barber pole** on every page turns as the
  stairs climb.
- **ECHO, HALL and SHIMMER** in parallel. **8 sounds and 8 USER slots** that SAVE keeps. One page per button, no menus
  inside menus.
- **Dinghy inside**: MIDI clock sync, MIDI in (notes, snapped to the scale) and out, USB audio, FM‑1 Mirror, the backup
  page; it also builds for the SMK‑37.

[Read the operator manual](docs/OPERATOR-MANUAL.md) · [Credits and licenses](LICENSING.md) · [Changelog](CHANGELOG.md)

**Version 0.1** builds as `nautilus.fwsc` (a tagged release: `nautilus-0.1.fwsc`). The host tests pass. It has **not
yet been installed on a physical FM‑1**.

## Build

NAUTILUS builds like [Dinghy](https://github.com/zvenson/dinghy), the platform it is written on: Python 3 with Pillow,
the JieLi toolchain (`tools/get_toolchain.sh`) and three files of the JieLi AC79 SDK, then `sh build.sh` (macOS:
through Docker). `sh tests/run_host.sh` runs NAUTILUS on your computer: the screens as PNG, the sound as WAV
(`tests/scripts/tour.txt` is a tour). Every push to `main` builds the package on GitHub and leaves it on the `build`
branch.

## Credits

NAUTILUS is written on [Dinghy](https://github.com/zvenson/dinghy) by zvenson (its platform, MIDI clock sync, MIDI,
mirror and backup kit), which carries the [Felucca](https://github.com/hugelton/Felucca) and
[SLOOP](https://github.com/isod89/sloop-fm1) platform work. The delay, the hall, the shimmer, the scales and the look of
the pages come from [LOOPHEADS](https://github.com/jaak-stjaaques/LOOPHEADS-public),
[BUOY](https://github.com/jaak-stjaaques/BUOY), [PLUMB](https://github.com/jaak-stjaaques/Plumb),
[CLEPSYDRA](https://github.com/jaak-stjaaques/Clepsydra) and SWELL. The screen font is
[IBM Plex Mono](https://github.com/IBM/plex). The endless tones are Roger Shepard's (1964) and Jean‑Claude Risset's
(1968), and so is the rhythm that speeds up for ever; the tritone paradox is Diana Deutsch's.

The firmware is distributed under [GPL-3.0-only](LICENSE). The [full credits](LICENSING.md) keep the upstream notices
and list the separately licensed assets.
