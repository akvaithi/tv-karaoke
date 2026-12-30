// Runs the shared voice engine with made-up mics and no sound. See test/run.sh.
#include <cstdio>
#include <time.h>
#define LOG(...) (printf(__VA_ARGS__), puts(""))
#include "../core/voice.h"
static double ph[2]; static float voice(double t, int k) { float f = (k ? 330 : 220) * (1 + .01f * sinf(2 * M_PI * 5.5 * t)), s = 0; ph[k] += f / SR; for (int h = 1; h < 8; h++) s += sinf(2 * M_PI * h * ph[k]) / h; return .1f * s; }
static void feed(Mic& m, int n, double& t, int k, int kind) { uint32_t w = m.w; for (int i = 0; i < n; i++) { t += 1. / SR; m.ring[w++ & MASK] = kind == 0 ? 0 : kind == 1 ? voice(t, k) : .2f * sinf(2 * M_PI * 2500 * t); } m.w = w; }
static int fails = 0; static void check(const char* n, bool ok, float v) { printf("%s %s (%.4f)\n", ok ? "ok  " : "FAIL", n, v); fails += !ok; }
int main() {
  initVoice(); for (auto& m : mics) { m.alive = true; m.gain = 1; }
  int16_t out[384]; double t[2] = {}, due[2] = {}; int peak = 0, jump = 0, prev = 0; double en = 0; long cnt = 0; timespec a, b; double worst = 0, sum = 0; long calls = 0;
  auto go = [&](float sec, int kind) { peak = jump = 0; en = 0; cnt = 0;
    for (int c = 0; c < sec * SR / 192; c++) { for (int k = 0; k < 2; k++) { due[k] += 192 * (k ? 1.0004 : .9997); while (due[k] >= 96) { feed(mics[k], 96, t[k], k, kind); due[k] -= 96; } }
      clock_gettime(CLOCK_MONOTONIC, &a); render(out, 192); clock_gettime(CLOCK_MONOTONIC, &b); double us = (b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3; worst = std::max(worst, us); sum += us; calls++;
      for (int i = 0; i < 192; i++) { int s = out[2 * i]; peak = std::max(peak, abs(s)); jump = std::max(jump, abs(s - prev)); prev = s; en += s * (double)s; cnt++; } } return (float)sqrt(en / cnt) / 32768; };
  on = false; check("muted is silent", go(2, 1) == 0, peak);
  on = true; go(1, 1); uint32_t u0 = mics[0].underruns + mics[1].underruns, s0 = mics[0].skips + mics[1].skips;
  float v = go(60, 1); check("two voices come through", v > .05f && v < .5f, v); check("no clipping", peak < 32700, peak / 32768.f); check("no clicks", jump < 16000, jump / 32768.f);
  check("60 s of clock drift, no gaps", mics[0].underruns + mics[1].underruns == u0 && mics[0].skips + mics[1].skips == s0, mics[0].underruns + mics[1].underruns - u0);
  check("mic buffer under 9 ms", mics[0].fill < 432 && mics[1].fill < 432, std::max(mics[0].fill, mics[1].fill) / 48);
  go(2, 0); check("falls silent after singing", go(1, 0) < .003f, sqrt(en / cnt) / 32768);
  float before = go(1, 2); notchHz[0] = 2500; go(.5, 2); float after = go(1, 2); check("notch cuts a howl", after < before * .35f, after / before);
  printf("audio work: %.0f us average, %.0f us worst, of 4000 us\n", sum / calls, worst); check("fast enough", sum / calls < 1500, sum / calls);
  notchHz[0] = 0; notchCount = 0;
  for (int i = 0; i < 200; i++) { go(.05f, 1); howlCheck(); } check("10 s of singing is not taken for a howl", notchCount == 0, notchCount);
  for (int i = 0; i < 20; i++) { go(.05f, 2); howlCheck(); } float hz = 0; for (auto& n : notchHz) hz = std::max(hz, (float)n); check("a howl is found within 1 s", notchCount > 0 && fabsf(hz - 2500) < 30, hz);
  return fails;
}
