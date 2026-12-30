// The Pi's sound: two USB mics with effects, plus the song from an ALSA loopback, into the soundbar's HDMI input.
// It alone owns the HDMI sound device, so a voice never waits for the song.
// engine SOCKET [OUT_DEVICE PERIOD PERIODS]    one text command per line; every line answers with the state as JSON
#include <cstdio>
#include <string>
#include <fstream>
#include <sstream>
#include <mutex>
#include <map>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <alsa/asoundlib.h>
#define LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#include "../../core/voice.h"
#include "../../core/song.h"

static std::atomic<int> micGain{2560};  // the mics' own amplifier, 0-3840 = 16-31 dB
static std::atomic<float> songVol{.7f}, songLevel{0.f};
static std::atomic<bool> newSong{false}; static std::atomic<float> songGain{0.f};  // dB, set by the leveller
static std::atomic<int> dropouts{0}, outDelay{0}, songGaps{0}; static std::atomic<bool> outOk{false};
static std::string testText;
static std::mutex testLock;

static void rt(int p) { sched_param s{p}; if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &s)) LOG("no real-time priority"); }
static void ms(int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }
static int setup(snd_pcm_t* h, int ch, snd_pcm_uframes_t per, snd_pcm_uframes_t buf, bool fill) {
  snd_pcm_hw_params_t* p; snd_pcm_hw_params_alloca(&p); snd_pcm_hw_params_any(h, p); int e;
  if ((e = snd_pcm_hw_params_set_access(h, p, SND_PCM_ACCESS_RW_INTERLEAVED)) || (e = snd_pcm_hw_params_set_format(h, p, SND_PCM_FORMAT_S16_LE)) ||
      (e = snd_pcm_hw_params_set_channels(h, p, ch)) || (e = snd_pcm_hw_params_set_rate(h, p, SR, 0))) return e;
  snd_pcm_hw_params_set_period_size_near(h, p, &per, 0); snd_pcm_hw_params_set_buffer_size_near(h, p, &buf);
  if ((e = snd_pcm_hw_params(h, p))) return e;
  snd_pcm_hw_params_get_period_size(p, &per, 0); snd_pcm_hw_params_get_buffer_size(p, &buf);
  snd_pcm_sw_params_t* s; snd_pcm_sw_params_alloca(&s); snd_pcm_sw_params_current(h, s);
  snd_pcm_sw_params_set_start_threshold(h, s, fill ? buf : 1); snd_pcm_sw_params_set_avail_min(h, s, per); snd_pcm_sw_params(h, s);
  LOG("%s: period %lu, buffer %lu", snd_pcm_name(h), per, buf); return 0;
}

// ---- Mics: each second, any USB sound card that can record and has no slot gets one. Order follows the USB port. ----
static std::string slotCard[MICS];  // card number, only touched by the watcher
static std::string slurp(const std::string& p) { std::ifstream f(p); std::stringstream s; s << f.rdbuf(); return s.str(); }
static void applyGain(const std::string& card) {
  snd_ctl_t* c; if (snd_ctl_open(&c, ("hw:" + card).c_str(), 0)) return;
  for (int k = 0; k < 2; k++) {
    snd_ctl_elem_value_t* v; snd_ctl_elem_value_alloca(&v); snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_value_set_name(v, k ? "Mic Capture Switch" : "Mic Capture Volume"); snd_ctl_elem_value_set_integer(v, 0, k ? 1 : (int)micGain); snd_ctl_elem_write(c, v);
  }
  snd_ctl_close(c);
}
// The Pi's USB controller sometimes stops delivering a mic's sound until the mic is set up afresh. Unplugging it in
// software does that without cutting its power, which matters: these mics can stay silent after a power cut until knocked.
static std::atomic<int> resets{0}; static int shortRuns[MICS]; static uint32_t framesBefore[MICS];
static void softReplug(const std::string& card) {
  char real[4096]; if (!realpath(("/sys/class/sound/card" + card + "/device").c_str(), real)) return;
  std::string p = real; p = p.substr(0, p.rfind('/')) + "/authorized";
  for (const char* v : {"0", "1"}) { std::ofstream f(p); f << v << std::flush; if (!f) { LOG("cannot reset %s", p.c_str()); return; } f.close(); ms(500); }
  resets++; LOG("reset the mic at %s", p.c_str());
}
static void capture(Mic& m, std::string card) {
  rt(80); snd_pcm_t* h; std::string dev = "hw:" + card; int e = snd_pcm_open(&h, dev.c_str(), SND_PCM_STREAM_CAPTURE, 0);
  if (!e && (e = setup(h, 1, 48, 4800, false))) snd_pcm_close(h);
  if (e) { LOG("mic %s: %s", dev.c_str(), snd_strerror(e)); m.run = false; return; }
  int16_t b[48]; snd_pcm_start(h); m.alive = true;
  while (m.run) {
    snd_pcm_sframes_t n = snd_pcm_readi(h, b, 48);
    if (n < 0) { m.errors++; if (n == -ENODEV || snd_pcm_recover(h, n, 1) < 0) break; snd_pcm_start(h); continue; }
    uint32_t w = m.w; for (int i = 0; i < n; i++) m.ring[w++ & MASK] = b[i] / 32768.f; m.w.store(w, std::memory_order_release); m.frames += n;
  }
  m.alive = false; snd_pcm_close(h); m.run = false; LOG("mic %s gone", dev.c_str());
}
static void watchMics() {
  for (int gain = -1;; ms(1000)) {
    std::map<std::string, std::string> found;  // USB position -> card number
    if (DIR* d = opendir("/proc/asound")) {
      while (dirent* e = readdir(d)) {
        std::string n = e->d_name; if (n.rfind("card", 0) || n == "cards") continue;
        if (slurp("/proc/asound/" + n + "/usbid").empty() || slurp("/proc/asound/" + n + "/stream0").find("Capture:") == std::string::npos) continue;
        char link[256] = {}; std::string dev = "/sys/class/sound/" + n + "/device"; if (readlink(dev.c_str(), link, 255) < 0) continue;
        found[link] = n.substr(4);
      }
      closedir(d);
    }
    for (int k = 0; k < MICS; k++) if (!mics[k].run && !slotCard[k].empty()) {
      mics[k].th.join(); bool brief = mics[k].frames - framesBefore[k] < SR * 2; shortRuns[k] = brief ? shortRuns[k] + 1 : 0;
      if (shortRuns[k] >= 2) { shortRuns[k] = 0; softReplug(slotCard[k]); found.clear(); }  // look again next second
      slotCard[k].clear();
    }
    int g = micGain;
    for (auto& f : found) {
      bool used = false; for (auto& s : slotCard) used |= s == f.second;
      if (used) { if (g != gain) applyGain(f.second); continue; }
      for (int k = 0; k < MICS; k++) if (slotCard[k].empty()) { slotCard[k] = f.second; framesBefore[k] = mics[k].frames; applyGain(f.second); mics[k].run = true; mics[k].th = std::thread(capture, std::ref(mics[k]), f.second); break; }
    }
    gain = g;
  }
}

// ---- The song: whatever the player writes to the loopback, matched to the HDMI clock ----
static constexpr int SRING = 32768, SMASK = SRING - 1, SFILL = 1440;  // 30 ms in hand
static float song[SRING][2]; static std::atomic<uint32_t> songW{0};
static void songIn() {
  rt(60);
  for (;; ms(1000)) {
    snd_pcm_t* h; int e = snd_pcm_open(&h, "hw:CARD=Loopback,DEV=1,SUBDEV=0", SND_PCM_STREAM_CAPTURE, 0);
    if (e) continue; if ((e = setup(h, 2, 240, 4800, false))) { LOG("loopback: %s", snd_strerror(e)); snd_pcm_close(h); continue; }
    int16_t b[480]; snd_pcm_start(h);
    for (;;) {
      snd_pcm_sframes_t n = snd_pcm_readi(h, b, 240); if (n < 0) { if (snd_pcm_recover(h, n, 1) < 0) break; snd_pcm_start(h); continue; }
      uint32_t w = songW; for (int i = 0; i < n; i++, w++) { song[w & SMASK][0] = b[2 * i] / 32768.f; song[w & SMASK][1] = b[2 * i + 1] / 32768.f; }
      songW.store(w, std::memory_order_release);
    }
    snd_pcm_close(h);
  }
}
static void addSong(int16_t* out, int n) {  // sound output thread
  static uint32_t r = 0; static double frac = 0; static bool primed = false; static float fill = 0, vol = 0; static Leveller lev; float pk = 0; if (newSong.exchange(false)) lev.newSong();
  uint32_t w = songW.load(std::memory_order_acquire); int have = (int)(w - r);
  if (!primed || have > SFILL * 4 || have < 0) { if (w < SFILL + 8) return; if (primed) songGaps++; r = w - SFILL; frac = 0; fill = have = SFILL; primed = true; }
  fill += (have - fill) * .005f; double step = 1 + std::clamp((fill - SFILL) * 2e-6, -.003, .003); float want = testing ? 0 : (float)songVol;
  for (int i = 0; i < n; i++) {
    if ((int)(w - r) < 3) { songGaps++; primed = false; break; }
    vol += (want - vol) * .001f; float t = frac, in[2];
    for (int c = 0; c < 2; c++) in[c] = song[r & SMASK][c] * (1 - t) + song[(r + 1) & SMASK][c] * t;
    float g = vol * lev.run(in[0], in[1], SR);
    for (int c = 0; c < 2; c++) {
      float x = in[c] * g; pk = std::max(pk, fabsf(x));
      float y = x + out[2 * i + c] / 32767.f, a = fabsf(y); if (a > .8f) y = copysignf(.8f + .2f * tanhf((a - .8f) / .2f), y);  // round off peaks only
      out[2 * i + c] = (int16_t)(y * 32767);
    }
    frac += step; while (frac >= 1) { frac -= 1; r++; }
  }
  songGain = lev.gain; songLevel = std::max(pk, songLevel * .9f);
}

static void output(const char* dev, int per, int nper) {
  rt(75); std::vector<int16_t> b(per * 2);
  for (;; ms(1000)) {  // the soundbar may be off or unplugged; keep trying
    snd_pcm_t* o; int e = snd_pcm_open(&o, dev, SND_PCM_STREAM_PLAYBACK, 0);
    if (!e && (e = setup(o, 2, per, per * nper, true))) snd_pcm_close(o);
    if (e) { static int said = 0; if (e != said) LOG("output: %s", snd_strerror(e)); said = e; continue; }
    outOk = true;
    for (;;) {
      render(b.data(), per); addSong(b.data(), per);
      float e = 0; for (int i = 0; i < per; i++) { float x = (b[2 * i] + b[2 * i + 1]) / 65536.f; e += x * x; } played = sqrtf(e / per);
      snd_pcm_sframes_t n = snd_pcm_writei(o, b.data(), per); if (n < 0) { dropouts++; LOG("sound dropout"); if (snd_pcm_recover(o, n, 1) < 0) break; continue; }
      snd_pcm_sframes_t d; if (!snd_pcm_delay(o, &d)) outDelay = d;
    }
    outOk = false; snd_pcm_close(o);
  }
}

// ---- Control ----
static void runTest(float amp) {
  { std::lock_guard<std::mutex> g(testLock); testText = "Listening"; }
  startTest(amp); while (testing) ms(50);
  auto r = testResult(); std::string t; char x[64];
  for (int k = 0; k < MICS; k++) {
    bool good = r[k * 4 + 1] >= 4 && r[k * 4 + 2] > 15;
    snprintf(x, 64, good ? "Mic %d: %.0f ms" : "Mic %d: clicks not heard", k + 1, r[k * 4]); t += (k ? ". " : "") + std::string(x);
    LOG("test mic %d: %.1f ms, %.0f of 6 agree, strength %.0f", k + 1, r[k * 4], r[k * 4 + 1], r[k * 4 + 2]);
  }
  std::lock_guard<std::mutex> g(testLock); testText = t;
}
static std::string state() {
  char x[500]; std::string s = "{\"mics\":[";
  for (int k = 0; k < MICS; k++) {
    Mic& m = mics[k];
    snprintf(x, 400, "%s{\"alive\":%s,\"silent\":%s,\"level\":%.5f,\"gaps\":%u,\"errors\":%u,\"bufferMs\":%.1f,\"voice\":%s,\"auto\":%.2f}", k ? "," : "", m.alive ? "true" : "false", m.quiet > SR * 3 ? "true" : "false",
             (float)m.level, (unsigned)m.underruns, (unsigned)m.errors, m.fill * 1000 / SR, m.voice ? "true" : "false", (float)m.autoGain); s += x;
  }
  std::lock_guard<std::mutex> g(testLock);
  snprintf(x, 500, "],\"on\":%s,\"mic1\":%.0f,\"mic2\":%.0f,\"reverb\":%.0f,\"volume\":%.0f,\"song\":%.0f,\"gain\":%d,\"level\":%.4f,\"songLevel\":%.4f,\"songGain\":%.1f,\"output\":%s,\"outMs\":%.1f,\"dropouts\":%d,\"songGaps\":%d,\"notches\":%d,\"resets\":%d,\"test\":\"%s\"}\n",
           on ? "true" : "false", mics[0].gain * 50, mics[1].gain * 50, reverbAmt * 100, master * 50, songVol * 100, (int)micGain, (float)outLevel, (float)songLevel, (float)songGain, outOk ? "true" : "false",
           outDelay * 1000. / SR, (int)dropouts, (int)songGaps, (int)notchCount, (int)resets, testText.c_str()); return s + x;
}
static void command(const std::string& line) {
  std::stringstream s(line); std::string k; float v = 0; s >> k >> v; if (!std::isfinite(v)) return; float p = std::clamp(v, 0.f, 100.f);
  if (k == "on") { if (v > 0) for (auto& h : notchHz) h = 0; on = v > 0; }
  else if (k == "mic1") mics[0].gain = p / 50; else if (k == "mic2") mics[1].gain = p / 50; else if (k == "volume") master = p / 50;
  else if (k == "reverb") reverbAmt = p / 100; else if (k == "song") songVol = p / 100;
  else if (k == "newsong") newSong = true;
  else if (k == "gain") micGain = std::clamp((int)v, 0, 3840);
  else if (k == "test" && !testing) std::thread(runTest, v > 0 ? std::min(v, .5f) : .3f).detach();
}
static void client(int fd) {
  std::string in; char b[512]; ssize_t n;
  while ((n = read(fd, b, 512)) > 0) {
    in.append(b, n); if (in.size() > 4096) break; size_t e;
    while ((e = in.find('\n')) != std::string::npos) { command(in.substr(0, e)); in.erase(0, e + 1); std::string s = state(); if (write(fd, s.data(), s.size()) < 0) { close(fd); return; } }
  }
  close(fd);
}
int main(int c, char** v) {
  if (c < 2) return 2; signal(SIGPIPE, SIG_IGN); mlockall(MCL_CURRENT | MCL_FUTURE); initVoice();
  const char* dev = c > 2 ? v[2] : "hdmi:CARD=vc4hdmi,DEV=0"; int per = c > 3 ? atoi(v[3]) : 96, nper = c > 4 ? atoi(v[4]) : 3; target = 200 - std::max(0, per - 192);
  std::thread(output, dev, per, nper).detach(); std::thread(songIn).detach(); std::thread(watchMics).detach();
  std::thread([] { for (;; ms(50)) if (on) { howlCheck(); pitchCheck(); } }).detach();
  int s = socket(AF_UNIX, SOCK_STREAM, 0); sockaddr_un a{}; a.sun_family = AF_UNIX; snprintf(a.sun_path, sizeof a.sun_path, "%s", v[1]); unlink(v[1]);
  if (bind(s, (sockaddr*)&a, sizeof a) || chmod(v[1], 0660) || listen(s, 8)) { LOG("socket: %s", strerror(errno)); return 1; }
  for (;;) { int fd = accept(s, 0, 0); if (fd >= 0) std::thread(client, fd).detach(); else ms(100); }
}
