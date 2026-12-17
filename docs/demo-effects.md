# Demo effects

Demo mode is switched by a short press of the button, the control page or
`PUT /api/demo`. Playing an SD card recording turns it off, and turning it on
stops the playback. While demo mode or playback is on, controller frames are
dropped and counted. The effect, speed and on/off state are saved.

| # | Effect | What it does |
|---|---|---|
| 0 | Off | All LEDs dark |
| 1 | Rainbow | A full rainbow along each strip, scrolling |
| 2 | Chase | One bright LED with a short tail runs along the strip; the colour drifts |
| 3 | Breathe | The whole strip fades in and out in cyan (a 3 s cycle at 100 %) |
| 4 | Strobe | White flashes, 100 ms on and 100 ms off at 100 % |
| 5 | Sparkle | Random white twinkles that fade out |
| 6 | Wipe | The strip fills LED by LED with one colour, then starts over in the next |
| 7 | Theater | Every third LED lit, marching along |
| 8 | Fire | Flickering red and orange |
| 9 | Bounce | A dot with a short tail bounces from end to end |
| 10 | Cycle | The whole strip in one colour, moving round the colour wheel |
| 11 | Comet | A bright head with a fading tail (a sixth of the strip, 3 to 40 LEDs) runs along the strip |
| 12 | Confetti | Random coloured twinkles that fade out |
| 13 | Waves | Soft waves in blues and purples roll along the strip |
| 14 | Police | The first half flashes red, then the second half blue (one LED: red, then blue) |
| 15 | RGB test | Red, green, blue, the white LED alone (dark on RGB strips), then white from red, green and blue, one second each at 100 %: checks the colour order |

Each output runs the effect with a slightly different hue, so the four strips
can be told apart. **Speed** (20–200 %) scales the frame rate: 50 frames/s at
100 %, 10 at 20 %. At high speeds long strips are limited by the time a frame
takes on the wire (30.7 ms at 1024 RGB LEDs).
