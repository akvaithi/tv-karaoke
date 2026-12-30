// Voice finder and auto gain, with made-up singers in a made-up room (the output leaks back into the mics 45 ms later).
#include <cstdio>
#include <time.h>
#define LOG(...) (printf(__VA_ARGS__), puts(""))
#include "../core/voice.h"
static int fails = 0; static void check(const char* n, bool ok, float a, float b = 0) { printf("%s %s (%.4f %.4f)\n", ok ? "ok  " : "FAIL", n, a, b); fails += !ok; }
static float noise() { return rand() / (float)RAND_MAX * 2 - 1; }
static bool same = false;
static float sing(double t, int k) { if (same) k = 0;  // notes with vibrato, and a breath every 3 s
  static double ph[2]; double b = fmod(t + k * .7, 3); float env = b < 2.6 ? std::min(1., std::min(b, 2.6 - b) / .03) : 0;
  float f = (k ? 330 : 200) * powf(2, (int)(t / .5) % 5 / 12.f) * (1 + .01f * sin(2 * M_PI * 5.5 * t)), s = 0; ph[k] += f / SR;
  for (int h = 1; h < 9; h++) s += sin(2 * M_PI * h * ph[k]) / h; return s * env * .5f;
}
static float music(double t) {  // chords and a drum
  static const float c[4][3] = {{220, 277, 330}, {196, 247, 294}, {175, 220, 262}, {165, 208, 247}}; const float* q = c[(int)(t / 2) % 4];
  float s = 0; for (int i = 0; i < 3; i++) for (int h = 1; h < 5; h++) s += sin(2 * M_PI * q[i] * h * t) / h; double b = fmod(t, .5);
  return s * .22f + noise() * exp(-b * 30) * .6f;
}
struct Room { double t = 0; float amp[2] = {0, 0}, song = 0, leak = .02f; int tap = 0; float hist[RING] = {}; uint32_t p = 0; float mixRms = 0, voicePart[2] = {}; int howl = 0; };
static Room R; static float outRms, vOn[2], jump;
static void go(float sec) {
  constexpr int P = 96; int16_t out[2 * P]; double en = 0; long c = 0, von[2] = {}; static int tick = 0; static float last = 0; jump = 0;
  for (int b = 0; b < sec * SR / P; b++) {
    for (int k = 0; k < 2; k++) { double t = R.t; uint32_t w = mics[k].w; for (int i = 0; i < P; i++, t += 1. / SR) {
      float x = noise() * .0012f + sing(t, k) * R.amp[k] + R.leak * R.hist[(R.p + i - 45 * 48) & MASK];
      if (R.tap && fmod(t, .7) < .015) x += noise() * .5f; mics[k].ring[w++ & MASK] = x; } mics[k].w = w; mics[k].frames++; }
    render(out, P); float e = 0;
    for (int i = 0; i < P; i++) { float v = out[2 * i] / 32768.f; en += v * v; c++; jump = std::max(jump, fabsf(v - last)); last = v; float y = v + music(R.t + i / (double)SR) * R.song; R.hist[(R.p + i) & MASK] = y; e += y * y; }
    played = sqrtf(e / P); R.p += P; R.t += P / (double)SR; for (int k = 0; k < 2; k++) von[k] += mics[k].voice;
    if (++tick % 25 == 0) { howlCheck(); pitchCheck(); }
  }
  outRms = sqrt(en / c); for (int k = 0; k < 2; k++) vOn[k] = von[k] / (sec * SR / P);
}
static void fresh() { for (auto& m : mics) { m.agc = m.agcNow = 2; m.loud = 0; m.bleed = .015f; m.hiss = .0005f; m.sung = m.held = m.near = 0; } agcCap = AGC_MAX; for (auto& h : notchHz) h = 0; notchCount = 0; R = Room(); }
static float dbr(float a, float b) { return 20 * log10f(a / b); }
int main() {
  initVoice(); reverbAmt = 0; for (auto& m : mics) { m.alive = true; m.gain = 1; } on = true;
  fresh(); R.amp[0] = .05f; go(12); go(6); float quiet = outRms; fresh(); R.amp[0] = .5f; go(12); go(6); float loud = outRms;
  check("quiet and loud singers, 20 dB apart, end within 5 dB", fabsf(dbr(loud, quiet)) < 5, dbr(loud, quiet));
  same = true; fresh(); R.amp[0] = .05f; go(12); go(6); float a = outRms; fresh(); R.amp[1] = .05f; go(12); go(6); check("both mics are equally loud", fabsf(dbr(a, outRms)) < 1, dbr(a, outRms)); same = false;
  fresh(); R.amp[0] = .06f; R.amp[1] = .4f; R.song = .5f; go(15); float g0 = mics[0].agc * .06f, g1 = mics[1].agc * .4f; check("duet over a song: singers within 5 dB", fabsf(dbr(g0, g1)) < 5, dbr(g0, g1));
  for (float leak : {.01f, .03f, .06f}) {
    fresh(); R.song = .5f; R.leak = leak; go(25); float g = std::max(mics[0].agc, mics[1].agc); go(10);
    printf("leak %.2f: ", leak); check("song alone does not raise the gain or open the mics", g < 2.05f && vOn[0] < .15f, g, vOn[0]);
    R.amp[0] = .1f; go(8); go(6); printf("leak %.2f: ", leak); check("a singer over it is heard", vOn[0] > .85f, vOn[0], mics[0].agc);
  }
  fresh(); go(3); R.amp[0] = .04f; R.song = .5f; go(6); check("quiet singer over a song is heard", vOn[0] > .85f, vOn[0], mics[0].agc);
  fresh(); R.amp[0] = .15f; go(10); float g = mics[0].agc; R.amp[0] = 0; R.tap = 1; go(8); check("taps do not change the gain", fabsf(dbr(mics[0].agc, g)) < .5f, g, mics[0].agc);
  fresh(); R.amp[0] = .15f; R.song = .4f; go(10); g = mics[0].agc; R.amp[0] = 0; go(20); check("gain holds through an instrumental", fabsf(dbr(mics[0].agc, g)) < 1.5f, g, mics[0].agc);
  fresh(); R.song = .2f; float soft = 0; for (int i = 0; i < 8; i++) { R.amp[0] = .04f; go(3.4f); soft = outRms; R.amp[0] = 1.f; go(.6f); }
  check("a few loud notes cost a soft singer under 4 dB", mics[0].agc > 3.08f && soft > .05f, mics[0].agc, soft); check("the loud notes stay in range", outRms < .45f, outRms);
  fresh(); go(1); go(5); check("silence stays quiet", outRms < .0015f, outRms);
  fresh(); R.amp[0] = R.amp[1] = .01f; go(60); check("a minute of chatter across the room does not raise the gain", mics[0].agc < 2.05f && mics[1].agc < 2.05f, mics[0].agc, mics[1].agc);
  fresh(); R.amp[0] = .4f; R.amp[1] = .4f; R.song = .4f; go(20); check("no clicks", jump < .5f, jump); check("singing is not taken for a howl", notchCount == 0, notchCount);
  fresh(); agcCap = 4; float c0 = agcCap; for (int i = 0; i < 9 * 50 * 2; i++) { for (int j = 0; j < 96; j++) mon[(monW + j) & MASK] = .3f * sinf(2 * M_PI * 2500 * (i * 96 + j) / SR); monW += 96; if (i % 25 == 0) howlCheck(); }
  check("a howl lowers the most gain allowed", agcCap < c0 * .8f, agcCap);
  fresh(); R.amp[0] = .3f; go(3); R.amp[0] = 0; float top = mics[0].level; go(.15f); check("the meter still shows a peak 0.15 s later", mics[0].level > top * .5f, top, mics[0].level);
  timespec x, y; int16_t o[192]; clock_gettime(CLOCK_MONOTONIC, &x); for (int i = 0; i < 5000; i++) { for (auto& m : mics) m.w += 96; render(o, 96); } clock_gettime(CLOCK_MONOTONIC, &y);
  double us = ((y.tv_sec - x.tv_sec) * 1e9 + (y.tv_nsec - x.tv_nsec)) / 5e6; printf("render: %.1f us of 2000 us here\n", us);
  return fails;
}
