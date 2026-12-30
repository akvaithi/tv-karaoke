// The voice engine shared by the TV app and the Pi: mic rings, clock matching, effects, howl guard, delay test.
// Define LOG(...) before including it.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include <complex>
#include <thread>
#include <vector>
static constexpr int SR = 48000, MICS = 2, RING = 8192, MASK = RING - 1;

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  float run(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
  void highpass(float f, float q) {
    float w = 2 * M_PI * f / SR, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
    b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
  }
  void lowpass(float f, float q) {
    float w = 2 * M_PI * f / SR, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
    b1 = (1 - c) / a0; b0 = b2 = b1 / 2; a1 = -2 * c / a0; a2 = (1 - al) / a0;
  }
  void peak(float f, float q, float db) {
    float A = powf(10, db / 40), w = 2 * M_PI * f / SR, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al / A;
    b0 = (1 + al * A) / a0; b1 = -2 * c / a0; b2 = (1 - al * A) / a0; a1 = b1; a2 = (1 - al / A) / a0;
  }
};

// ---- USB side: one reader thread per mic fills a lock-free ring ----
struct Mic {
  std::atomic<bool> run{false}, alive{false};
  std::thread th;
  int fd = -1, ep = 0x81, pkt = 96;
  float ring[RING] = {};
  std::atomic<uint32_t> w{0};
  std::atomic<uint32_t> frames{0}, errors{0}, underruns{0}, skips{0};
  std::atomic<float> gain{1.f}, level{0.f};
  std::atomic<int> quiet{0};  // samples of dead silence; a live mic always has some hiss
  // audio-thread state
  uint32_t r = 0; double frac = 0; bool primed = false; float fill = 0;
  Biquad hp; float gate = 0, comp = 0;
  // Voice finder and auto gain, see listen()
  Biquad lo, hi; float pw = 0, hiss = .0005f, bleed = .015f, loud = 0, agc = 2, agcNow = 2; int held = 0, sung = 0, near = 0;
  std::atomic<bool> pitched{false}, voice{false}; std::atomic<float> autoGain{2.f};
};
static Mic mics[MICS];

// ---- Effects ----
struct Reverb {  // small Schroeder/Freeverb room, stereo
  static constexpr int C = 6, A = 2;
  std::vector<float> cb[2][C], ab[2][A]; int ci[2][C] = {}, ai[2][A] = {}; float lp[2][C] = {};
  Reverb() {
    int cl[C] = {1215, 1293, 1390, 1476, 1548, 1623}, al[A] = {605, 480};
    for (int s = 0; s < 2; s++) { for (int i = 0; i < C; i++) cb[s][i].assign(cl[i] + s * 25, 0); for (int i = 0; i < A; i++) ab[s][i].assign(al[i] + s * 25, 0); }
  }
  void run(float x, float& l, float& r) {
    float o[2];
    for (int s = 0; s < 2; s++) {
      float y = 0;
      for (int i = 0; i < C; i++) {
        auto& b = cb[s][i]; int& k = ci[s][i]; float v = b[k]; y += v;
        lp[s][i] = v * .7f + lp[s][i] * .3f; b[k] = x * .12f + lp[s][i] * .82f + 1e-20f; if (++k == (int)b.size()) k = 0;
      }
      for (int i = 0; i < A; i++) { auto& b = ab[s][i]; int& k = ai[s][i]; float v = b[k]; b[k] = y + v * .5f; y = v - y; if (++k == (int)b.size()) k = 0; }
      o[s] = y;
    }
    l = o[0]; r = o[1];
  }
};

static std::atomic<bool> on{false};
static std::atomic<float> reverbAmt{.25f}, master{1.f}, outLevel{0.f};
static float onRamp = 0;
static Reverb* rev = nullptr;
// Feedback guard: the watcher thread writes a notch, the audio thread picks it up.
static constexpr int NOTCH = 6;
static Biquad notch[NOTCH];
static std::atomic<float> notchHz[NOTCH]; static float notchSet[NOTCH] = {};
static std::atomic<int> notchCount{0};
static float mon[RING]; static std::atomic<uint32_t> monW{0};
static std::atomic<int> target{300};  // mic buffer in samples; grows by itself if a mic stutters

// Delay test: play a chirp once a second, record what the mic hears at the moment a singer's voice would be used.
static constexpr int CL = 240, TSEC = 6;
static float chirp[CL]; static std::vector<float> trec[MICS];
static std::atomic<bool> testing{false}; static int64_t tpos = 0; static float tamp = .2f;

// ---- Voice finder and auto gain ----
// A mic hears a singer, hiss, and whatever the soundbar plays. We know what the soundbar plays, so a singer is
// whatever is clearly louder than the hiss plus the share of the output that usually leaks into that mic.
// Only gains change, so this adds no delay.
static constexpr float AIM = .13f, AGC_MIN = .4f, AGC_MAX = 6.f, NEAR = .012f, SOFT = .007f;  // AIM: rms every singer is brought to. NEAR: softer than this is talk across the room, except (down to SOFT) within 4 s of someone singing
static std::atomic<float> played{0.f}, agcCap{AGC_MAX};           // played: rms of the last block sent out, song and voices
static float playedHold = 0;
static float dB(float perSec, float dt) { return powf(10, perSec * dt / 20); }
static void listen(int n) {  // once per block, after each mic's pw is up to date
  float dt = n / (float)SR, ref = played; playedHold = std::max(ref, playedHold * expf(-dt / .2f));  // covers the loop delay and the room
  float rms[MICS]; for (int k = 0; k < MICS; k++) rms[k] = sqrtf(mics[k].pw);
  for (int k = 0; k < MICS; k++) {
    Mic& m = mics[k]; float v = rms[k], other = 0; for (int j = 0; j < MICS; j++) if (j != k) other = std::max(other, rms[j]);
    float bar = std::max(3 * m.hiss, 3 * m.bleed * playedHold); bool hot = m.alive && v > bar;
    // Learn hiss and leak from the quiet moments: quickly down, slowly up, slower still during singing.
    float up = dB(hot ? .25f : 1.f, dt), down = 1 - expf(-dt / .05f);
    if (playedHold > .02f) { float q = v / playedHold; m.bleed = std::clamp(q < m.bleed ? m.bleed + (q - m.bleed) * down : m.bleed * up, .003f, .1f); }
    else m.hiss = std::clamp(v < m.hiss ? m.hiss + (v - m.hiss) * down : m.hiss * up, .0002f, .0012f);
    m.held = hot ? SR * 3 / 10 : std::max(0, m.held - n); m.voice = m.held > 0;
    // Learn loudness only from a held, pitched voice at this mic: not from taps, claps, leak or the other singer.
    m.near = hot && m.pitched && v > NEAR ? SR * 4 : std::max(0, m.near - n);
    bool learn = on && hot && m.pitched && v > (m.near ? SOFT : NEAR) && v > 1.5f * bar && v > .1f * other; m.sung = learn ? m.sung + n : 0;
    if (m.sung > SR / 7) {
      // Averaged in decibels, so a few shouts don't outweigh a verse sung softly. The compressor in render() handles the shouts.
      float l = 10 * log10f(m.pw + 1e-12f); if (m.loud == 0) m.loud = l; m.loud += (std::min(l, m.loud + 8) - m.loud) * (1 - expf(-dt / 1.5f));
      float want = std::clamp(AIM / powf(10, m.loud / 20), AGC_MIN, AGC_MAX);
      m.agc = want > m.agc ? std::min(want, m.agc * dB(4, dt)) : std::max(want, m.agc / dB(4, dt));
    }
    m.agc = std::min(m.agc, (float)agcCap); m.autoGain = m.agc;
  }
}
// Called every 50 ms off the sound thread: does each mic hold something with a pitch between 80 and 1000 Hz?
static void pitchCheck() {
  constexpr int D = 4, N = 384, HI = SR / D / 80, LO = SR / D / 1000; static float x[N + HI];
  for (auto& m : mics) {
    uint32_t w = m.w.load(std::memory_order_acquire) - (N + HI) * D; float mean = 0;
    for (int i = 0; i < N + HI; i++) { float a = 0; for (int j = 0; j < D; j++) a += m.ring[(w + i * D + j) & MASK]; x[i] = a; mean += a; }
    mean /= N + HI; for (auto& a : x) a -= mean;
    float e0 = 1e-9f, best = 0; for (int i = 0; i < N; i++) e0 += x[i] * x[i];
    float e = 0; for (int i = 0; i < N; i++) e += x[i + LO] * x[i + LO];
    for (int L = LO; L < HI; L++) { float c = 0; for (int i = 0; i < N; i++) c += x[i] * x[i + L]; best = std::max(best, c / sqrtf(e0 * (e + 1e-9f))); e += x[L + N] * x[L + N] - x[L] * x[L]; }
    m.pitched = best > .6f;
  }
}

static float pull(Mic& m) {  // one resampled sample; ratio is applied by the caller through frac
  uint32_t i = m.r; float a = m.ring[(i - 1) & MASK], b = m.ring[i & MASK], c = m.ring[(i + 1) & MASK], d = m.ring[(i + 2) & MASK];
  float t = m.frac;
  return b + .5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}
// Fills n stereo frames; the only code that runs on the sound output's own thread.
static void render(int16_t* out, int n) {
  static float in[MICS][4096]; if (n > 4096) n = 4096;
  int tgt = target + std::max(0, n - 192);
  for (int k = 0; k < MICS; k++) {
    Mic& m = mics[k]; float* o = in[k]; memset(o, 0, n * 4);
    if (!m.alive) { m.primed = false; m.level = 0; continue; }
    uint32_t w = m.w.load(std::memory_order_acquire); int have = (int)(w - m.r);
    if (!m.primed) { if (w < (uint32_t)tgt + 8) continue; m.r = w - tgt; m.frac = 0; m.fill = tgt; m.primed = true; have = tgt; }
    if (have > tgt + 720 || have < 0) { m.r = w - tgt; have = tgt; m.fill = tgt; m.skips++; }
    m.fill += (have - m.fill) * .02f;
    // The mic's clock and the TV's clock differ slightly; nudge the read speed to hold the buffer steady.
    double step = 1 + std::clamp((m.fill - tgt) * 2e-5, -.004, .004);
    int i = 0;
    for (; i < n; i++) {
      if ((int)(w - m.r) < 3) { m.underruns++; m.primed = false; break; }
      o[i] = pull(m); m.frac += step; while (m.frac >= 1) { m.frac -= 1; m.r++; }
    }
  }
  if (testing) {
    for (int i = 0; i < n; i++, tpos++) {
      if (tpos >= (int64_t)TSEC * SR) { testing = false; memset(out + 2 * i, 0, (n - i) * 4); break; }
      for (int k = 0; k < MICS; k++) trec[k][tpos] = in[k][i];
      int c = tpos % SR; out[2 * i] = out[2 * i + 1] = c < CL ? (int16_t)(chirp[c] * tamp * 32767) : 0;
    }
    return;
  }
  for (int j = 0; j < NOTCH; j++) { float f = notchHz[j]; if (f != notchSet[j]) { notchSet[j] = f; if (f > 0) notch[j].peak(f, 8, -18); else notch[j] = Biquad(); } }
  float want = on ? 1.f : 0.f, wet = reverbAmt, vol = master, pk = 0, lv[MICS] = {};
  uint32_t mw = monW.load(std::memory_order_relaxed);
  static const float att = 1 - expf(-1 / (.004f * SR)), rel = 1 - expf(-1 / (.04f * SR));
  for (int k = 0; k < MICS; k++) {
    Mic& m = mics[k];
    for (int i = 0; i < n; i++) { float x = in[k][i] = m.hp.run(in[k][i]); lv[k] = std::max(lv[k], fabsf(x)); x = m.hi.run(m.lo.run(x)); x *= x; m.pw += (x - m.pw) * (x > m.pw ? att : rel); }
  }
  listen(n);
  for (int i = 0; i < n; i++) {
    onRamp += (want - onRamp) * .001f;
    float mix = 0;
    for (int k = 0; k < MICS; k++) {
      Mic& m = mics[k]; float x = in[k][i], g = m.voice ? 1.f : .2f;
      m.gate += (g - m.gate) * (g > m.gate ? .01f : .0002f); m.agcNow += (m.agc - m.agcNow) * .002f;
      x *= m.gate * m.agcNow * m.gain;
      float e = fabsf(x); m.comp = e > m.comp ? m.comp + (e - m.comp) * .01f : m.comp * .9998f;
      if (m.comp > .2f) x *= powf(m.comp / .2f, -.75f);
      mix += x;
    }
    for (int j = 0; j < NOTCH; j++) if (notchSet[j] > 0) mix = notch[j].run(mix);
    mix *= onRamp; mon[mw++ & MASK] = mix;
    float l, r; rev->run(mix, l, r);
    l = tanhf((mix + l * wet) * vol) * .9f; r = tanhf((mix + r * wet) * vol) * .9f;
    pk = std::max(pk, std::max(fabsf(l), fabsf(r)));
    out[2 * i] = (int16_t)(l * 32767); out[2 * i + 1] = (int16_t)(r * 32767);
  }
  monW.store(mw, std::memory_order_release);
  for (int k = 0; k < MICS; k++) { mics[k].level = std::max(lv[k], mics[k].level * expf(-n / (.3f * SR))); mics[k].quiet = lv[k] > 1.5e-4f ? 0 : std::min(mics[k].quiet + n, SR * 60); }
  outLevel = std::max(pk, outLevel * .9f);
  return;
}

static void fft(std::vector<std::complex<float>>& a) {
  int n = a.size();
  for (int i = 1, j = 0; i < n; i++) { int b = n >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) std::swap(a[i], a[j]); }
  for (int l = 2; l <= n; l <<= 1) { std::complex<float> wl = std::polar(1.f, (float)(-2 * M_PI / l)); for (int i = 0; i < n; i += l) { std::complex<float> w = 1; for (int j = 0; j < l / 2; j++) { auto u = a[i + j], v = a[i + j + l / 2] * w; a[i + j] = u + v; a[i + j + l / 2] = u - v; w *= wl; } } }
}
// Called every 50 ms. A howl is one pure, loud, unmoving tone. Singing has harmonics and moves.
static void howlCheck() {
  agcCap = std::min(AGC_MAX, agcCap * 1.0006f);  // about 0.1 dB a second back up after a howl
  constexpr int N = 2048; static std::vector<std::complex<float>> a(N); static int hold = 0, last = 0, next = 0;
  uint32_t w = monW.load(std::memory_order_acquire); float tot = 0, best = 0; int bi = 0;
  for (int i = 0; i < N; i++) a[i] = mon[(w - N + i) & MASK] * (.5f - .5f * cosf(2 * M_PI * i / N));
  fft(a);
  for (int i = 4; i < N / 2; i++) { float p = std::norm(a[i]); tot += p; if (p > best) { best = p; bi = i; } }
  float peak = 0; for (int i = std::max(4, bi - 2); i <= bi + 2 && i < N / 2; i++) peak += std::norm(a[i]);
  if (tot > 400 && peak > .92f * tot && abs(bi - last) <= 1) hold++; else hold = 0;
  last = bi;
  if (hold >= 8) { float hz = bi * (float)SR / N; notchHz[next] = hz; next = (next + 1) % NOTCH; notchCount++; hold = 0; agcCap = std::max(1.f, agcCap * .7f); LOG("feedback at %.0f Hz, notched", hz); }
}
static void initVoice() {
  if (!rev) rev = new Reverb();
  for (auto& m : mics) { m.hp.highpass(110, .707f); m.lo.lowpass(4000, .707f); m.hi.highpass(200, .707f); }
  for (int i = 0; i < CL; i++) { float t = i / (float)SR; chirp[i] = sinf(2 * M_PI * (1000 * t + 400000 * t * t)) * sinf(M_PI * i / CL); }
}
static void startTest(float amp) { if (testing) return; for (auto& r : trec) r.assign(TSEC * SR, 0); tpos = 0; tamp = std::min(amp, .5f); testing = true; }
// per mic: median first-arrival delay in ms, how many clicks agreed, noise-relative strength, raw rms
static std::vector<float> testResult() {
  std::vector<float> v;
  for (int k = 0; k < MICS; k++) {
    std::vector<float> lag, snr; double en = 0; if (trec[k].empty() || testing) { v.insert(v.end(), {0, 0, 0, 0}); continue; } for (float x : trec[k]) en += x * x;
    for (int s = 0; s < TSEC; s++) {
      const int W = SR / 2; std::vector<float> c(W); float best = 0;
      for (int L = 0; L < W; L++) { float x = 0; for (int i = 0; i < CL; i++) x += trec[k][s * SR + L + i] * chirp[i]; c[L] = fabsf(x); best = std::max(best, c[L]); }
      int f = 0; while (f < W - 1 && c[f] < best * .5f) f++;
      std::nth_element(c.begin(), c.begin() + W / 2, c.end()); lag.push_back(f * 1000.f / SR); snr.push_back(best / (c[W / 2] + 1e-9f));
    }
    std::sort(lag.begin(), lag.end()); std::sort(snr.begin(), snr.end()); float med = lag[TSEC / 2];
    v.push_back(med); v.push_back(std::count_if(lag.begin(), lag.end(), [&](float l) { return fabsf(l - med) < 3; })); v.push_back(snr[TSEC / 2]); v.push_back(sqrt(en / trec[k].size()));
  }
  return v;
}
