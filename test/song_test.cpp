// Songs of different loudness come out alike, and a song's own dynamics survive. See test/run.sh.
#include <cstdio>
#include <stdlib.h>
#include "../core/song.h"
static int fails = 0; static void check(const char* n, bool ok, float v) { printf("%s %s (%.2f)\n", ok ? "ok  " : "FAIL", n, v); fails += !ok; }
static Leveller lev; static double t = 0;
static float play(float sec, float amp) {  // rms in dB of what comes out
  double e = 0; long n = sec * 48000;
  for (long i = 0; i < n; i++, t += 1 / 48000.) { float x = amp * (sin(2 * M_PI * 440 * t) + .5 * sin(2 * M_PI * 1310 * t)) * (.6 + .4 * sin(2 * M_PI * 2 * t)), y = x * lev.run(x, x, 48000); e += y * (double)y; }
  return 10 * log10(e / n + 1e-12);
}
int main() {
  float out[3]; int k = 0;
  for (float a : {.08f, .25f, .6f}) { lev.newSong(); play(25, a); out[k++] = play(5, a); }
  float spread = std::max({out[0], out[1], out[2]}) - std::min({out[0], out[1], out[2]});
  check("songs 17 dB apart end within 2 dB", spread < 2, spread); check("at the level aimed for", fabsf(out[1] - Leveller::AIM) < 1.5f, out[1]);
  lev = {}; lev.newSong(); play(30, .25f); float loud = play(5, .25f), quiet = play(5, .06f); check("a quiet verse stays quieter", loud - quiet > 9, loud - quiet);
  float g = lev.gain; play(20, 0); check("silence and pauses change nothing", fabsf(lev.gain - g) < .01f, lev.gain - g);
  lev = {}; lev.newSong(); play(6, .03f); check("a quiet intro is not turned far up", lev.gain <= 3.01f, lev.gain);
  lev.newSong(); play(30, .001f); check("near silence is not amplified", lev.gain <= 3.01f, lev.gain);
  return fails;
}
