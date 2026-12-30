// Brings every song to the same loudness, so the Song slider means the same thing each time.
// It averages the whole song so far (quiet passages left out), so the gain settles and the music keeps its own dynamics.
#pragma once
#include <math.h>
#include <algorithm>
struct Leveller {
  static constexpr float AIM = -17.f, UP = 9.f, DOWN = -12.f;  // dB: rms aimed at, and the furthest it may turn a song
  double sum = 0, secs = 0; float gain = 0, now = 1, pw = 0; int n = 0;
  float hp[2] = {}, last[2] = {};
  void newSong() { sum = secs = 0; pw = 0; n = 0; }            // keeps the last gain: songs are more alike than not
  // One frame in, before the slider; returns the gain to use
  float run(float l, float r, int rate) {
    float in[2] = {l, r};
    for (int c = 0; c < 2; c++) { hp[c] = .987f * (hp[c] + in[c] - last[c]); last[c] = in[c]; pw += hp[c] * hp[c]; }  // below ~100 Hz sounds quieter than it measures
    if (++n >= rate / 10) {
      float p = pw / (2 * n), db = 10 * log10f(p + 1e-12f), avg = secs > 0 ? 10 * log10f(sum / secs + 1e-12) : -99; pw = 0; n = 0;
      if (db > -50 && db > avg - 12) { sum += p * .1; secs += .1; if (secs > 60) { sum *= 60 / secs; secs = 60; } }
      if (secs > 1) {
        // A quiet intro is no reason to turn a song far up, so the first seconds may add only a little
        float want = std::clamp(AIM - 10 * log10f(sum / secs + 1e-12f), DOWN, secs < 10 ? std::max(3.f, std::min(gain, UP)) : UP), step = secs < 5 ? .3f : .08f;
        gain += std::clamp(want - gain, -step, step);
      }
    }
    now += (powf(10, gain / 20) - now) * .0005f; return now;
  }
};
