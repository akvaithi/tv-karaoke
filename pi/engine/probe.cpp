// Stage 0: how late does a voice come back? Real mics, real effects engine, real output, for a given buffer size.
// probe OUT_DEVICE PERIOD PERIODS MIC_CUSHION AMP TESTS      (AMP 0 = silent run, counts dropouts for TESTS*10 s)
#include <cstdio>
#include <time.h>
#include <pthread.h>
#include <sys/mman.h>
#include <alsa/asoundlib.h>
#define LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#include "../../core/voice.h"
static void rt(int p) { sched_param s{p}; if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &s)) LOG("no real-time priority"); }
static int setup(snd_pcm_t* h, int ch, snd_pcm_uframes_t per, snd_pcm_uframes_t buf, snd_pcm_uframes_t start) {
  snd_pcm_hw_params_t* p; snd_pcm_hw_params_alloca(&p); snd_pcm_hw_params_any(h, p); int e;
  if ((e = snd_pcm_hw_params_set_access(h, p, SND_PCM_ACCESS_RW_INTERLEAVED)) || (e = snd_pcm_hw_params_set_format(h, p, SND_PCM_FORMAT_S16_LE)) ||
      (e = snd_pcm_hw_params_set_channels(h, p, ch)) || (e = snd_pcm_hw_params_set_rate(h, p, SR, 0))) return e;
  snd_pcm_hw_params_set_period_size_near(h, p, &per, 0); snd_pcm_hw_params_set_buffer_size_near(h, p, &buf);
  if ((e = snd_pcm_hw_params(h, p))) return e;
  snd_pcm_hw_params_get_period_size(p, &per, 0); snd_pcm_hw_params_get_buffer_size(p, &buf);
  snd_pcm_sw_params_t* s; snd_pcm_sw_params_alloca(&s); snd_pcm_sw_params_current(h, s);
  snd_pcm_sw_params_set_start_threshold(h, s, start ? buf : 1); snd_pcm_sw_params_set_avail_min(h, s, per); snd_pcm_sw_params(h, s);
  fprintf(stderr, "%s: period %lu buffer %lu\n", snd_pcm_name(h), per, buf); return 0;
}
static std::atomic<bool> live{true};
static void capture(Mic& m, const char* dev) {
  rt(80); snd_pcm_t* h; int e = snd_pcm_open(&h, dev, SND_PCM_STREAM_CAPTURE, 0);
  if (e || (e = setup(h, 1, 48, 4800, 0))) { LOG("%s: %s", dev, snd_strerror(e)); return; }
  int16_t b[48]; snd_pcm_start(h); m.alive = true;
  while (live) {
    snd_pcm_sframes_t n = snd_pcm_readi(h, b, 48);
    if (n < 0) { m.errors++; if (snd_pcm_recover(h, n, 1) < 0) break; snd_pcm_start(h); continue; }
    uint32_t w = m.w; for (int i = 0; i < n; i++) m.ring[w++ & MASK] = b[i] / 32768.f; m.w.store(w, std::memory_order_release); m.frames += n;
  }
  m.alive = false; snd_pcm_close(h);
}
int main(int c, char** v) {
  if (c < 7) return 2;
  int per = atoi(v[2]), nper = atoi(v[3]), cushion = atoi(v[4]), tests = atoi(v[6]); float amp = atof(v[5]);
  mlockall(MCL_CURRENT | MCL_FUTURE); initVoice();
  snd_pcm_t* o; int e = snd_pcm_open(&o, v[1], SND_PCM_STREAM_PLAYBACK, 0);
  if (e || (e = setup(o, 2, per, per * nper, 1))) { LOG("output: %s", snd_strerror(e)); return 1; }
  target = cushion - std::max(0, per - 192);  // render() adds the part above 192 back
  std::atomic<int> xr{0}; std::atomic<long> delay{0}, worst{0};
  std::thread m0([] { capture(mics[0], "hw:CARD=Microphone"); }), m1([] { capture(mics[1], "hw:CARD=Microphone_1"); });
  std::thread out([&] { rt(70); std::vector<int16_t> b(per * 2);
    while (live) { timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); render(b.data(), per); clock_gettime(CLOCK_MONOTONIC, &t1);
      worst = std::max((long)worst, (t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000);
      snd_pcm_sframes_t n = snd_pcm_writei(o, b.data(), per); if (n < 0) { xr++; if (snd_pcm_recover(o, n, 1) < 0) { LOG("output died"); live = false; } }
      snd_pcm_sframes_t d; if (!snd_pcm_delay(o, &d)) delay = d; } });
  std::this_thread::sleep_for(std::chrono::seconds(2)); xr = 0; uint32_t u0 = mics[0].underruns + mics[1].underruns, s0 = mics[0].skips + mics[1].skips; worst = 0;
  for (int i = 0; i < tests && live; i++) {
    if (amp <= 0) { std::this_thread::sleep_for(std::chrono::seconds(10)); continue; }
    startTest(amp); while (testing) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto r = testResult(); for (int k = 0; k < 2; k++) printf("mic%d %.1f ms  %d/6 agree  strength %.0f  rms %.5f\n", k + 1, r[k * 4], (int)r[k * 4 + 1], r[k * 4 + 2], r[k * 4 + 3]);
  }
  printf("output dropouts %d, mic gaps %u, skips %u, capture errors %u; queued %.1f ms, mic buffer %.1f/%.1f ms, worst render %ld us\n", (int)xr, mics[0].underruns + mics[1].underruns - u0,
         mics[0].skips + mics[1].skips - s0, mics[0].errors + mics[1].errors, delay * 1000. / SR, mics[0].fill * 1000 / SR, mics[1].fill * 1000 / SR, (long)worst);
  live = false; m0.join(); m1.join(); out.join(); snd_pcm_close(o); return 0;
}
